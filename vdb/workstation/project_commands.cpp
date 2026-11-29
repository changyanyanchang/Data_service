#include "project_codec_p.h"
#include "../transport_p.h"
#include "paleo_data/service.h"
#include <QFileInfo>

namespace paleo::data::vdb::ipc {
using namespace wire;
namespace {
void checked(bool success,const std::string& detail){
    if(!success)throw TransportError(TransportFailure::LocalFile,detail.empty()?"VDB project operation failed":detail);
}
}
WorkspaceRef openWorkspace(DataService& service,const WorkspaceRef& expected,bool readOnly,bool identify){
    const QFileInfo path(q(expected.directory));
    if(!path.isAbsolute() || !path.isDir() || path.canonicalFilePath().isEmpty())
        throw TransportError(TransportFailure::InvalidArgument,"VDB project directory is missing or ambiguous");
    auto directory=utf(path.canonicalFilePath());
    std::string error;
    checked(readOnly?service.openProjectReadOnly(directory,error):service.openProject(directory,error),error);
    ModelChangeHead head;
    checked(service.readModelChangeHead(head,error),error);
    if(!head.available||head.storeId.empty()||head.generation.empty())
        throw TransportError(TransportFailure::Configuration,"VdbWorkspaceIdentityUnavailable");
    if(!identify && (expected.storeId!=head.storeId || expected.generation!=head.generation))
        throw TransportError(TransportFailure::Configuration,"VdbWorkspaceGenerationChanged");
    return {directory,head.storeId,head.generation};
}
QJsonObject projectCommand(const QString& op,const QJsonObject& data,const QString& workerId,const QString& stateFile,const ConnectionFactory& create){
    DataService db;
    if(op=="identifyProject")return encode(openWorkspace(db,{field(data,"directory"),{},{}},true,true));
    const bool read=op=="jobs"||op=="inbox"||op=="revision"||op=="records";
    auto workspace=openWorkspace(db,decodeWorkspace(data.value("project").toObject()),read,false);
    VdbProject project(db);VdbJobs jobs(db);
    std::string error;
    if(op=="revision"){
        VdbRevision revision;checked(project.revision(integer(data.value("id"),"Invalid revision"),revision,error),error);
        QJsonArray members;for(const auto& m:revision.members)members.append(q(m.member));
        return {{"revision",revision.revisionId},{"current",revision.currentRevisionId},{"bindingId",q(revision.bindingId)},
            {"resourceId",q(revision.resourceId)},{"name",q(revision.resourceName)},{"bo",q(revision.bo)},{"bot",q(revision.bot)},
            {"origin",q(revision.origin)},{"members",members}};
    }
    if(op=="records"){
        std::vector<VdbRecord> rows;auto limit=data.value("limit").toInt(-1);
        require(limit>0 && limit<=512,"Invalid record page size");
        checked(project.records(integer(data.value("id"),"Invalid revision"),data.value("member").toInt(-1),
            integer(data.value("first"),"Invalid first record"),limit,rows,error),error);
        QJsonArray items;for(const auto& row:rows){
            QJsonArray props;for(const auto& p:row.properties)
                props.append(QJsonObject{{"row",p.projectRow},{"code",q(p.wireCode)},{"valueJson",q(p.valueJson)}});
            items.append(props);
        }
        return {{"items",items}};
    }
    if(op=="edit"){
        std::vector<VdbFieldEdit> changes;
        for(const auto& value:array(data.value("changes"),"Expected changes")){
            auto c=object(value,"Invalid edit");changes.push_back({c.value("member").toInt(-1),
                integer(c.value("record"),"Invalid record"),field(c,"code"),field(c,"valueJson")});
        }
        VdbPublication result;
        checked(project.edit(integer(data.value("current"),"Invalid revision"),changes,result,error),error);
        return {{"object",result.objectId},{"revision",result.revisionId},{"current",result.currentRevisionId},
            {"duplicate",result.duplicate},{"conflict",result.conflict}};
    }
    if(op=="bindProject"){
        checked(project.bind(decodeBinding(data.value("binding").toObject()),error),error);return {};
    }
    if(op=="jobs"||op=="inbox"){
        auto first=integer(data.value("after"),"Invalid page cursor");
        const int limit=data.value("limit").toInt(-1);
        require(limit>0 && limit<=512,"Invalid task page size");
        QJsonArray items;
        if(op=="jobs"){
            std::vector<VdbJob> out;
            checked(jobs.list(first,limit,out,error),error);for(const auto& job:out)items.append(encode(job));
        }else{
            std::vector<ReceiveTask> out;
            checked(WorkstationSync::listInbox(db,first,limit,out,error),error);for(const auto& item:out)items.append(encode(item));
        }
        return {{"items",items}};
    }
    if(op=="confirmResult"){
        VdbJob job;checked(jobs.confirm(field(data,"commandId"),integer(data.value("revision"),"Invalid revision"),
            decodeTarget(data.value("target").toObject()),job,error),error);
        return encode(job);
    }
    if(op=="reconcile" || op=="readBack" || op=="releaseRestoredUnsubmitted"){
        const auto id=integer(data.value("id"),"Invalid job");const auto evidence=field(data,"evidence");
        if(op=="reconcile")checked(jobs.reconcile(id,field(data,"logId"),evidence,error),error);
        else if(op=="readBack")checked(jobs.readBack(id,evidence,error),error);
        else checked(jobs.releaseRestoredUnsubmitted(id,evidence,error),error);
        VdbJob verified;checked(jobs.get(id,verified,error),error);releaseReviewedFence(stateFile,workspace,verified);return {};
    }
    if(op=="keepLocal"){
        checked(project.keepLocal(integer(data.value("currentRevision"),"Invalid current revision"),
            integer(data.value("incoming"),"Invalid incoming revision"),field(data,"evidence"),error),error);return {};
    }
    if(op=="reviewRestoredBinding"){
        checked(jobs.reviewRestoredBinding(field(data,"bindingId"),field(data,"evidence"),error),error);return {};
    }
    if(op=="adoptIncoming"){
        checked(project.adopt(integer(data.value("currentRevision"),"Invalid current revision"),
            integer(data.value("incoming"),"Invalid incoming revision"),error),error);return {};
    }
    require(op=="discover"||op=="receiveStep"||op=="resumeReceive"||op=="sendStep","Unknown workstation command");
    const auto connection=decodeConnection(data.value("connection").toObject());
    auto owned=create(connection);auto& transport=*owned;
    bool needsSession=true;
    if(op=="receiveStep"){
        const auto id=integer(data.value("id"),"Invalid inbox entry");
        require(id>0,"Invalid inbox entry");
        std::vector<ReceiveTask> page;
        checked(WorkstationSync::listInbox(db,id-1,1,page,error),error);
        if(!page.empty() && page.front().id==id){
            const auto& stage=page.front().stage;
            needsSession=stage=="discovered"||stage=="converting"||stage=="ready";
        }
    }
    if(needsSession)transport.authenticate();
    WorkstationSync sync(db,transport,connection.settings);
    if(op=="discover"){
        bool done=false;
        checked(sync.discover(field(data,"scanId"),decodeScope(data.value("scope").toObject()),done,error),error);
        return {{"finished",done}};
    }
    if(op=="resumeReceive"){
        checked(sync.resumeReceive(integer(data.value("id"),"Invalid inbox entry"),field(data,"diagnostic"),field(data,"evidence"),
            field(data,"logId",false),error),error);return {};
    }
    if(op=="receiveStep"){
        checked(sync.receiveStep(integer(data.value("id"),"Invalid inbox entry"),decodeOwners(data.value("owners").toArray()),error),error);
        return {};
    }
    checked(sync.sendStep(decodeIds(data.value("ids").toArray()),utf(workerId),error),error);return {};
}
}
