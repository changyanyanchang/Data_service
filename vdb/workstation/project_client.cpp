#include "project_codec_p.h"
#include <QJsonArray>

namespace paleo::data::vdb {
using namespace ipc;
namespace {
constexpr int projectDeadline=600000;
}
WorkspaceRef WorkstationClient::identifyProject(const std::string& directory) const {
    return decodeWorkspace(call(channel_,"identifyProject",{{"directory",QString::fromStdString(directory)}},projectDeadline));
}
void WorkstationClient::bindProject(const WorkspaceRef& p,const VdbBinding& b) const {
    call(channel_,"bindProject",{{"project",encode(p)},{"binding",encode(b)}},projectDeadline);
}
bool WorkstationClient::discover(const WorkspaceRef& p,const AgentConnection& c,const std::string& scanId,const ReceiveScope& s) const {
    return call(channel_,"discover",{{"project",encode(p)},{"connection",encode(c)},{"scanId",QString::fromStdString(scanId)},
        {"scope",encode(s)}},projectDeadline).value("finished").toBool();
}
std::vector<ReceiveTask> WorkstationClient::inbox(const WorkspaceRef& p,long long after,int limit) const {
    const auto data=call(channel_,"inbox",{{"project",encode(p)},{"after",after},{"limit",limit}},projectDeadline);
    std::vector<ReceiveTask> result;
    for(const auto& value:data.value("items").toArray())result.push_back(decodeTask(value.toObject()));return result;
}
void WorkstationClient::receiveStep(const WorkspaceRef& p,const AgentConnection& c,long long id,const std::vector<WellboreRef>& owners) const {
    call(channel_,"receiveStep",{{"project",encode(p)},{"connection",encode(c)},{"id",id},{"owners",encodeOwners(owners)}},projectDeadline);
}
VdbJob WorkstationClient::confirmResult(const WorkspaceRef& p,const std::string& command,long long rev,const VdbSendOptions& target) const {
    return decodeJob(call(channel_,"confirmResult",{{"project",encode(p)},{"commandId",QString::fromStdString(command)},
        {"revision",rev},{"target",encode(target)}},projectDeadline));
}
std::vector<VdbJob> WorkstationClient::jobs(const WorkspaceRef& p,long long after,int limit) const {
    const auto data=call(channel_,"jobs",{{"project",encode(p)},{"after",after},{"limit",limit}},projectDeadline);
    std::vector<VdbJob> result;
    for(const auto& value:data.value("items").toArray())result.push_back(decodeJob(value.toObject()));return result;
}
void WorkstationClient::sendStep(const WorkspaceRef& p,const AgentConnection& c,const std::vector<long long>& ids) const {
    call(channel_,"sendStep",{{"project",encode(p)},{"connection",encode(c)},{"ids",encodeIds(ids)}},projectDeadline);
}
void WorkstationClient::reconcileSubmission(const WorkspaceRef& p,long long id,const std::string& log,const std::string& evidence) const {
    call(channel_,"reconcile",{{"project",encode(p)},{"id",id},{"logId",QString::fromStdString(log)},
        {"evidence",QString::fromStdString(evidence)}},projectDeadline);
}
void WorkstationClient::recordReadBack(const WorkspaceRef& p,long long id,const std::string& evidence) const {
    call(channel_,"readBack",{{"project",encode(p)},{"id",id},{"evidence",QString::fromStdString(evidence)}},projectDeadline);
}
void WorkstationClient::adoptIncoming(const WorkspaceRef& p,long long head,long long incoming) const {
    call(channel_,"adoptIncoming",{{"project",encode(p)},{"currentRevision",head},{"incoming",incoming}},projectDeadline);
}
void WorkstationClient::keepLocal(const WorkspaceRef& p,long long current,long long incoming,const std::string& evidence) const {
    call(channel_,"keepLocal",{{"project",encode(p)},{"currentRevision",current},{"incoming",incoming},
        {"evidence",QString::fromStdString(evidence)}},projectDeadline);
}
void WorkstationClient::resumeReceive(const WorkspaceRef& p,const AgentConnection& c,long long id,const std::string& expected,
        const std::string& evidence,const std::string& log) const {
    call(channel_,"resumeReceive",{{"project",encode(p)},{"connection",encode(c)},{"id",id},{"diagnostic",QString::fromStdString(expected)},
        {"evidence",QString::fromStdString(evidence)},{"logId",QString::fromStdString(log)}},projectDeadline);
}
void WorkstationClient::reviewRestoredBinding(const WorkspaceRef& p,const std::string& binding,const std::string& evidence) const {
    call(channel_,"reviewRestoredBinding",{{"project",encode(p)},{"bindingId",QString::fromStdString(binding)},
        {"evidence",QString::fromStdString(evidence)}},projectDeadline);
}
void WorkstationClient::releaseRestoredUnsubmitted(const WorkspaceRef& p,long long id,const std::string& evidence) const {
    call(channel_,"releaseRestoredUnsubmitted",{{"project",encode(p)},{"id",id},{"evidence",QString::fromStdString(evidence)}},projectDeadline);
}
RevisionSummary WorkstationClient::revision(const WorkspaceRef& p,long long id) const {
    auto o=call(channel_,"revision",{{"project",encode(p)},{"id",id}},projectDeadline);
    RevisionSummary r;r.revisionId=o.value("revision").toInteger();r.currentRevisionId=o.value("current").toInteger();
    r.bindingId=o.value("bindingId").toString().toStdString();r.resourceId=o.value("resourceId").toString().toStdString();
    r.resourceName=o.value("name").toString().toStdString();r.bo=o.value("bo").toString().toStdString();
    r.bot=o.value("bot").toString().toStdString();r.origin=o.value("origin").toString().toStdString();
    for(const auto& m:o.value("members").toArray())r.members.push_back(m.toString().toStdString());
    return r;
}
std::vector<VdbRecord> WorkstationClient::records(const WorkspaceRef& p,long long id,int member,long long first,int limit) const {
    auto o=call(channel_,"records",{{"project",encode(p)},{"id",id},{"member",member},{"first",first},{"limit",limit}},projectDeadline);
    std::vector<VdbRecord> rows;
    for(const auto& item:o.value("items").toArray()){
        VdbRecord row;
        for(const auto& value:item.toArray()){
            auto prop=value.toObject();row.properties.push_back({prop.value("row").toInt(),prop.value("code").toString().toStdString(),
                prop.value("valueJson").toString().toStdString()});
        }
        rows.push_back(std::move(row));
    }
    return rows;
}
VdbPublication WorkstationClient::editResult(const WorkspaceRef& p,long long head,const std::vector<VdbFieldEdit>& changes) const {
    QJsonArray edits;for(const auto& c:changes)edits.append(QJsonObject{{"member",c.memberIndex},{"record",c.recordIndex},
        {"code",QString::fromStdString(c.wireCode)},{"valueJson",QString::fromStdString(c.valueJson)}});
    const auto o=call(channel_,"edit",{{"project",encode(p)},{"current",head},{"changes",edits}},projectDeadline);
    return {o.value("object").toInteger(),o.value("revision").toInteger(),o.value("current").toInteger(),
        o.value("duplicate").toBool(),o.value("conflict").toBool()};
}
void WorkstationClient::startSync(const std::string& commandId,const Subscription& s) const {
    call(channel_,"startSync",{{"commandId",QString::fromStdString(commandId)},{"subscription",encode(s)}},projectDeadline);
}
void WorkstationClient::pauseSync(const WorkspaceRef& p,const std::string& binding) const {
    call(channel_,"pauseSync",{{"project",encode(p)},{"bindingId",QString::fromStdString(binding)}},projectDeadline);
}
SubscriptionStatus WorkstationClient::syncStatus(const WorkspaceRef& p,const std::string& binding) const {
    const auto o=call(channel_,"syncStatus",{{"project",encode(p)},{"bindingId",QString::fromStdString(binding)}},projectDeadline);
    return {o.value("active").toBool(),o.value("phase").toString().toStdString(),
        o.value("lastError").toString().toStdString(),o.value("coveredThrough").toString().toStdString()};
}
}
