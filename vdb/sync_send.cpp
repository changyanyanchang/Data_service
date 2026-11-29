#include "paleo_data/vdb_sync.h"
#include "store/vdb_project_store.h"

#include <QUuid>
#include <algorithm>
#include <map>
#include <set>

namespace paleo::data::vdb {
namespace {
using detail::ProjectStore;
using detail::Transaction;
using detail::q;
using detail::s;
using ResourceKey=std::pair<std::string,std::string>;
constexpr int leaseSeconds=3600;
constexpr long long partBytes=128LL*1024*1024;

bool fail(std::string& error,const char* reason){
    error=reason;
    return false;
}

bool fencedUpdate(ProjectStore& store,const QString& sql,const QVariantList& args,std::string& error){
    std::optional<Transaction> tx;
    if(!store.journalTransaction){
        tx.emplace(store,error);
        if(!tx->active)return false;
    }
    QSqlQuery result;
    if(!store.exec(sql,args,error,&result))return false;
    if(result.numRowsAffected()!=1)return fail(error,"VdbJobStageOrLeaseChanged");
    result.finish();
    return !tx || tx->commit(error);
}

UploadResource payload(const VdbJob& job,const VdbBinding& binding){
    UploadResource result;
    result.resourceId=job.target.localResourceId;
    result.resourceName=job.target.name;
    result.bo=job.target.bo;
    result.bot=job.target.bot;
    result.typeId=binding.typeId;
    result.crs=job.target.crs;
    result.workArea=binding.workArea;
    for(const auto& file:job.files)
        if(!file.fileId.empty())result.fileIds.push_back(file.fileId);
    for(const auto& field:job.target.metadata)
        result.metadata.push_back({field.code,field.name,field.type,field.valueJson,field.required});
    return result;
}

// One checkpoint per call bounds work and permits the worker to stop between parts.
bool uploadFile(ProjectStore& store,Transport& transport,VdbJobs& jobs,const VdbJob& job,
                int index,std::string& error){
    const auto& file=job.files.at(size_t(index));
    const auto& profile=transport.multipartProfile();
    const auto threshold=profile ? profile->firstMultipartByte : 4000000000LL;
    if(file.bytes>=threshold && !profile)return fail(error,"VdbMultipartContractRequired");
    // One immutable read handle per worker bounds memory and avoids hashing
    // the entire SEG-Y volume again for each part. Restart requires a full hash.
    thread_local detail::VdbAsset verified;
    if(!detail::sameLeasedVdbAsset(store,verified,q(file.storedPath),q(file.sha256),file.bytes) &&
       !detail::openVdbAsset(store,q(file.storedPath),q(file.sha256),file.bytes,verified,error))return false;
    const auto path=s(verified.absolutePath);
    if(file.bytes<threshold){
        const auto fileId=transport.upload(path,file.name);
        verified={};
        return jobs.recordFile(job,index,fileId,error);
    }
    QSqlQuery record;
    if(!store.exec("SELECT file_id,part_bytes,contract FROM vdb_exchange_part_task WHERE job=? AND seq=?",
                   {job.id,index},error,&record))return false;
    std::string fileId;
    if(record.next()){
        fileId=s(record.value(0).toString());
        if(record.value(1).toLongLong()!=partBytes || s(record.value(2).toString())!=profile->contractReference)
            return fail(error,"VdbMultipartContractChanged");
    }
    record.finish();
    const auto state=transport.multipartState(file.name,file.bytes,partBytes,fileId);
    if(fileId.empty()){
        if(!fencedUpdate(store,"INSERT INTO vdb_exchange_part_task(job,seq,file_id,part_bytes,contract) "
            "SELECT id,?,?,?,? FROM vdb_exchange_job WHERE id=? AND owner=? AND generation=? AND stage=? AND lease_end>unixepoch()",
            {index,q(state.fileId),partBytes,q(profile->contractReference),job.id,q(job.owner),job.generation,int(VdbJobStage::Uploading)},error))return false;
    }
    if(state.merged){
        verified={};
        return jobs.recordFile(job,index,state.fileId,error);
    }
    const auto pending=std::find_if(state.parts.begin(),state.parts.end(),[](const auto& p){return !p.uploaded;});
    if(pending!=state.parts.end())transport.uploadPart(state.fileId,pending->number,path,file.bytes,partBytes);
    else transport.merge(state.fileId);
    // The next call independently checks the server's persisted part/merge state.
    return true;
}

bool pollBatch(ProjectStore& store,Transport& transport,VdbJobs& jobs,const VdbJob& job,
               const VdbBinding& binding,std::string& error){
    std::vector<std::string> ids;
    if(!job.logId.empty())ids.push_back(job.logId);
    else{
        QSqlQuery rows;
        if(!store.exec("SELECT l.log_id FROM vdb_exchange_batch_member m JOIN vdb_exchange_batch_log l ON l.batch=m.batch "
                       "WHERE m.job=? ORDER BY l.log_id",{job.id},error,&rows))return false;
        while(rows.next())ids.push_back(s(rows.value(0).toString()));
    }
    if(ids.empty())return fail(error,"VdbSubmissionNeedsReconciliation");
    const auto reports=transport.statuses(ids);
    const ExchangeStatus* own=nullptr;
    for(const auto& report:reports){
        if(report.typeId!=binding.typeId || report.resourceId!=job.target.localResourceId)continue;
        if(own)return fail(error,"VdbAmbiguousConversionIdentity");
        own=&report;
    }
    if(!own)return fail(error,"VdbConversionIdentityUnconfirmed");
    Transaction tx(store,error);
    if(!tx.active)return false;
    if(!fencedUpdate(store,"UPDATE vdb_exchange_job SET log_id=? WHERE id=? AND owner=? AND generation=? AND stage=? "
                     "AND lease_end>unixepoch() AND (log_id IS NULL OR log_id=?)",
                     {q(own->logId),job.id,q(job.owner),job.generation,int(VdbJobStage::WaitingConversion),q(own->logId)},error))return false;
    if(own->state==ExchangeState::Success || own->state==ExchangeState::Fail){
        if(!jobs.recordConversion(job,own->state==ExchangeState::Success,
                                  own->state==ExchangeState::Fail?"VdbPlatformConversionFailed":"",error))return false;
    }
    return tx.commit(error);
}
}

bool WorkstationSync::sendStep(const std::vector<long long>& ids,const std::string& worker,std::string& error){
    error.clear();
    if(ids.empty() || ids.size()>128 || worker.empty())return fail(error,"VdbInvalidBatch");
    auto& store=service_.impl_->store;
    VdbJobs jobs(service_);
    std::vector<VdbJob> selected;
    std::vector<VdbBinding> bindings;
    std::vector<UploadResource> resources;
    std::set<ResourceKey> keys;
    std::set<long long> uniqueIds;
    const auto& session=transport_.settings();
    bool started=false,hasUpload=false;
    for(const auto id:ids){
        if(!uniqueIds.insert(id).second)return fail(error,"VdbDuplicateJob");
        VdbJob job;
        VdbBinding binding;
        if(!jobs.get(id,job,error) || !detail::loadVdbBinding(store,job.target.bindingId,binding,error))return false;
        if(!binding.uploadEnabled || binding.environment!=session.expectedBaseUrl ||
           binding.software!=session.software || binding.softwareVersion!=session.softwareVersion)
            return fail(error,"VdbBindingSessionMismatch");
        if(!keys.emplace(binding.typeId,job.target.localResourceId).second)return fail(error,"VdbDuplicateResourceIdentity");
        if(!selected.empty() && (selected.front().target.relatedSoftwareId!=job.target.relatedSoftwareId ||
           selected.front().target.receivers!=job.target.receivers || bindings.front().projectId!=binding.projectId))
            return fail(error,"VdbIncompatibleSendTargets");
        if(job.stage==VdbJobStage::SubmissionUnknown)return fail(error,"VdbSubmissionNeedsReconciliation");
        if(job.stage==VdbJobStage::Submitting){
            // Expired submissions move to reconciliation. An active submission remains fenced.
            VdbJob unused;
            return jobs.claim(id,worker,leaseSeconds,unused,error);
        }
        if(job.stage==VdbJobStage::Ready || job.stage==VdbJobStage::Uploading)hasUpload=true;
        else started=true;
        resources.push_back(payload(job,binding));
        selected.push_back(std::move(job));
        bindings.push_back(std::move(binding));
    }
    if(started && hasUpload)return fail(error,"VdbMixedSubmissionStates");
    try{
        if(started){
            for(size_t i=0;i<selected.size();++i){
                auto& job=selected[i];
                if(job.stage!=VdbJobStage::WaitingConversion)continue;
                VdbJob claimed;
                if(!jobs.claim(job.id,worker,leaseSeconds,claimed,error) ||
                   !pollBatch(store,transport_,jobs,claimed,bindings[i],error))return false;
            }
            return true;
        }
        const auto& first=selected.front().target;
        const auto models=transport_.datasets(true,{},first.relatedSoftwareId);
        for(const auto& binding:bindings){
            if(std::none_of(models.begin(),models.end(),[&](const Dataset& d){
                return d.typeId==binding.typeId && d.typeCode==binding.uploadModel.typeCode;
            }))return fail(error,"VdbUploadDatasetNotAuthorized");
        }
        transport_.validateSubmission(resources,first.receivers,first.relatedSoftwareId);
        for(auto& job:selected){
            VdbJob claim;
            if(!jobs.claim(job.id,worker,leaseSeconds,claim,error))return false;
            job=std::move(claim);
            for(size_t index=0;index<job.files.size();++index){
                if(job.files[index].fileId.empty())
                    return uploadFile(store,transport_,jobs,job,static_cast<int>(index),error);
            }
        }
        const auto batch=QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            Transaction tx(store,error);
            if(!tx.active)return false;
            for(const auto& job:selected){
                if(!jobs.beginSubmission(job,error) ||
                   !store.exec("INSERT INTO vdb_exchange_batch_member(batch,job) VALUES(?,?)",{batch,job.id},error))return false;
            }
            if(!tx.commit(error))return false;
        }
        std::vector<std::string> logs;
        try{
            logs=transport_.submit(resources,first.receivers,first.relatedSoftwareId);
        }catch(const TransportError&){
            // After the submission intent is committed, an unproven outcome is never replayed.
            std::string dbError;
            Transaction tx(store,dbError);
            if(!tx.active){error=dbError;return false;}
            for(const auto& job:selected)if(!jobs.uncertain(job,dbError)){error=dbError;return false;}
            if(!tx.commit(dbError)){error=dbError;return false;}
            return fail(error,"VdbSubmissionNeedsReconciliation");
        }
        Transaction tx(store,error);
        if(!tx.active)return false;
        for(const auto& id:logs)
            if(!store.exec("INSERT INTO vdb_exchange_batch_log(batch,log_id) VALUES(?,?)",{batch,q(id)},error))return false;
        // §4.7 returns a list of logs with no resource mapping. §4.10 supplies that mapping.
        for(const auto& job:selected){
            if(!fencedUpdate(store,"UPDATE vdb_exchange_job SET stage=?,owner=NULL,lease_end=0 WHERE id=? "
                "AND stage=? AND owner=? AND generation=? AND lease_end>unixepoch()",
                {int(VdbJobStage::WaitingConversion),job.id,int(VdbJobStage::Submitting),q(job.owner),job.generation},error))return false;
        }
        return tx.commit(error);
    }catch(const TransportError& ex){
        error="VdbTransportFailure("+std::to_string(int(ex.kind()))+", HTTP "+std::to_string(ex.httpStatus())+")";
        return false;
    }
}
}
