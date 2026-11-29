#include "project_codec_p.h"
#include "../transport_p.h"
#include "paleo_data/service.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimeZone>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <set>

namespace paleo::data::vdb::ipc {
using namespace wire;
namespace {
using Obj=QJsonObject;
constexpr int maxSubscriptions=128;
Obj loadState(const QString& path){
    QFile f(path);
    if(!f.exists())return {};
    if(!f.open(QIODevice::ReadOnly)||f.size()>16*1024*1024)
        throw TransportError(TransportFailure::LocalFile,"VDB subscription state cannot be read");
    auto doc=QJsonDocument::fromJson(f.readAll());
    check(doc.isObject() && doc.object().value("version")==1 && doc.object().value("subscriptions").isObject(),
          "Unrecognized VDB subscription state");
    return doc.object().value("subscriptions").toObject();
}
void save(const QString& path,const Obj& all){
    const auto data=QJsonDocument(Obj{{"version",1},{"subscriptions",all}}).toJson(QJsonDocument::Compact);
    if(data.size()>16*1024*1024)throw TransportError(TransportFailure::Limit,"VDB subscription state exceeds budget");
    QSaveFile f(path);f.setDirectWriteFallback(false);
    if(!f.open(QIODevice::WriteOnly)|| f.write(data)!=data.size() || !f.commit())
        throw TransportError(TransportFailure::LocalFile,"Could not persist workstation subscriptions");
}
QString key(const WorkspaceRef& p,const std::string& binding){
    auto bytes=QJsonDocument(QJsonArray{q(p.directory),q(p.storeId),q(p.generation),q(binding)}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
std::string clockAt(qint64 seconds,const QTimeZone& zone){
    return utf(QDateTime::fromSecsSinceEpoch(seconds,zone).toString("yyyy-MM-dd HH:mm:ss"));
}
void checked(bool success,const std::string& error){if(!success)throw TransportError(TransportFailure::LocalFile,error);}
void validateBinding(DataService& db,const Subscription& s){
    std::string error;VdbBinding b;
    checked(VdbProject(db).binding(s.scope.bindingId,b,error),error);
    const auto& target=s.connection.settings;
    require(b.environment==target.expectedBaseUrl && b.software==target.software && b.softwareVersion==target.softwareVersion,
            "Subscription connection differs from immutable software binding");
    require((!s.receiveEnabled||b.downloadEnabled) && (!s.sendEnabled||b.uploadEnabled),"Disabled binding direction");
}
void cycle(const QString& path,Obj& all,const QString& k,Obj& state,const QString& worker,const ConnectionFactory& create){
    auto s=decodeSubscription(state.value("config").toObject());
    DataService db;
    openWorkspace(db,s.project,false,false);
    validateBinding(db,s);
    const auto now=QDateTime::currentSecsSinceEpoch();
    const QTimeZone zone(QByteArray::fromStdString(s.timeZoneId));
    require(zone.isValid(),"Subscription time zone is invalid");
    auto owned=create(s.connection);auto& transport=*owned;
    bool connected=false;
    auto authenticate=[&]{if(!connected){transport.authenticate();connected=true;}};
    WorkstationSync sync(db,transport,s.connection.settings);
    auto persist=[&]{all.insert(k,state);save(path,all);};
    // An in-progress scan keeps its cutoff and UUID across process restarts.
    if(s.receiveEnabled){
        auto scope=s.scope;
        try{
        if(!state.contains("scanId")){
            state.insert("scanId",QUuid::createUuid().toString(QUuid::WithoutBraces));
            state.insert("scanEnd",now);persist();
        }
        const auto cutoff=state.value("scanEnd").toInteger();
        const bool history=state.value("phase")=="history";
        if(!history){
            scope.packageId.clear();
            scope.startTime=clockAt(state.value("coveredAt").toInteger()-s.overlapSeconds,zone);
            scope.endTime=clockAt(cutoff,zone);
        }
        std::string error;bool done=false;
        authenticate();
        checked(sync.discover(utf(state.value("scanId").toString()),scope,done,error),error);
        if(done){
            if(!history)state.insert("coveredAt",cutoff);
            state.insert("phase","incremental");state.remove("scanId");state.remove("scanEnd");
        }
        persist();
        state.insert("next",now+(done && !history?s.intervalSeconds:1));
        }catch(const std::exception& e){
            state.insert("lastError",QString::fromUtf8(e.what()).left(512));state.insert("next",now+60);
        }
        const auto after=state.value("inboxCursor").toInteger();
        std::string error;
        std::vector<ReceiveTask> tasks;checked(sync.inbox(after,64,tasks,error),error);
        for(const auto& task:tasks){
            state.insert("inboxCursor",task.id);
            if(task.bindingId!=s.scope.bindingId || (task.stage!="discovered" && task.stage!="requesting" &&
               task.stage!="converting" && task.stage!="ready" && task.stage!="downloaded" && task.stage!="needs-owner"))continue;
            // A job must match the operator's selected object scope. Historical package
            // selection only restricts the initial scan; later discoveries are incremental.
            if(task.bot!=s.scope.bot || (!scope.bos.empty() && std::find(scope.bos.begin(),scope.bos.end(),task.bo)==scope.bos.end()))continue;
            std::vector<WellboreRef> owners;
            for(const auto& rule:s.confirmedOwners)if(rule.bo==task.bo && rule.bot==task.bot){owners=rule.owners;break;}
            if(task.stage=="needs-owner" && owners.empty())continue;
            persist();
            if(!connected && (task.stage=="discovered" || task.stage=="converting" || task.stage=="ready"))continue;
            if(!sync.receiveStep(task.id,owners,error))state.insert("lastError",q(error));
            break;
        }
        if(tasks.empty() || (state.value("inboxCursor").toInteger()==tasks.back().id && tasks.size()<64))
            state.insert("inboxCursor",0);
    }
    if(s.sendEnabled){
        std::string error;
        VdbJobs jobs(db);
        // A restored database must not retransmit an operation whose local durable
        // and session-external transmission records disagree.
        if(state.contains("sendFence")){
            const auto fence=state.value("sendFence").toObject();
            VdbJob seen;
            if(!jobs.get(fence.value("id").toInteger(),seen,error) || seen.revision!=fence.value("revision").toInteger() ||
               seen.commandId!=utf(fence.value("command").toString()) ||
               (!fence.value("logId").toString().isEmpty() && q(seen.logId)!=fence.value("logId").toString()) ||
               (fence.value("uncertain").toBool() && (seen.stage==VdbJobStage::Ready || seen.stage==VdbJobStage::Uploading ||
                                                       seen.stage==VdbJobStage::Submitting))){
                state.insert("sendingHeld",true);state.insert("lastError","VdbRecoveryReconciliationRequired");persist();return;
            }
        }
        if(state.value("sendingHeld").toBool()){
            state.insert("lastError","VdbRecoveryReconciliationRequired");state.insert("next",now+60);
            persist();return;
        }
        std::vector<VdbJob> pending;checked(jobs.list(state.value("jobCursor").toInteger(),64,pending,error),error);
        for(const auto& j:pending){
            state.insert("jobCursor",j.id);
            if(j.target.bindingId!=s.scope.bindingId || (j.stage!=VdbJobStage::Ready&&j.stage!=VdbJobStage::Uploading&&
               j.stage!=VdbJobStage::Submitting&&j.stage!=VdbJobStage::WaitingConversion))continue;
            authenticate();
            Obj fence{{"id",j.id},{"command",q(j.commandId)},{"revision",j.revision},{"logId",q(j.logId)},{"uncertain",true}};
            state.insert("sendFence",fence);persist();
            const auto sent=sync.sendStep({j.id},utf(worker),error);
            if(!sent)state.insert("lastError",q(error));
            VdbJob actual;
            if(jobs.get(j.id,actual,error)){
                fence.insert("logId",q(actual.logId));
                fence.insert("uncertain",actual.stage==VdbJobStage::SubmissionUnknown || actual.stage==VdbJobStage::Submitting);
                state.insert("sendFence",fence);
            }
            break;
        }
        if(pending.empty() || (state.value("jobCursor").toInteger()==pending.back().id && pending.size()<64))state.insert("jobCursor",0);
        if(!s.receiveEnabled)state.insert("next",now+s.intervalSeconds);
    }
    persist();
}
}
QJsonObject subscriptionCommand(const QString& path,const QString& op,const QJsonObject& data){
    auto all=loadState(path);
    if(op=="startSync"){
        const auto command=field(data,"commandId");require(command.size()<=256,"Invalid subscription command ID");
        auto config=object(data.value("subscription"),"Missing subscription");
        auto s=decodeSubscription(config);
        require(s.receiveEnabled || s.sendEnabled,"No enabled exchange direction");
        require(!s.receiveEnabled || !s.scope.packageId.empty() || (!s.scope.startTime.empty() && !s.scope.endTime.empty()),
                "Select a historical batch or a bounded initial time window");
        require(s.intervalSeconds>=1 && s.intervalSeconds<=86400 && s.overlapSeconds>=0 && s.overlapSeconds<=2592000,
                "Invalid subscription intervals");
        require(s.scope.pageSize>0 && s.scope.pageSize<=512 && QTimeZone(QByteArray::fromStdString(s.timeZoneId)).isValid(),
                "Invalid subscription page size or time zone");
        std::set<std::pair<std::string,std::string>> exact;
        for(const auto& r:s.confirmedOwners)require(!r.owners.empty() && exact.emplace(r.bot,r.bo).second,"Invalid or duplicate owner rule");
        DataService db;auto actual=openWorkspace(db,s.project,false,false);
        require(s.project.directory==actual.directory,"Subscription requires canonical project directory");
        validateBinding(db,s);
        auto k=key(s.project,s.scope.bindingId);
        auto old=all.value(k).toObject();
        auto history=old.value("commands").toObject();
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(config).toJson(QJsonDocument::Compact),
            QCryptographicHash::Sha256).toHex());
        if(history.contains(q(command))){
            require(history.value(q(command))==digest,"Command ID was reused with different settings");return {};
        }
        require(history.size()<8192,"Subscription command ledger exceeds budget");
        history.insert(q(command),digest);
        require(!old.value("active").toBool(),"Pause an active subscription before changing its scope");
        require(all.contains(k)||all.size()<maxSubscriptions,"Subscription count exceeds budget");
        const auto now=QDateTime::currentSecsSinceEpoch();
        Obj state{{"command",q(command)},{"config",config},{"active",true},{"phase","history"},{"coveredAt",now},{"next",now}};
        state.insert("commands",history);
        if(old.contains("sendFence"))state.insert("sendFence",old.value("sendFence"));
        if(old.value("sendingHeld").toBool())state.insert("sendingHeld",true);
        all.insert(k,state);save(path,all);return {};
    }
    const auto p=decodeWorkspace(data.value("project").toObject());
    auto k=key(p,field(data,"bindingId"));auto state=all.value(k).toObject();
    if(op=="pauseSync"){
        if(!state.isEmpty()){state.insert("active",false);all.insert(k,state);save(path,all);}return {};
    }
    require(op=="syncStatus","Invalid subscription command");
    auto covered=state.value("coveredAt").toInteger();
    return {{"active",state.value("active").toBool()},{"lastError",state.value("lastError").toString()},
        {"phase",state.value("phase").toString()},{"coveredThrough",covered?QDateTime::fromSecsSinceEpoch(covered,QTimeZone::UTC).toString(Qt::ISODate):QString()}};
}
void releaseReviewedFence(const QString& path,const WorkspaceRef& project,const VdbJob& job){
    if(job.evidence.empty())return;
    auto all=loadState(path);auto k=key(project,job.target.bindingId);auto state=all.value(k).toObject();
    if(!state.value("sendingHeld").toBool())return;
    const auto old=state.value("sendFence").toObject();
    if(old.value("id").toInteger()!=job.id || old.value("command").toString()!=q(job.commandId) ||
       old.value("revision").toInteger()!=job.revision)return;
    state.remove("sendingHeld");state.remove("sendFence");state.remove("lastError");state.insert("next",QDateTime::currentSecsSinceEpoch());
    all.insert(k,state);save(path,all);
}
void advanceSubscriptions(const QString& path,const QString& worker,const ConnectionFactory& create){
    auto all=loadState(path);const auto now=QDateTime::currentSecsSinceEpoch();
    QString pick;qint64 earliest=std::numeric_limits<qint64>::max();
    for(auto it=all.begin();it!=all.end();++it) {
        const auto s=it.value().toObject();const auto due=s.value("next").toInteger();
        if(s.value("active").toBool() && due<=now && due<earliest){pick=it.key();earliest=due;}
    }
    if(pick.isEmpty())return;
    auto state=all.value(pick).toObject();
    state.remove("lastError");
    try{cycle(path,all,pick,state,worker,create);}
    catch(const std::exception& e){
        state.insert("lastError",QString::fromUtf8(e.what()).left(512));state.insert("next",now+60);
    }
    all.insert(pick,state);save(path,all);
}
} // namespace paleo::data::vdb::ipc
