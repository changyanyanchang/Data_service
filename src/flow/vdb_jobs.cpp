#include "paleo_data/vdb_jobs.h"
#include "store/vdb_project_store.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>

namespace paleo::data {
using namespace detail;
namespace {
QString targetText(const VdbSendOptions& t){
    QJsonArray people,fields,names;
    for(const auto& name:t.memberNames)names.append(q(name));
    for(const auto& user:t.receivers)people.append(q(user));
    for(const auto& f:t.metadata)fields.append(QJsonObject{{"code",q(f.code)},{"name",q(f.name)},{"type",q(f.type)},{"value",q(f.valueJson)},{"required",f.required}});
    return json(QJsonObject{{"binding",q(t.bindingId)},{"resource",q(t.localResourceId)},{"name",q(t.name)},
        {"bo",q(t.bo)},{"bot",q(t.bot)},{"crs",q(t.crs)},{"software",q(t.relatedSoftwareId)},{"receivers",people},{"metadata",fields},{"memberNames",names}});
}
VdbSendOptions parseTarget(const QString& raw){
    const auto j=object(raw);
    VdbSendOptions t;t.bindingId=s(j["binding"].toString());t.localResourceId=s(j["resource"].toString());t.name=s(j["name"].toString());
    t.bo=s(j["bo"].toString());t.bot=s(j["bot"].toString());t.crs=s(j["crs"].toString());t.relatedSoftwareId=s(j["software"].toString());
    for(const auto& u:j["receivers"].toArray())t.receivers.push_back(s(u.toString()));
    for(const auto& n:j["memberNames"].toArray())t.memberNames.push_back(s(n.toString()));
    for(const auto& v:j["metadata"].toArray()){const auto f=v.toObject();t.metadata.push_back({s(f["code"].toString()),s(f["name"].toString()),
        s(f["type"].toString()),s(f["value"].toString()),f["required"].toBool()});}
    return t;
}
bool fail(std::string& e,const char* m){e=m;return false;}
bool recoveryAllowsSend(const ProjectStore& st,const std::string& binding,std::string& error){
    QSqlQuery row;
    if(!st.exec("SELECT 1 FROM sqlite_schema WHERE type='table' AND name='vdb_exchange_restore_binding'",{},error,&row))return false;
    if(!row.next())return true;
    row.finish();
    if(!st.exec("SELECT 1 FROM vdb_exchange_restore_binding WHERE binding=? AND reviewed=0",{q(binding)},error,&row))return false;
    return !row.next() || fail(error,"VdbRestoreBindingNeedsReview");
}
bool changed(ProjectStore& st,const QString& sql,const QVariantList& args,std::string& e){
    // Qt's SQLite driver reads sqlite3_changes() on demand. Finalizing an
    // automatic journal transaction also issues SQL, overwriting that count.
    const auto execute=[&]{
        QSqlQuery row;
        return st.exec(sql,args,e,&row) && (row.numRowsAffected()==1 || fail(e,"VdbJobStageOrLeaseChanged"));
    };
    if(st.journalTransaction)return execute();
    Transaction tx(st,e);
    return tx.active && execute() && tx.commit(e);
}
const auto lease=QStringLiteral(" AND owner=? AND generation=? AND lease_end>unixepoch()");
QVariantList fence(const VdbJob& j){return {q(j.owner),j.generation};}
bool knownCommand(ProjectStore& st,const std::string& cmd,const QString& target,long long revision,long long& id,std::string& e){
    id=0;QSqlQuery r;
    if(!st.exec("SELECT id,revision,target FROM vdb_exchange_job WHERE command=?",{q(cmd)},e,&r))return false;
    if(!r.next())return true;
    if(r.value(1).toLongLong()!=revision||r.value(2).toString()!=target)return fail(e,"VdbCommandPayloadMismatch");
    id=r.value(0).toLongLong();return true;
}
}
bool VdbJobs::get(long long id,VdbJob& out,std::string& e)const{
    e.clear();out={};auto& st=service_.impl_->store;QSqlQuery r;
    if(!checkVdbSchema(st,e)||!st.exec("SELECT j.command,j.revision,j.target,j.stage,j.owner,j.generation,j.log_id,j.evidence,j.error,v.crs "
        "FROM vdb_exchange_job j JOIN vdb_geo_revision v ON v.id=j.revision WHERE j.id=?",{id},e,&r))return false;
    if(!r.next())return fail(e,"VdbJobNotFound");
    VdbJob j;j.id=id;j.commandId=s(r.value(0).toString());j.revision=r.value(1).toLongLong();j.target=parseTarget(r.value(2).toString());
    if(j.target.crs.empty())j.target.crs=s(r.value(9).toString());
    j.stage=VdbJobStage(r.value(3).toInt());j.owner=s(r.value(4).toString());j.generation=r.value(5).toLongLong();
    j.logId=s(r.value(6).toString());j.evidence=s(r.value(7).toString());j.error=s(r.value(8).toString());r.finish();
    if(!st.exec("SELECT name,hash,path,file_id,bytes FROM vdb_exchange_send_file WHERE job=? ORDER BY seq",{id},e,&r))return false;
    while(r.next())j.files.push_back({s(r.value(0).toString()),s(r.value(1).toString()),s(r.value(2).toString()),s(r.value(3).toString()),r.value(4).toLongLong()});
    out=std::move(j);return true;
}
bool VdbJobs::list(long long after,int limit,std::vector<VdbJob>& out,std::string& e)const{
    out.clear();e.clear();auto& st=service_.impl_->store;QSqlQuery r;
    if(after<0||limit<1||limit>128)return fail(e,"VdbInvalidJobPage");
    if(!checkVdbSchema(st,e)||!st.exec("SELECT id FROM vdb_exchange_job WHERE id>? ORDER BY id LIMIT ?",{after,limit},e,&r))return false;
    std::vector<VdbJob> jobs;
    while(r.next()){VdbJob j;if(!get(r.value(0).toLongLong(),j,e))return false;jobs.push_back(std::move(j));}
    out=std::move(jobs);return true;
}
bool VdbJobs::confirm(const std::string& cmd,long long ver,const VdbSendOptions& target,VdbJob& out,std::string& e,const CancelCheck& cancel){
    e.clear();out={};auto& st=service_.impl_->store;VdbProject p(service_);VdbBinding b;
    if(st.readOnly||cmd.empty()||ver<=0||target.localResourceId.empty()||target.bo.empty()||target.bot.empty()||target.name.empty()||
       (target.relatedSoftwareId.empty()!=target.receivers.empty())) return fail(e,"VdbInvalidConfirmation");
    if(!p.binding(target.bindingId,b,e))return false;
    if(!recoveryAllowsSend(st,target.bindingId,e))return false;
    if(!b.uploadEnabled)return fail(e,"VdbUploadDirectionDisabled");
    const auto targetJson=targetText(target);long long job=0;
    if(!knownCommand(st,cmd,targetJson,ver,job,e))return false;
    if(job)return get(job,out,e);
    VdbRevision r;VdbBinding origin;
    if(!p.revision(ver,r,e)||!p.binding(r.bindingId,origin,e))return false;
    if(!target.crs.empty() && !r.crs.empty() && !sameVdbDeclaredCrs(target.crs,r.crs))
        return fail(e,"VdbOutgoingCrsMismatch");
    if(r.currentRevisionId!=ver || b.uploadModel.typeCode!=origin.downloadModel.typeCode)return fail(e,"VdbStaleOrIncompatibleRevision");
    if(r.members.size()>1 && b.memberManifestReference.empty())return fail(e,"VdbManifestRequired");
    if(!target.memberNames.empty() && target.memberNames.size()!=r.members.size())return fail(e,"VdbOutgoingMemberCountMismatch");
    QTemporaryDir tmp(QDir(st.root).filePath("vdb-assets/.freeze-XXXXXX"));
    if(!tmp.isValid())return fail(e,"VdbAssetStagingUnavailable");
    std::vector<VdbAsset> files;
    QStringList names;
    for(size_t i=0;i<r.members.size();++i){
        const auto& m=r.members[i];QString path;std::string expected;
        if(m.generatedMemberName && target.memberNames.empty())return fail(e,"VdbOutgoingFilenameRequired");
        const auto name=q(target.memberNames.empty()?m.member:target.memberNames[i]);
        const auto suffix=QFileInfo(name).suffix().toLower();
        const bool correctSuffix=(m.format==VdbFileFormat::Json && suffix=="json") ||
            (m.format==VdbFileFormat::Las && suffix=="las") || (m.format==VdbFileFormat::SegY && (suffix=="segy"||suffix=="sgy"));
        if((m.generatedMemberName && !correctSuffix) || name.contains('/') || name.contains('\\') || name.contains('"') || name.contains(':') ||
           std::any_of(name.begin(),name.end(),[](QChar c){return c.unicode()<32 || c.unicode()==127;}) ||
           names.contains(name,Qt::CaseInsensitive) || (!m.generatedMemberName && name!=q(m.member)))return fail(e,"VdbOutgoingFilenameInvalid");
        names.append(name);
        if(m.format==VdbFileFormat::Json){
            std::vector<VdbRecord> rows;
            if(m.recordCount<0||quint64(m.recordCount)>b.uploadModel.maxRecords)return fail(e,"VdbRecordBudgetExceeded");
            for(long long pos=0;pos<m.recordCount;pos+=512){
                std::vector<VdbRecord> page;
                if(!p.records(ver,int(i),pos,512,page,e))return false;
                // A local field edit can change the JSON declaration independently
                // of the frozen revision's CRS. Check the bytes we are about to send.
                const auto& outgoingCrs=target.crs.empty()?r.crs:target.crs;
                if(b.uploadModel.typeCode=="VDB_1" && !outgoingCrs.empty()){
                    for(const auto& record:page){
                        for(const auto& field:record.properties){
                            if(field.wireCode!="Horizontal_coordinate_system")continue;
                            const auto declaration=QJsonDocument::fromJson("["+QByteArray::fromStdString(field.valueJson)+"]").array().at(0).toString();
                            if(!declaration.isEmpty() && !sameVdbDeclaredCrs(s(declaration),outgoingCrs))
                                return fail(e,"VdbOutgoingCrsMismatch");
                        }
                    }
                }
                rows.insert(rows.end(),std::make_move_iterator(page.begin()),std::make_move_iterator(page.end()));
            }
            path=tmp.filePath(QString::number(i)+".json");
            if(!writeVdbJsonFile(b.uploadModel,rows,s(path),e,cancel))return false;
        }else{
            const auto* ds=vdbDatasetByCode(b.uploadModel.typeCode);
            if(!ds)return fail(e,"VdbUnknownDataset");
            const auto fmt=vdbDatasetDirection(*ds,VdbDirection::Upload).declaredFormat;
            if((m.format!=VdbFileFormat::Las||fmt!=VdbFileFormat::OriginalLas)&&
               (m.format!=VdbFileFormat::SegY||fmt!=VdbFileFormat::OriginalSegY))return fail(e,"VdbOriginalFormatMismatch");
            path=st.absolutePath(q(m.storedPath));expected=m.sha256;
        }
        VdbAsset f;if(!sealVdbAsset(st,path,m.format,expected,f,e,cancel))return false;
        files.push_back(std::move(f));
    }
    // Host callbacks may edit this connection. Observe cancellation before
    // the final check so those edits cannot be hidden in the freeze transaction.
    if(cancel&&cancel())return fail(e,"cancelled");
    Transaction tx(st,e);if(!tx.active)return false;
    if(!knownCommand(st,cmd,targetJson,ver,job,e))return false;
    if(!job){
        bool nativeChanged=false;
        if(!vdbProjectionChanged(st,ver,nativeChanged,e))return false;
        if(nativeChanged)return fail(e,"VdbNativeEditNeedsReview");
        QSqlQuery insert;
        if(!st.exec("INSERT INTO vdb_exchange_job(command,revision,target,stage) SELECT ?,?,?,? FROM vdb_geo_object WHERE id=? AND current_rev=?",
            {q(cmd),ver,targetJson,int(VdbJobStage::Ready),r.objectId,ver},e,&insert))return false;
        if(insert.numRowsAffected()!=1)return fail(e,"VdbRevisionConflict");
        job=insert.lastInsertId().toLongLong();
        for(size_t i=0;i<files.size();++i){
            const auto& f=files[i];if(!st.exec("INSERT INTO vdb_exchange_send_file(job,seq,name,path,hash,bytes) VALUES(?,?,?,?,?,?)",
                {job,qint64(i),names.at(qsizetype(i)),f.relativePath,f.sha256,f.bytes},e))return false;
        }
    }
    return tx.commit(e)&&get(job,out,e);
}
bool VdbJobs::claim(long long id,const std::string& owner,int ttl,VdbJob& out,std::string& e){
    out={};e.clear();auto& st=service_.impl_->store;
    if(owner.empty()||ttl<=0||ttl>3600)return fail(e,"VdbInvalidLease");
    Transaction tx(st,e);if(!tx.active)return false;
    VdbJob original;if(!get(id,original,e) || !recoveryAllowsSend(st,original.target.bindingId,e))return false;
    QSqlQuery row;
    if(!st.exec("UPDATE vdb_exchange_job SET stage=?,owner=NULL,lease_end=0,generation=generation+1 WHERE id=? AND stage=? AND lease_end<=unixepoch()",
        {int(VdbJobStage::SubmissionUnknown),id,int(VdbJobStage::Submitting)},e,&row))return false;
    if(row.numRowsAffected()==1){if(!tx.commit(e))return false;return fail(e,"VdbSubmissionNeedsReconciliation");}
    if(!changed(st,"UPDATE vdb_exchange_job SET owner=?,generation=generation+1,lease_end=unixepoch()+?,stage=CASE WHEN stage=? THEN ? ELSE stage END "
        "WHERE id=? AND stage IN (?,?,?) AND (lease_end<=unixepoch() OR owner=?)",
        {q(owner),ttl,int(VdbJobStage::Ready),int(VdbJobStage::Uploading),id,int(VdbJobStage::Ready),int(VdbJobStage::Uploading),int(VdbJobStage::WaitingConversion),q(owner)},e))return false;
    return tx.commit(e)&&get(id,out,e);
}
bool VdbJobs::recordFile(const VdbJob& j,int idx,const std::string& file,std::string& e){
    e.clear();if(file.empty()||file.find(',')!=std::string::npos)return fail(e,"VdbInvalidFileId");
    auto& st=service_.impl_->store;
    return changed(st,"UPDATE vdb_exchange_send_file SET file_id=? WHERE job=? AND seq=? AND (file_id IS NULL OR file_id=?) AND EXISTS "
        "(SELECT 1 FROM vdb_exchange_job WHERE id=? AND stage=?"+lease+")",
        QVariantList{q(file),j.id,idx,q(file),j.id,int(VdbJobStage::Uploading)}+fence(j),e);
}
bool VdbJobs::beginSubmission(const VdbJob& j,std::string& e){
    e.clear();return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=? WHERE id=? AND stage=?"+lease+
        " AND NOT EXISTS(SELECT 1 FROM vdb_exchange_send_file WHERE job=? AND file_id IS NULL)",
        QVariantList{int(VdbJobStage::Submitting),j.id,int(VdbJobStage::Uploading)}+fence(j)+QVariantList{j.id},e);
}
bool VdbJobs::recordSubmission(const VdbJob& j,const std::string& log,std::string& e){
    e.clear();if(log.empty())return fail(e,"VdbMissingExchangeLog");
    return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=?,log_id=? WHERE id=? AND stage=?"+lease,
        QVariantList{int(VdbJobStage::WaitingConversion),q(log),j.id,int(VdbJobStage::Submitting)}+fence(j),e);
}
bool VdbJobs::uncertain(const VdbJob& j,std::string& e){
    e.clear();return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=?,owner=NULL,lease_end=0 WHERE id=? AND stage=?"+lease,
        QVariantList{int(VdbJobStage::SubmissionUnknown),j.id,int(VdbJobStage::Submitting)}+fence(j),e);
}
bool VdbJobs::recordConversion(const VdbJob& j,bool ok,const std::string& detail,std::string& e){
    e.clear();return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=?,error=?,owner=NULL,lease_end=0 WHERE id=? AND stage=?"+lease,
        QVariantList{int(ok?VdbJobStage::Converted:VdbJobStage::Failed),q(detail),j.id,int(VdbJobStage::WaitingConversion)}+fence(j),e);
}
bool VdbJobs::reconcile(long long id,const std::string& log,const std::string& evidence,std::string& e){
    e.clear();if(log.empty()||evidence.empty())return fail(e,"VdbReconciliationEvidenceRequired");
    return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=?,log_id=?,evidence=?,lease_end=0,owner=NULL WHERE id=? AND stage=?",
        {int(VdbJobStage::WaitingConversion),q(log),q(evidence),id,int(VdbJobStage::SubmissionUnknown)},e);
}
bool VdbJobs::readBack(long long id,const std::string& evidence,std::string& e){
    e.clear();if(evidence.empty())return fail(e,"VdbReadBackEvidenceRequired");
    return changed(service_.impl_->store,"UPDATE vdb_exchange_job SET stage=?,evidence=? WHERE id=? AND stage=?",
        {int(VdbJobStage::ReadBack),q(evidence),id,int(VdbJobStage::Converted)},e);
}
bool VdbJobs::reviewRestoredBinding(const std::string& id,const std::string& evidence,std::string& e){
    e.clear();if(id.empty() || q(evidence).trimmed().isEmpty())return fail(e,"VdbReconciliationEvidenceRequired");
    auto& st=service_.impl_->store;
    return changed(st,"UPDATE vdb_exchange_restore_binding SET reviewed=1,evidence=? WHERE binding=? AND reviewed=0",
        {q(evidence),q(id)},e);
}
bool VdbJobs::releaseRestoredUnsubmitted(long long id,const std::string& evidence,std::string& e){
    e.clear();if(q(evidence).trimmed().isEmpty())return fail(e,"VdbReconciliationEvidenceRequired");
    auto& st=service_.impl_->store; Transaction tx(st,e);
    if(!tx.active)return false;
    VdbJob job;if(!get(id,job,e) || !recoveryAllowsSend(st,job.target.bindingId,e))return false;
    if(job.stage!=VdbJobStage::SubmissionUnknown || !job.logId.empty())return fail(e,"VdbJobNotEligibleForResend");
    if(!changed(st,"UPDATE vdb_exchange_restore_job SET decision=? WHERE job=? AND decision IS NULL",{q(evidence),id},e))return false;
    if(!st.exec("DELETE FROM vdb_exchange_part_task WHERE job=?",{id},e)
        ||!st.exec("DELETE FROM vdb_exchange_batch_member WHERE job=?",{id},e)
        ||!st.exec("UPDATE vdb_exchange_send_file SET file_id=NULL WHERE job=?",{id},e))return false;
    return changed(st,"UPDATE vdb_exchange_job SET stage=?,evidence=?,error=NULL,owner=NULL,lease_end=0,generation=generation+1 WHERE id=? AND stage=?",
        {int(VdbJobStage::Ready),q(evidence),id,int(VdbJobStage::SubmissionUnknown)},e) && tx.commit(e);
}
}
