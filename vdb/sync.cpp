#include "paleo_data/vdb_sync.h"
#include "store/vdb_project_store.h"

#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QUrl>
#include <algorithm>
#include <limits>
#include <set>

namespace paleo::data::vdb {
using namespace detail;
namespace {
bool fail(std::string& error,const char* code) { error=code; return false; }

// sqlite3_changes() must be sampled before a managed commit flushes journal
// writes. During native publication the same connection already owns a transaction.
bool fencedUpdate(ProjectStore& st,const QString& sql,const QVariantList& args,std::string& error) {
    const auto one=[&]{
        QSqlQuery changed;
        if(!st.exec(sql,args,error,&changed))return false;
        return changed.numRowsAffected()==1 || fail(error,"VdbReceiveLeaseExpired");
    };
    if(st.journalTransaction)return one();
    Transaction tx(st,error);
    return tx.active && one() && tx.commit(error);
}

VdbFileFormat fileFormat(const std::string& suffix) {
    auto text=q(suffix).toLower();
    if(text=="json") return VdbFileFormat::Json;
    if(text=="las") return VdbFileFormat::Las;
    if(text=="sgy" || text=="segy" || text=="seg-y") return VdbFileFormat::SegY;
    return VdbFileFormat::Unspecified;
}

bool correctSession(const VdbBinding& binding,const TransportSettings& settings,std::string& error) {
    if(binding.environment!=settings.expectedBaseUrl || binding.software!=settings.software ||
       binding.softwareVersion!=settings.softwareVersion) return fail(error,"VdbReceiveSessionMismatch");
    return binding.downloadEnabled || fail(error,"VdbDownloadNotEnabled");
}

bool authorized(Transport& transport,const VdbBinding& binding,const std::string& package,
                const std::string& bot,std::string& error) {
    auto choices=transport.datasets(false,package);
    auto it=std::find_if(choices.begin(),choices.end(),[&](const Dataset& ds){return ds.typeId==binding.typeId;});
    if(it==choices.end() || it->typeCode!=binding.downloadModel.typeCode)
        return fail(error,"VdbDownloadDatasetNotAuthorized");
    if(!it->botPtsJson.empty()){
        const auto bots=QJsonDocument::fromJson(QByteArray::fromStdString(it->botPtsJson)).object();
        if(!bots.isEmpty() && !bots.contains(q(bot))) return fail(error,"VdbDownloadObjectTypeNotAuthorized");
    }
    const auto* dataset=vdbDatasetByCode(it->typeCode);
    if(!dataset || it->structured!=(dataset->formats[0]==VdbFileFormat::Json))
        return fail(error,"VdbDownloadModelMismatch");
    return true;
}

QString scopeJson(const ReceiveScope& scope) {
    auto bos=scope.bos;
    std::sort(bos.begin(),bos.end());
    QJsonArray array;
    for(const auto& bo:bos) array.append(q(bo));
    QJsonArray encoded{q(scope.bindingId),q(scope.packageId),q(scope.bot),q(scope.startTime),q(scope.endTime),scope.pageSize,array};
    if(!scope.targetCrs.empty())encoded.append(q(scope.targetCrs)); // Keep the legacy signature when omitted.
    return json(encoded);
}

bool scanState(ProjectStore& st,const std::string& id,const QString& encoded,
               int& page,bool& done,std::string& error) {
    QSqlQuery row;
    if(!st.exec("SELECT scope,page,done FROM vdb_exchange_scan WHERE id=?",{q(id)},error,&row))return false;
    if(!row.next() || row.value(0).toString()!=encoded) return fail(error,"VdbScanScopeChanged");
    page=row.value(1).toInt();
    done=row.value(2).toBool();
    return page>0 || fail(error,"VdbScanCheckpointInvalid");
}

constexpr auto taskColumns="id,revision,binding,resource,name,type_id,bo,bot,crs,format,package_id,log_id,file_id,stage,error";
const QString targetCrsColumn=QStringLiteral("(SELECT json_extract(scope,'$[7]') FROM vdb_exchange_scan WHERE id=vdb_exchange_inbox.scan_id)");
ReceiveTask taskFrom(const QSqlQuery& row) {
    const auto str=[&](int i){return s(row.value(i).toString());};
    return {row.value(0).toLongLong(),row.value(1).toLongLong(),str(2),str(3),str(4),str(5),
            str(6),str(7),str(8),str(9),str(10),str(11),str(12),str(13),str(14)};
}

// File names in Content-Disposition are wire metadata only. Never use them
// as local paths. Reject ambiguous parameters and unsafe or undecodable names.
std::string memberName(const QByteArray& raw,bool& unspecified) {
    unspecified=false;
    if(raw.isEmpty() || raw.size()>8192 || raw.contains('\r') || raw.contains('\n')) return {};
    QList<QByteArray> fields;
    QByteArray part;
    bool quoted=false,escaped=false;
    for(char c:raw) {
        if(c==';' && !quoted){fields.append(part.trimmed());part.clear();continue;}
        part.append(c);
        if(escaped) escaped=false;
        else if(quoted && c=='\\') escaped=true;
        else if(c=='"') quoted=!quoted;
    }
    if(quoted || escaped)return {};
    fields.append(part.trimmed());
    const auto disposition=fields.takeFirst().toLower();
    if(disposition!="attachment" && disposition!="inline")return {};
    QByteArray normal,extended;
    bool seenNormal=false,seenExtended=false;
    for(const auto& field:fields){
        const auto split=field.indexOf('=');
        if(split<0)continue;
        auto name=field.first(split).trimmed().toLower();
        auto value=field.mid(split+1).trimmed();
        if(name=="filename"){
            if(seenNormal)return {};
            seenNormal=true;
            if(value.startsWith('"') && value.endsWith('"') && value.size()>1)value=value.mid(1,value.size()-2);
            normal=value;
        }else if(name=="filename*"){
            if(seenExtended)return {};
            seenExtended=true;
            const auto charset=value.indexOf('\''), language=value.indexOf('\'',charset+1);
            if(charset<0 || language<0 || value.first(charset).toLower()!="utf-8")return {};
            const auto suffix=value.mid(language+1);
            const auto hex=[](char c){return (c>='0'&&c<='9') || (c>='a'&&c<='f') || (c>='A'&&c<='F');};
            for(qsizetype i=0;i<suffix.size();++i) if(suffix[i]=='%'){
                if(i+2>=suffix.size() || !hex(suffix[i+1]) || !hex(suffix[i+2]))return {};
                i+=2;
            }
            extended=QByteArray::fromPercentEncoding(suffix);
        }
    }
    unspecified=!seenExtended && !seenNormal;
    const auto label=seenExtended?extended:normal;
    if(label.isEmpty() || label.size()>1024 || label=="." || label==".." ||
       !label.isValidUtf8() || std::any_of(label.begin(),label.end(),[](unsigned char c){
           return c<32 || c==127 || c=='/' || c=='\\' || c=='"' || c==':';}))return {};
    return label.toStdString();
}

std::string memberKey(VdbFileFormat format,const QByteArray& disposition,bool& generated){
    auto name=memberName(disposition,generated);
    if(!generated)return name;
    if(format==VdbFileFormat::Json)return "primary.json";
    if(format==VdbFileFormat::Las)return "primary.las";
    if(format==VdbFileFormat::SegY)return "primary.segy";
    return {};
}

const char* failureCode(TransportFailure kind) {
    switch(kind){
    case TransportFailure::Authentication: return "VdbAuthenticationRequired";
    case TransportFailure::Permission: return "VdbReceivePermissionDenied";
    case TransportFailure::Configuration: return "VdbReceiveSessionMismatch";
    case TransportFailure::Network: return "VdbDownloadNetworkError";
    case TransportFailure::RemoteFailure: return "VdbDownloadRemoteError";
    case TransportFailure::LocalFile: return "VdbLocalAssetError";
    case TransportFailure::Limit: return "VdbDownloadLimit";
    case TransportFailure::SubmissionUnknown: return "VdbReceiveConversionUnknown";
    default: return "VdbReceiveProtocolMismatch";
    }
}
} // namespace

WorkstationSync::WorkstationSync(DataService& service,Transport& transport,const TransportSettings& session)
    :service_(service),transport_(transport),session_(transport.settings()) {
    if(session.software!=session_.software || session.softwareVersion!=session_.softwareVersion ||
       session.expectedBaseUrl!=session_.expectedBaseUrl || session.trust!=session_.trust ||
       session.trustAnchorFile!=session_.trustAnchorFile || session.intermediateCaFile!=session_.intermediateCaFile)
        throw TransportError(TransportFailure::Configuration,"VdbTransportSettingsMismatch");
}

bool WorkstationSync::discover(const std::string& scanId,const ReceiveScope& scope,bool& finished,std::string& error) {
    finished=false;
    error.clear();
    auto& st=service_.impl_->store;
    if(st.readOnly)return fail(error,"VdbWritableProjectRequired");
    if(scanId.empty() || scope.bot.empty() || scope.pageSize<=0 || scope.pageSize>1000 || scope.targetCrs.size()>64*1024 ||
       (scope.packageId.empty() && (scope.startTime.empty()||scope.endTime.empty())) ||
       (!scope.startTime.empty() && !scope.endTime.empty() && scope.startTime>scope.endTime))
        return fail(error,"VdbReceiveScopeInvalid");
    if(std::any_of(scope.bos.begin(),scope.bos.end(),[](const auto& id){return id.empty();}) ||
       std::set<std::string>(scope.bos.begin(),scope.bos.end()).size()!=scope.bos.size())return fail(error,"VdbReceiveScopeInvalid");
    VdbBinding binding;
    if(!loadVdbBinding(st,scope.bindingId,binding,error) || !correctSession(binding,session_,error))return false;
    const auto encoded=scopeJson(scope);
    int page=0;
    {
        Transaction tx(st,error);
        if(!tx.active || !st.exec("INSERT INTO vdb_exchange_scan(id,binding,scope,page) VALUES(?,?,?,1) ON CONFLICT(id) DO NOTHING",
            {q(scanId),q(binding.id),encoded},error) || !scanState(st,scanId,encoded,page,finished,error) || !tx.commit(error))return false;
    }
    if(finished)return true;
    try{
        if(!authorized(transport_,binding,scope.packageId,scope.bot,error))return false;
        ResourceQuery query;
        query.bot=scope.bot;query.projectId=binding.projectId;query.packageId=scope.packageId;
        query.startTime=scope.startTime;query.endTime=scope.endTime;query.typeIds={binding.typeId};
        query.bos=scope.bos;query.current=page;query.size=scope.pageSize;
        query.omitOtherDatasets=true;
        const auto found=transport_.resources(query);
        const auto wireRows=static_cast<qint64>(found.records.size())+found.excludedRecords;
        const auto offset=(static_cast<qint64>(page)-1)*scope.pageSize;
        const auto end=offset+wireRows;
        if(found.total<0 || end>found.total || (end<found.total && wireRows!=scope.pageSize) ||
           page==std::numeric_limits<int>::max()) return fail(error,"VdbScanPageCoverageChanged");
        Transaction tx(st,error);
        int actualPage=0;bool alreadyDone=false;
        if(!tx.active || !scanState(st,scanId,encoded,actualPage,alreadyDone,error))return false;
        if(actualPage!=page || alreadyDone){finished=alreadyDone;return tx.commit(error);}
        // Older projects have only the page checkpoint. Start tracking their wire total
        // on the next page; keep this extension local to a writable discovery operation.
        QSqlQuery snapshot;
        if(!st.exec("CREATE TABLE IF NOT EXISTS vdb_exchange_scan_page(scan_id TEXT NOT NULL REFERENCES vdb_exchange_scan(id),"
                   "page INTEGER NOT NULL,total INTEGER NOT NULL,wire_rows INTEGER NOT NULL,excluded INTEGER NOT NULL,duplicates INTEGER NOT NULL,"
                   "PRIMARY KEY(scan_id,page)) WITHOUT ROWID",{},error) ||
           !st.exec("SELECT total FROM vdb_exchange_scan_page WHERE scan_id=? ORDER BY page LIMIT 1",{q(scanId)},error,&snapshot))return false;
        if(snapshot.next() && snapshot.value(0).toLongLong()!=found.total)return fail(error,"VdbScanPageCoverageChanged");
        snapshot.finish();
        int duplicates=0;
        for(const auto& r:found.records){
            if(r.typeId!=binding.typeId || r.typeCode!=binding.downloadModel.typeCode ||
               (!r.bot.empty() && r.bot!=scope.bot) ||
               (!scope.bos.empty() && std::find(scope.bos.begin(),scope.bos.end(),r.bo)==scope.bos.end()))
                return fail(error,"VdbResourceOutsideScope");
            const auto* model=vdbDatasetByCode(r.typeCode);
            const bool ok=fileFormat(r.dataType)==model->formats[0] && !r.resourceName.empty();
            QSqlQuery write;
            if(!st.exec("INSERT INTO vdb_exchange_inbox(scan_id,binding,resource,name,type_id,bo,bot,crs,format,package_id,stage,error) "
                        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(scan_id,resource,type_id) DO NOTHING",
                {q(scanId),q(binding.id),q(r.resourceId),q(r.resourceName),q(r.typeId),q(r.bo),q(scope.bot),
                 q(r.crs),q(r.dataType),q(scope.packageId),ok?"discovered":"review",ok?QVariant():QVariant("VdbResourceMetadataMismatch")},error,&write))return false;
            if(write.numRowsAffected()==0){
                ++duplicates;
                QSqlQuery prior;
                if(!st.exec("SELECT 1 FROM vdb_exchange_inbox WHERE scan_id=? AND resource=? AND type_id=? AND name=? "
                            "AND bo=? AND bot=? AND crs=? AND format=?",{q(scanId),q(r.resourceId),q(r.typeId),q(r.resourceName),
                             q(r.bo),q(scope.bot),q(r.crs),q(r.dataType)},error,&prior))return false;
                if(!prior.next())return fail(error,"VdbDuplicateResourceMetadataChanged");
            }
        }
        const bool done=end==found.total;
        if(!st.exec("INSERT INTO vdb_exchange_scan_page VALUES(?,?,?,?,?,?)",
            {q(scanId),page,qlonglong(found.total),wireRows,found.excludedRecords,duplicates},error) ||
           !st.exec("UPDATE vdb_exchange_scan SET page=?,done=? WHERE id=? AND page=?",{page+1,done,q(scanId),page},error) ||
           !tx.commit(error))return false;
        finished=done;
        return true;
    }catch(const TransportError& e){return fail(error,failureCode(e.kind()));}
}

bool WorkstationSync::listInbox(DataService& service,long long after,int limit,std::vector<ReceiveTask>& result,std::string& error) {
    error.clear();result.clear();
    if(after<0 || limit<=0 || limit>1000)return fail(error,"VdbInvalidPage");
    const auto& st=service.impl_->store;
    QSqlQuery rows;
    if(!checkVdbSchema(st,error) || !st.exec(QString("SELECT ")+taskColumns+
        ",local_path,sha,"+targetCrsColumn+" FROM vdb_exchange_inbox WHERE id>? ORDER BY id LIMIT ?",{after,limit},error,&rows))return false;
    while(rows.next()){
        auto task=taskFrom(rows);
        task.storedPath=s(rows.value(15).toString());task.sha256=s(rows.value(16).toString());
        task.targetCrs=s(rows.value(17).toString());
        result.push_back(std::move(task));
    }
    return true;
}
bool WorkstationSync::inbox(long long after,int limit,std::vector<ReceiveTask>& result,std::string& error)const {
    return listInbox(service_,after,limit,result,error);
}

bool WorkstationSync::receiveStep(long long id,const std::vector<WellboreRef>& owners,std::string& error) {
    error.clear();
    auto& st=service_.impl_->store;
    if(st.readOnly)return fail(error,"VdbWritableProjectRequired");
    if(id<=0 || !checkVdbSchema(st,error))return error.empty()?fail(error,"VdbInboxIdInvalid"):false;
    const auto owner=QUuid::createUuid().toString(QUuid::WithoutBraces);
    qint64 generation=0;
    ReceiveTask task;
    QString path,sha;
    QByteArray disposition;
    VdbBinding binding;
    {
        Transaction tx(st,error);
        QSqlQuery row;
        if(!tx.active || !st.exec(QString("SELECT ")+taskColumns+",generation,local_path,sha,disposition,lease_end>unixepoch(),next_attempt>unixepoch(),"
            "(SELECT done FROM vdb_exchange_scan WHERE id=vdb_exchange_inbox.scan_id),"+targetCrsColumn+
            " FROM vdb_exchange_inbox WHERE id=?",{id},error,&row))return false;
        if(!row.next())return fail(error,"VdbInboxNotFound");
        task=taskFrom(row);
        generation=row.value(15).toLongLong()+1;path=row.value(16).toString();sha=row.value(17).toString();
        disposition=row.value(18).toByteArray();
        const bool occupied=row.value(19).toBool(),deferred=row.value(20).toBool();
        const bool scanComplete=row.value(21).toBool();
        task.targetCrs=s(row.value(22).toString());
        row.finish();
        if(!loadVdbBinding(st,task.bindingId,binding,error) || !correctSession(binding,session_,error))return false;
        if(task.stage=="published" || task.stage=="conflict")return tx.commit(error);
        if(task.stage=="failed" || task.stage=="review"){error=task.diagnostic;return false;}
        // Another page can repeat this identity with different ownership or metadata.
        if(task.stage=="discovered" && !scanComplete)return fail(error,"VdbScanNotComplete");
        if(occupied)return fail(error,"VdbReceiveLeaseBusy");
        if(task.stage=="requesting"){
            if(!st.exec("UPDATE vdb_exchange_inbox SET stage='review',error='VdbReceiveConversionUnknown',owner=NULL,lease_end=0 WHERE id=?",
                        {id},error) || !tx.commit(error))return false;
            return fail(error,"VdbReceiveConversionUnknown");
        }
        if(deferred)return fail(error,"VdbReceiveRetryDeferred");
        if(task.stage!="discovered" && task.stage!="converting" && task.stage!="ready" &&
           task.stage!="downloaded" && task.stage!="needs-owner")return fail(error,"VdbInboxStateInvalid");
        if(!st.exec("UPDATE vdb_exchange_inbox SET owner=?,generation=?,lease_end=unixepoch()+90 WHERE id=? AND lease_end<=unixepoch()",
                    {owner,generation,id},error,&row))return false;
        if(row.numRowsAffected()!=1)return fail(error,"VdbReceiveLeaseBusy");
        if(!tx.commit(error))return false;
    }
    // QNetworkAccessManager pumps the worker's event loop during a long transfer.
    // The hashing and parsing loops call the same heartbeat outside that event loop.
    const QVariantList fence{id,owner,generation};
    bool lost=false;
    bool publishing=false;
    std::uint64_t publicationRenewals=0;
    QElapsedTimer clock;clock.start();
    auto renew=[&]{
        const bool inPublication=publishing && st.journalTransaction;
        // Refresh at the publication boundary as well as every twenty seconds.
        // The private counter certifies only the single, fenced inbox row.
        if(lost || (clock.elapsed()<20000 && !(inPublication && publicationRenewals==0)))return lost;
        std::string localError;
        lost=!fencedUpdate(st,"UPDATE vdb_exchange_inbox SET lease_end=unixepoch()+90 WHERE id=? AND owner=? AND generation=? AND lease_end>unixepoch()",
                           fence,localError);
        if(!lost && inPublication)++publicationRenewals;
        clock.restart();return lost;
    };
    QTimer timer;timer.setInterval(21000);
    QObject::connect(&timer,&QTimer::timeout,[&]{renew();});timer.start();
    auto update=[&](const QString& assignments,QVariantList args,bool release){
        if(lost)return fail(error,"VdbReceiveLeaseExpired");
        const QString lease=release?",owner=NULL,lease_end=0":"";
        args.append(fence);
        return fencedUpdate(st,"UPDATE vdb_exchange_inbox SET "+assignments+lease+
                            " WHERE id=? AND owner=? AND generation=? AND lease_end>unixepoch()",args,error);
    };
    auto failure=[&](std::string message,const char* stage,bool retry){
        const QString delay=retry?"unixepoch()+MIN(300,1 << MIN(attempts+1,8))":"0";
        if(!update("stage=?,error=?,attempts=attempts+1,next_attempt="+delay,{QString::fromLatin1(stage),q(message)},true))return false;
        error=message;return false;
    };
    const bool local=task.stage=="downloaded" || task.stage=="needs-owner";
    const auto fmt=fileFormat(task.format);
    const auto* group=vdbDatasetByCode(binding.downloadModel.typeCode);
    if(!group || fmt!=group->formats[0] || task.typeId!=binding.typeId)
        return failure("VdbReceiveModelChanged","review",false);
    try {
        if(!local && !authorized(transport_,binding,task.packageId,task.bot,error))
            return failure(error,task.stage.c_str(),true);
        if(task.stage=="discovered"){
            // A process loss between POST and saving its log must not cause an
            // unattended repeat of the accepted conversion request.
            if(!update("stage='requesting',error=NULL",{},false))return false;
            task.stage="requesting";
            const auto logs=transport_.requestDownload(task.bot,task.typeId,
                {{task.resourceId,task.bo,task.bot,task.resourceName}},task.targetCrs.empty()?task.crs:task.targetCrs);
            if(logs.size()!=1 || logs.front().resourceId!=task.resourceId || logs.front().logId.empty())
                return failure("VdbDownloadLogAssociation","review",false);
            return update("stage='converting',log_id=?,error=NULL,attempts=0,next_attempt=0",{q(logs.front().logId)},true);
        }
        if(task.stage=="converting"){
            const auto states=transport_.statuses({task.logId});
            if(states.size()!=1 || states.front().logId!=task.logId ||
               states.front().resourceId!=task.resourceId || states.front().typeId!=task.typeId)
                return failure("VdbConversionReceiptMismatch","review",false);
            const auto& status=states.front();
            if(status.state==ExchangeState::Fail)
                return failure("VdbConversionFailed: "+status.errorType+" "+status.errorMessage,"failed",false);
            if(status.state!=ExchangeState::Success)
                return update("stage='converting',error=NULL,attempts=attempts+1,next_attempt=unixepoch()+MIN(60,1 << MIN(attempts+1,5))",{},true);
            if(status.fileId.empty())return failure("VdbConvertedFileIdMissing","review",false);
            return update("stage='ready',file_id=?,error=NULL,attempts=0,next_attempt=0",{q(status.fileId)},true);
        }
        if(task.stage=="ready"){
            QTemporaryDir tmp(QDir(st.root).filePath(".vdb-inbox-XXXXXX"));
            if(!tmp.isValid())return failure("VdbReceiveStagingUnavailable","ready",true);
            const auto destination=tmp.filePath("payload");
            const auto download=transport_.download(task.fileId,s(destination));
            const auto header=QByteArray::fromStdString(download.contentDisposition);
            VdbAsset asset;
            if(!sealVdbAsset(st,destination,fmt,download.sha256,asset,error,renew))
                return failure(error,"ready",true);
            if(download.bytes!=asset.bytes)
                return failure("VdbDownloadIntegrityMismatch","review",false);
            // blob paths are generated locally. A wire filename (including
            // RFC 5987 extended UTF-8 form) is retained separately for publication.
            bool generated=false;
            const bool validName=!memberKey(fmt,header,generated).empty();
            if(!update("stage=?,local_path=?,sha=?,disposition=?,error=?,attempts=0,next_attempt=0",
                {validName?"downloaded":"review",asset.relativePath,asset.sha256,header,
                 validName?QVariant():QVariant("VdbOriginalFileNameUnconfirmed")},true))return false;
            return validName || fail(error,"VdbOriginalFileNameUnconfirmed");
        }
        bool generated=false;
        const auto name=memberKey(fmt,disposition,generated);
        if(name.empty())return failure("VdbOriginalFileNameUnconfirmed","review",false);
        VdbResourceInput input;
        input.bindingId=binding.id;input.packageId=task.packageId;input.bo=task.bo;input.bot=task.bot;
        input.resourceId=task.resourceId;input.resourceName=task.resourceName;
        input.crs=task.targetCrs.empty()?task.crs:task.targetCrs;
        input.verifyConvertedCrs=!task.targetCrs.empty();
        input.inboxId=id;input.inboxGeneration=generation;input.inboxOwner=s(owner);
        input.files.push_back({name,task.fileId,task.logId,s(st.absolutePath(path)),s(sha),fmt,owners});
        input.files.back().generatedMemberName=generated;
        VdbPublication result;
        publishing=true;
        if(VdbProject(service_).receiveWithLease(input,result,error,renew,&publicationRenewals))return true;
        if(error.starts_with("VdbWellboreBinding") || error=="Unknown wellbore target" ||
           error=="Invalid wellbore target" || error=="Source UWI does not match bound well")
            return failure(error,"needs-owner",false);
        if(error.starts_with("Conflicting "))
            return failure("VdbScientificConflict: "+error,"review",false);
        // A sealed file, registration and mapping are immutable. Re-running
        // an unchanged contract/type/semantic failure cannot repair it.
        if(error.starts_with("Vdb") && error!="VdbAssetBusy" && error!="VdbAssetStagingUnavailable" &&
           error!="VdbAssetWriteFailed" && error!="VdbAssetFlushFailed" && error!="VdbAssetDirectoryUnavailable" &&
           error!="VdbReceiveLeaseExpired") return failure(error,"review",false);
        return failure(error,"downloaded",true);
    }catch(const TransportError& e){
        if(task.stage=="requesting"){
            if(e.kind()==TransportFailure::Authentication || e.kind()==TransportFailure::Permission)
                return failure(failureCode(e.kind()),"discovered",true);
            return failure("VdbReceiveConversionUnknown","review",false);
        }
        const bool retry=e.kind()==TransportFailure::Network || e.kind()==TransportFailure::RemoteFailure ||
            e.kind()==TransportFailure::Authentication || e.kind()==TransportFailure::Permission || e.kind()==TransportFailure::LocalFile;
        return failure(failureCode(e.kind()),retry?task.stage.c_str():"review",retry);
    }
}

bool WorkstationSync::resumeReceive(long long id,const std::string& expected,const std::string& evidence,
                                    const std::string& suppliedLog,std::string& error) {
    error.clear();
    auto& st=service_.impl_->store;
    if(st.readOnly || id<=0 || q(evidence).trimmed().isEmpty() || evidence.size()>4096 || expected.empty())
        return fail(error,"VdbReceiveReviewInvalid");
    QSqlQuery row;
    if(!checkVdbSchema(st,error) || !st.exec(QString("SELECT ")+taskColumns+
       ",generation,local_path,sha,disposition FROM vdb_exchange_inbox WHERE id=?",{id},error,&row))return false;
    if(!row.next())return fail(error,"VdbInboxNotFound");
    const auto task=taskFrom(row);
    const auto generation=row.value(15).toLongLong();
    const bool sealed=!row.value(16).toString().isEmpty() && !row.value(17).toString().isEmpty();
    bool generated=false;
    const auto filename=memberKey(fileFormat(task.format),row.value(18).toByteArray(),generated);
    row.finish();
    if((task.stage!="failed" && task.stage!="review" && task.stage!="needs-owner") || task.diagnostic!=expected)
        return fail(error,"VdbReceiveReviewStale");
    VdbBinding binding;
    if(!loadVdbBinding(st,task.bindingId,binding,error) || !correctSession(binding,session_,error))return false;
    std::string next,log=task.logId;
    if(sealed){
        if(filename.empty() || !suppliedLog.empty())return fail(error,"VdbReceiveNeedsCorrectedSource");
        next="downloaded";
    }else{
        if(task.stage=="failed" || expected=="VdbResourceMetadataMismatch")
            return fail(error,"VdbReceiveNeedsCorrectedSource");
        if(log.empty())log=suppliedLog;
        if(log.empty() || (!suppliedLog.empty() && log!=suppliedLog))return fail(error,"VdbDownloadLogEvidenceRequired");
        try {
            if(!authorized(transport_,binding,task.packageId,task.bot,error))return false;
            const auto statuses=transport_.statuses({log});
            if(statuses.size()!=1 || statuses.front().resourceId!=task.resourceId || statuses.front().typeId!=task.typeId ||
               statuses.front().logId!=log || statuses.front().state==ExchangeState::Fail)
                return fail(error,"VdbConversionReceiptMismatch");
        }catch(const TransportError& e){return fail(error,failureCode(e.kind()));}
        next="converting";
    }
    Transaction tx(st,error);
    if(!tx.active || !st.exec("UPDATE vdb_exchange_inbox SET stage=?,log_id=?,error=NULL,attempts=0,next_attempt=0,generation=generation+1 "
        "WHERE id=? AND stage=? AND error=? AND generation=? AND lease_end<=unixepoch()",
        {q(next),q(log),id,q(task.stage),q(expected),generation},error,&row))return false;
    if(row.numRowsAffected()!=1)return fail(error,"VdbReceiveReviewStale");
    return st.exec("INSERT INTO vdb_exchange_receive_review(task,generation,diagnostic,evidence,log_id,resume_stage) VALUES(?,?,?,?,?,?)",
                   {id,generation,q(expected),q(evidence),q(log),q(next)},error) && tx.commit(error);
}
} // namespace paleo::data::vdb
