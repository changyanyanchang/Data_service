#include "paleo_data/vdb_project.h"
#include "paleo_data/service.h"
#include "prepared_source_publication.h"
#include "store/vdb_project_store.h"
#include "vdb_survey_reference.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QSet>
#include <algorithm>
#include <map>
#include <set>

namespace paleo::data {
using namespace detail;
namespace {
struct Member {
    VdbFileInput input;
    VdbAsset asset;
    VdbDecodedFile decoded;
    bool registeredWellheadOffsets=false;
};
bool fail(std::string& error,const char* message){error=message;return false;}
bool validModel(const VdbCodecProfile& m,VdbDirection direction) {
    const auto* ds=vdbDatasetByCode(m.typeCode);
    if(!m.offsetReference.empty() || !m.offsetReferenceEvidence.empty()){
        if(m.typeCode!="VDB_4" || m.offsetReference!="wellhead" || q(m.offsetReferenceEvidence).trimmed().isEmpty())return false;
    }
    if(!ds || m.maxRecords==0 || m.maxRecords>1000000 || !m.maxJsonBytes || m.maxJsonBytes>512ULL*1024*1024 ||
       !m.maxLasBytes || m.maxLasBytes>512ULL*1024*1024) return false;
    const auto choice=vdbDatasetDirection(*ds,direction);
    if(choice.declaredFormat==VdbFileFormat::Unspecified) return false;
    if(choice.declaredFormat==VdbFileFormat::Json && (m.layoutEvidence.empty()||m.layout==VdbJsonLayout::Unspecified)) return false;
    return (m.layout==VdbJsonLayout::NamedRecordArray)==!m.arrayMember.empty();
}
QString identity(const VdbResourceInput& r,const std::vector<Member>& files) {
    QJsonArray members;
    for(const auto& f:files) members.append(QJsonArray{q(f.input.member),f.asset.sha256,f.asset.bytes,int(f.input.format),f.input.generatedMemberName});
    const auto bytes=QJsonDocument(QJsonArray{q(r.resourceName),q(r.bo),q(r.bot),q(r.crs),q(r.remoteVersion),members}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
bool retireProjection(ProjectStore& st,long long prev,std::string& error){
    if(!prev) return true;
    QSqlQuery q;
    if(!st.exec("SELECT source_id FROM vdb_geo_member WHERE revision_id=? AND source_id IS NOT NULL",{prev},error,&q)) return false;
    std::vector<long long> sources;
    while(q.next())sources.push_back(q.value(0).toLongLong());
    q.finish();
    for(auto source:sources) if(!st.removeSourceObjects(source,error))return false;
    return true;
}
bool projectSource(ProjectStore& st,const VdbResourceInput& r,Member& f,long long revision,long long& source,
                   std::string& error,const CancelCheck& cancelled) {
    const auto name="vdb/"+r.bindingId+"/"+std::to_string(revision)+"/"+f.input.member;
    const bool pendingLasNull=f.input.format==VdbFileFormat::Las && !f.decoded.model.declaredNullValues.empty();
    if(publishPreparedSourceInTransaction(st,name,s(f.asset.relativePath),s(f.asset.sha256),f.asset.bytes,
            f.decoded.model,&f.input.owners,source,error,cancelled,!pendingLasNull))return true;
    if(error.starts_with("prepared import blocked by ") || error.starts_with("Conflicting well header observation"))
        error="VdbScientificConflict: "+error;
    return false;
}
bool appendVersion(ProjectStore& st,const VdbResourceInput& r,std::vector<Member>& files,
                   bool edited,long long expected,VdbPublication& result,std::string& error,const CancelCheck& cancelled,
                   bool holdForReview=false,const std::uint64_t* verifiedRenewals=nullptr,bool surveyRefresh=false) {
    const auto versionKey=(surveyRefresh?QStringLiteral("survey-origin/"):QString())+
        (edited?QString::number(expected)+"/":QString())+identity(r,files);
    Transaction tx(st,error);
    if(!tx.active) return false;
    const auto initialRenewals=verifiedRenewals?*verifiedRenewals:0;
    const auto acknowledge=[&](long long rev,bool held){
        if(!r.inboxId)return true;
        QSqlQuery updated;
        if(!st.exec("UPDATE vdb_exchange_inbox SET revision=?,stage=?,error=NULL,owner=NULL,lease_end=0 WHERE id=? AND binding=? AND resource=? AND owner=? AND generation=? AND lease_end>unixepoch()",
            {rev,held?"conflict":"published",r.inboxId,q(r.bindingId),q(r.resourceId),q(r.inboxOwner),r.inboxGeneration},error,&updated))return false;
        return updated.numRowsAffected()==1 || fail(error,"VdbReceiveLeaseExpired");
    };
    if(!st.exec("INSERT INTO vdb_geo_object(binding,remote_id) VALUES(?,?) ON CONFLICT(binding,remote_id) DO NOTHING",
                {q(r.bindingId),q(r.resourceId)},error)) return false;
    QSqlQuery row;
    if(!st.exec("SELECT id,current_rev,accepted_remote FROM vdb_geo_object WHERE binding=? AND remote_id=?",
                {q(r.bindingId),q(r.resourceId)},error,&row)||!row.next()) return false;
    const auto obj=row.value(0).toLongLong(),current=row.value(1).toLongLong(),accepted=row.value(2).toLongLong();
    row.finish();
    if(holdForReview && !current)return fail(error,"VdbScientificConflict");
    if(edited && current!=expected) return fail(error,"VdbRevisionConflict");
    const auto origin=edited?QStringLiteral("local"):QStringLiteral("remote");
    if(!st.exec("SELECT id FROM vdb_geo_revision WHERE object_id=? AND origin=? AND version_key=?",{obj,origin,versionKey},error,&row))return false;
    if(row.next()){
        const auto rev=row.value(0).toLongLong();row.finish();
        if(!st.exec("SELECT 1 FROM vdb_exchange_review WHERE revision=? AND stage='pending'",{rev},error,&row))return false;
        const bool pending=row.next();row.finish();
        if(!acknowledge(rev,pending) || !tx.commit(error))return false;
        result={obj,rev,current,true,pending};return true;
    }
    row.finish();
    // Local revisions and native SDK edits must survive a subsequent delivery.
    bool conflict=holdForReview || (!edited && current && current!=accepted);
    if(current){
        bool nativeEdit=false;
        if(!vdbProjectionChanged(st,current,nativeEdit,error))return false;
        if(nativeEdit && edited)return fail(error,"VdbNativeEditNeedsReview");
        conflict=conflict||nativeEdit;
    }
    if(!st.exec("INSERT INTO vdb_geo_revision(object_id,parent_id,origin,version_key,name,bo,bot,crs,package_id,scene_batch,remote_version) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
        {obj,current?QVariant(current):QVariant(),origin,versionKey,q(r.resourceName),q(r.bo),q(r.bot),q(r.crs),q(r.packageId),q(r.sceneBatchId),q(r.remoteVersion)},error,&row))return false;
    const auto rev=row.lastInsertId().toLongLong();
    if(conflict && !st.exec("INSERT INTO vdb_exchange_review(revision,baseline,stage) VALUES(?,?,'pending')",
                             {rev,accepted?QVariant(accepted):QVariant()},error)) return false;
    if(!conflict && !retireProjection(st,current,error))return false;

    // An embedded host can reenter the service from a cancellation callback.
    // Count same-connection writes, including SQLite trigger effects, while
    // host code is executing. Its edits must not inherit VDB-only provenance.
    bool clean=true;
    QSqlQuery counter(st.db);
    CancelCheck poll;
    if(cancelled){
        if(!counter.prepare("SELECT total_changes()"))return fail(error,"VdbPublicationJournalUnavailable");
        const auto changeCount=[&counter]() -> qint64 {
            const bool read=counter.exec() && counter.next();
            const auto count=read?counter.value(0).toLongLong():-1;
            counter.finish();
            return count;
        };
        poll=[&,changeCount]{
            if(!clean)return cancelled();
            const auto before=changeCount();
            const auto renewals=verifiedRenewals?*verifiedRenewals:0;
            const bool stop=cancelled();
            const auto after=changeCount();
            const auto leaseWrites=verifiedRenewals?*verifiedRenewals-renewals:0;
            clean=before>=0 && after>=before && std::uint64_t(after-before)==leaseWrites;
            return stop;
        };
    }
    bool derivedSurveyAxis=false;
    for(size_t i=0;i<files.size();++i){
        auto& f=files[i];long long source=0;
        if(f.registeredWellheadOffsets &&
           !resolveVdbSurveyCoordinates(st,r,f.input,f.decoded,rev,int(i),derivedSurveyAxis,error,poll))return false;
        if(!conflict && !projectSource(st,r,f,rev,source,error,poll))return false;
        const auto seq=static_cast<int>(i);
        if(!st.exec("INSERT INTO vdb_geo_member(revision_id,seq,member,file_id,log_id,hash,path,bytes,format,owners,source_id,row_count,generated_name,projection_generation,projection_sequence) "
                    "SELECT ?,?,?,?,?,?,?,?,?,?,?,?,?,generation,sequence+1 FROM pds_model_state WHERE singleton=1",
                    {rev,seq,q(f.input.member),q(f.input.fileId),q(f.input.logId),f.asset.sha256,f.asset.relativePath,f.asset.bytes,
                     int(f.input.format),vdbOwnersJson(f.input.owners),source?QVariant(source):QVariant(),qint64(f.decoded.records.size()),f.input.generatedMemberName},error))return false;
        for(size_t rec=0;rec<f.decoded.records.size();++rec){
            if(poll && poll())return fail(error,"cancelled");
            for(const auto& prop:f.decoded.records[rec].properties)
                if(!st.exec("INSERT INTO vdb_geo_property(revision_id,member_seq,row_seq,wire_code,project_row,value_json) VALUES(?,?,?,?,?,?)",
                    {rev,seq,qint64(rec),q(prop.wireCode),prop.projectRow,q(prop.valueJson)},error))return false;
        }
    }
    if(surveyRefresh && !derivedSurveyAxis)return fail(error,"VdbSurveyOriginUnconfirmed");
    if(!conflict){
        if(!st.exec("UPDATE vdb_geo_object SET current_rev=?,accepted_remote=? WHERE id=?",
            {rev,edited?QVariant(accepted):QVariant(rev),obj},error))return false;
    }
    if(poll && poll())return fail(error,"cancelled");
    const auto leaseRenewals=verifiedRenewals?*verifiedRenewals-initialRenewals:0;
    if(!conflict && !finalizeVdbProjection(st,rev,clean,leaseRenewals,error))return false;
    if(!acknowledge(rev,conflict)||!tx.commit(error))return false;
    result={obj,rev,conflict?current:rev,false,conflict};return true;
}
bool prepareMembers(ProjectStore& st,const VdbResourceInput& r,const VdbCodecProfile& model,
                    std::vector<Member>& files,std::string& error,const CancelCheck& cancel){
    QSet<QString> names;
    constexpr long long maxMaterializedBytes=512LL*1024*1024;
    long long materializedBytes=0;
    if(r.files.size()>128)return fail(error,"VdbResourceMemberBudgetExceeded");
    for(const auto& item:r.files){
        const auto name=q(item.member);
        if(name.isEmpty() || name=="." || name==".." || name.contains('/') || name.contains('\\') ||
           name.contains(':') || std::any_of(name.begin(),name.end(),[](QChar c){return c.unicode()<32;}) ||
           names.contains(name))return fail(error,"VdbMemberIdentityInvalid");
        names.insert(name); Member f; f.input=item;
        f.registeredWellheadOffsets=model.typeCode=="VDB_4" && model.offsetReference=="wellhead" &&
            !q(model.offsetReferenceEvidence).trimmed().isEmpty();
        if(!sealVdbAsset(st,q(item.path),item.format,item.expectedSha256,f.asset,error,cancel))return false;
        if(item.format==VdbFileFormat::Json || item.format==VdbFileFormat::Las){
            if(f.asset.bytes>maxMaterializedBytes-materializedBytes)return fail(error,"VdbResourceMemoryBudgetExceeded");
            materializedBytes+=f.asset.bytes;
        }
        if(!decodeVdbFile(model,item.format,s(f.asset.absolutePath),f.decoded,error,cancel))return false;
        if(r.verifyConvertedCrs){
            for(const auto& well:f.decoded.model.wells){
                const auto& header=well.wellInfo.headerDetails;
                if(header && !header->declaredCrs.empty() && !sameVdbDeclaredCrs(r.crs,header->declaredCrs))
                    return fail(error,"VdbConvertedCrsMismatch");
            }
        }
        const auto& display=r.files.size()==1 && !r.resourceName.empty()?r.resourceName:item.member;
        if(item.format==VdbFileFormat::Las)
            for(auto& well:f.decoded.model.wells) for(auto& logs:well.wellbore.logSets)logs.logSetName=display;
        if(item.format==VdbFileFormat::SegY)
            for(auto& volume:f.decoded.model.volumes)volume.volumeName=display;
        if(f.decoded.model.wells.size()!=item.owners.size()) return fail(error,"VdbWellboreBindingRequired");
        files.push_back(std::move(f));
    }
    return true;
}
}
bool VdbProject::bind(const VdbBinding& b,std::string& error){
    error.clear();auto& st=service_.impl_->store;
    if(b.id.empty()||b.environment.empty()||b.software.empty()||b.softwareVersion.empty()||b.projectId.empty()||
       b.typeId.empty()||b.registrationReference.empty()||(!b.downloadEnabled&&!b.uploadEnabled)||
       (b.downloadEnabled&&!validModel(b.downloadModel,VdbDirection::Download))||
       (b.uploadEnabled&&!validModel(b.uploadModel,VdbDirection::Upload))||
       (b.downloadEnabled&&b.uploadEnabled&&b.downloadModel.typeCode!=b.uploadModel.typeCode))return fail(error,"VdbBindingInvalid");
    if(!ensureVdbSchema(st,error))return false;
    const QVariantList args={q(b.id),q(b.environment),q(b.software),q(b.softwareVersion),q(b.projectId),q(b.workArea),q(b.typeId),
        q(b.registrationReference),q(b.memberManifestReference),vdbModelJson(b.downloadModel),vdbModelJson(b.uploadModel),
        b.downloadEnabled,b.uploadEnabled,QString::fromUtf8(VdbFieldCatalogVersion.data(),qsizetype(VdbFieldCatalogVersion.size()))};
    Transaction tx(st,error);if(!tx.active)return false;
    if(!st.exec("INSERT INTO vdb_exchange_binding VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO NOTHING",args,error))return false;
    QSqlQuery row;
    if(!st.exec("SELECT * FROM vdb_exchange_binding WHERE id=?",{q(b.id)},error,&row)||!row.next())return false;
    for(int i=0;i<args.size();++i){
        if(i==11 || i==12){if(args[i].toBool()==row.value(i).toBool())continue;}
        if(row.value(i).toString()!=args[i].toString())return fail(error,"VdbBindingImmutable");
    }
    row.finish();return tx.commit(error);
}
bool VdbProject::binding(const std::string& id,VdbBinding& out,std::string& error)const {
    error.clear();return loadVdbBinding(service_.impl_->store,id,out,error);
}
bool VdbProject::receive(const VdbResourceInput& r,VdbPublication& result,std::string& error,const CancelCheck& cancel){
    return receiveWithLease(r,result,error,cancel,nullptr);
}
bool VdbProject::receiveWithLease(const VdbResourceInput& r,VdbPublication& result,std::string& error,
                                 const CancelCheck& cancel,const std::uint64_t* verifiedRenewals){
    result={};error.clear();auto& st=service_.impl_->store;VdbBinding b;
    if(st.readOnly)return fail(error,"VdbWritableProjectRequired");
    if(!binding(r.bindingId,b,error))return false;
    if(!b.downloadEnabled||r.resourceId.empty()||r.resourceName.empty()||r.bot.empty()||r.files.empty()||
       (r.files.size()>1 && b.memberManifestReference.empty()))return fail(error,"VdbResourceBindingInvalid");
    std::vector<Member> fs;
    if(!prepareMembers(st,r,b.downloadModel,fs,error,cancel))return false;
    if(appendVersion(st,r,fs,false,0,result,error,cancel,false,verifiedRenewals))return true;
    if(!error.starts_with("VdbScientificConflict"))return false;
    // Native validation has rolled back every member. Retain the incoming
    // version for a three-way review when this resource already has a baseline.
    error.clear();
    return appendVersion(st,r,fs,false,0,result,error,cancel,true,verifiedRenewals);
}
namespace {
VdbResourceInput inputFromRevision(const VdbRevision& rev,const ProjectStore& st){
    VdbResourceInput r;
    r.bindingId=rev.bindingId;r.resourceId=rev.resourceId;r.resourceName=rev.resourceName;r.bo=rev.bo;r.bot=rev.bot;
    r.crs=rev.crs;r.packageId=rev.packageId;r.sceneBatchId=rev.sceneBatchId;r.remoteVersion=rev.remoteVersion;
    for(const auto& m:rev.members)
        r.files.push_back({m.member,m.originalFileId,m.logId,s(st.absolutePath(q(m.storedPath))),m.sha256,m.format,m.owners,m.generatedMemberName});
    return r;
}
bool loadSurveySnapshot(const VdbProject& project,const VdbRevision& revision,std::vector<Member>& files,
                        std::string& error,const CancelCheck& cancel){
    for(size_t index=0;index<files.size();++index){
        auto& file=files[index].decoded;
        file.records.clear();
        for(long long pos=0;pos<revision.members[index].recordCount;pos+=512){
            if(cancel && cancel())return fail(error,"VdbCancelled");
            std::vector<VdbRecord> page;
            if(!project.records(revision.revisionId,int(index),pos,512,page,error))return false;
            file.records.insert(file.records.end(),std::make_move_iterator(page.begin()),std::make_move_iterator(page.end()));
        }
        try{rebuildVdbSurveyProjection(file,cancel);}
        catch(const std::exception& e){error=e.what();return false;}
    }
    return true;
}
}
bool VdbProject::resolveSurveyCoordinates(long long expected,VdbPublication& result,std::string& error,const CancelCheck& cancel){
    result={};error.clear();auto& st=service_.impl_->store;
    if(st.readOnly)return fail(error,"VdbWritableProjectRequired");
    VdbRevision old;VdbBinding b;
    if(!revision(expected,old,error)||!binding(old.bindingId,b,error))return false;
    if(old.currentRevisionId!=expected)return fail(error,"VdbRevisionConflict");
    if(b.downloadModel.typeCode!="VDB_4" || b.downloadModel.offsetReference!="wellhead" ||
       q(b.downloadModel.offsetReferenceEvidence).trimmed().isEmpty())return fail(error,"VdbSurveyOffsetReferenceUnconfirmed");
    const auto input=inputFromRevision(old,st);
    std::vector<Member> files;
    if(!prepareMembers(st,input,b.downloadModel,files,error,cancel) || !loadSurveySnapshot(*this,old,files,error,cancel))return false;
    const auto known=[](const VdbRecord& row,std::string_view key){
        return std::ranges::any_of(row.properties,[&](const auto& p){return p.wireCode==key && p.valueJson!="null";});
    };
    const bool pending=std::ranges::any_of(files,[&](const auto& file){
        return std::ranges::any_of(file.decoded.records,[&](const auto& row){
            return (known(row,"DX")&&!known(row,"Coord_X")) || (known(row,"DY")&&!known(row,"Coord_Y"));
        });
    });
    if(!pending){result={old.objectId,expected,expected,true,false};return true;}
    return appendVersion(st,input,files,true,expected,result,error,cancel,false,nullptr,true);
}
bool VdbProject::edit(long long expected,const std::vector<VdbFieldEdit>& changes,VdbPublication& result,std::string& error,
                      const CancelCheck& cancel){
    result={};error.clear();auto& st=service_.impl_->store;
    if(st.readOnly||changes.empty())return fail(error,"VdbWritableEditRequired");
    VdbRevision old; VdbBinding b;
    if(!revision(expected,old,error)||!binding(old.bindingId,b,error))return false;
    if(old.currentRevisionId!=expected)return fail(error,"VdbRevisionConflict");
    auto r=inputFromRevision(old,st);
    QTemporaryDir tmp(QDir(st.root).filePath("vdb-assets/.edit-XXXXXX"));
    if(!tmp.isValid())return fail(error,"VdbAssetStagingUnavailable");
    std::map<int,std::vector<const VdbFieldEdit*>> byMember;
    for(const auto& change:changes){
        if(change.memberIndex<0 || size_t(change.memberIndex)>=old.members.size() ||
           change.recordIndex<0 || change.recordIndex>=old.members[change.memberIndex].recordCount ||
           change.wireCode.empty() || change.valueJson.empty())return fail(error,"VdbInvalidEdit");
        byMember[change.memberIndex].push_back(&change);
    }
    for(const auto& [index,edits]:byMember){
        if(old.members[index].format!=VdbFileFormat::Json)return fail(error,"VdbOriginalBinaryIsImmutable");
        std::vector<VdbRecord> data;
        for(long long pos=0;pos<old.members[index].recordCount;pos+=512){
            std::vector<VdbRecord> page;
            if(!records(expected,index,pos,512,page,error))return false;
            data.insert(data.end(),std::make_move_iterator(page.begin()),std::make_move_iterator(page.end()));
        }
        std::set<std::pair<long long,std::string>> keys;
        for(const auto* e:edits){
            if(!keys.emplace(e->recordIndex,e->wireCode).second)return fail(error,"VdbDuplicateFieldEdit");
            auto& fields=data.at(size_t(e->recordIndex)).properties;
            const auto it=std::find_if(fields.begin(),fields.end(),[&](const auto& p){return p.wireCode==e->wireCode;});
            if(it==fields.end()){
                const auto* dataset=vdbDatasetByCode(b.downloadModel.typeCode);
                const auto* standard=dataset?vdbStandardFieldByCode(*dataset,e->wireCode):nullptr;
                if(!standard)return fail(error,"VdbEditFieldNotFound");
                fields.push_back({standard->projectRow,e->wireCode,e->valueJson});
            }else it->valueJson=e->valueJson;
        }
        if (b.downloadModel.typeCode=="VDB_3") {
            // A01 K33/K34. Never reuse an earlier revision's thickness after an
            // endpoint edit. Explicit edits to the thickness are validated by the codec.
            for (const auto& [row,code]:keys) {
                const char* derived = (code=="MD" || code=="Bottom_MD") ? "Measure_Thickness" :
                    (code=="TOP_TVD" || code=="Bottom_TVD") ? "Vertical_Thickness" : nullptr;
                if (derived && !keys.contains({row,derived}))
                    std::erase_if(data.at(size_t(row)).properties,[&](const auto& p){return p.wireCode==derived;});
            }
        }
        const auto path=tmp.filePath(QString::number(index)+".json");
        if(!writeVdbLocalRevisionFile(b.downloadModel,data,s(path),error,cancel))return false;
        r.files[index].path=s(path);r.files[index].expectedSha256.clear();
    }
    std::vector<Member> fs;
    if(!prepareMembers(st,r,b.downloadModel,fs,error,cancel))return false;
    return appendVersion(st,r,fs,true,expected,result,error,cancel);
}
bool VdbProject::adopt(long long expected,long long id,std::string& error){
    error.clear();auto& st=service_.impl_->store;
    if(st.readOnly || expected<=0 || id<=0 || expected==id) return fail(error,"VdbInvalidConflictResolution");
    VdbRevision remote;VdbBinding b;
    if(!revision(id,remote,error)||!binding(remote.bindingId,b,error)) return false;
    if(remote.origin!="remote"||remote.currentRevisionId!=expected)return fail(error,"VdbRevisionConflict");
    const auto resource=inputFromRevision(remote,st);std::vector<Member> fs;
    if(!prepareMembers(st,resource,b.downloadModel,fs,error,{}))return false;
    if(b.downloadModel.typeCode=="VDB_4"){
        // Adopt the coordinates witnessed by this frozen revision, even if
        // a different header is current now.
        if(!loadSurveySnapshot(*this,remote,fs,error,{}))return false;
    }
    Transaction tx(st,error);
    if(!tx.active)return false;
    QSqlQuery row;
    if(!st.exec("UPDATE vdb_exchange_review SET stage='adopted' WHERE revision=? AND stage='pending'",{id},error,&row))return false;
    if(row.numRowsAffected()!=1)return fail(error,"VdbConflictAlreadyResolved");
    if(!st.exec("UPDATE vdb_geo_object SET current_rev=?,accepted_remote=? WHERE id=? AND current_rev=?",{id,id,remote.objectId,expected},error,&row))return false;
    if(row.numRowsAffected()!=1)return fail(error,"VdbRevisionConflict");
    if(!retireProjection(st,expected,error))return false;
    for(size_t i=0;i<fs.size();++i){
        long long source=0;
        if(!projectSource(st,resource,fs[i],id,source,error,{})||
           !st.exec("UPDATE vdb_geo_member SET source_id=?,projection_generation=(SELECT generation FROM pds_model_state),projection_sequence=(SELECT sequence+1 FROM pds_model_state) WHERE revision_id=? AND seq=?",
                    {source,id,qint64(i)},error))return false;
    }
    if(!st.exec("UPDATE vdb_exchange_inbox SET stage='published' WHERE revision=? AND stage='conflict'",{id},error))return false;
    return finalizeVdbProjection(st,id,true,0,error)&&tx.commit(error);
}
bool VdbProject::keepLocal(long long expected,long long incoming,const std::string& evidence,std::string& error){
    error.clear();auto& st=service_.impl_->store;
    if(st.readOnly||expected<=0||incoming<=0||evidence.empty())return fail(error,"VdbConflictReviewRequired");
    Transaction tx(st,error);
    if(!tx.active)return false;
    QSqlQuery result;
    if(!st.exec("UPDATE vdb_exchange_review SET stage='kept-local',evidence=? WHERE revision=? AND stage='pending' "
                "AND EXISTS(SELECT 1 FROM vdb_geo_revision r JOIN vdb_geo_object o ON o.id=r.object_id "
                "WHERE r.id=? AND o.current_rev=?)",{q(evidence),incoming,incoming,expected},error,&result))return false;
    if(result.numRowsAffected()!=1)return fail(error,"VdbRevisionConflict");
    if(!st.exec("UPDATE vdb_exchange_inbox SET stage='kept-local' WHERE revision=? AND stage='conflict'",{incoming},error))return false;
    return tx.commit(error);
}
} // namespace paleo::data
