#include "project_codec_p.h"
#include "../transport_p.h"
#include <QJsonArray>
#include <limits>

namespace paleo::data::vdb::ipc {
using namespace wire;
namespace {
std::string str(const QJsonObject& o,const char* key){return field(o,key,false);}
std::vector<std::string> textArray(const QJsonValue& v){
    std::vector<std::string> out;
    for(const auto& x:array(v,"Expected an array of strings")){
        check(x.isString(),"Expected a string");out.push_back(utf(x.toString()));
    }
    return out;
}
qint64 nonnegative(const QJsonObject& o,const char* key){return integer(o.value(key),key);}
QJsonObject model(const VdbCodecProfile& p){
    return {{"code",q(p.typeCode)},{"layout",int(p.layout)},{"array",q(p.arrayMember)},{"evidence",q(p.layoutEvidence)},
        {"records",qint64(p.maxRecords)},{"jsonBytes",qint64(p.maxJsonBytes)},{"lasBytes",qint64(p.maxLasBytes)},
        {"required",strings(p.requiredWireCodes)},{"lasWell",q(p.boundLasWellName)},{"datePattern",q(p.datePattern)},
        {"offsetReference",q(p.offsetReference)},{"offsetReferenceEvidence",q(p.offsetReferenceEvidence)}};
}
VdbCodecProfile readModel(const QJsonObject& o){
    VdbCodecProfile p;
    p.typeCode=str(o,"code");const auto layout=nonnegative(o,"layout");
    require(layout<=int(VdbJsonLayout::NamedRecordArray),"Invalid JSON layout");
    p.layout=VdbJsonLayout(layout);p.arrayMember=str(o,"array");p.layoutEvidence=str(o,"evidence");
    p.maxRecords=size_t(nonnegative(o,"records"));p.maxJsonBytes=nonnegative(o,"jsonBytes");
    p.maxLasBytes=nonnegative(o,"lasBytes");p.requiredWireCodes=textArray(o.value("required"));
    p.boundLasWellName=str(o,"lasWell");p.datePattern=str(o,"datePattern");
    if(o.contains("offsetReference"))p.offsetReference=str(o,"offsetReference");
    if(o.contains("offsetReferenceEvidence"))p.offsetReferenceEvidence=str(o,"offsetReferenceEvidence");
    return p;
}
}
QJsonObject encode(const WorkspaceRef& w){return {{"directory",q(w.directory)},{"storeId",q(w.storeId)},{"generation",q(w.generation)}};}
WorkspaceRef decodeWorkspace(const QJsonObject& o){return {field(o,"directory"),field(o,"storeId"),field(o,"generation")};}
QJsonObject encode(const AgentConnection& c){
    QJsonObject o{{"settings",encodeSettings(c.settings)}};
    if(c.multipart)o.insert("multipart",QJsonObject{{"reference",q(c.multipart->contractReference)},
        {"firstByte",qint64(c.multipart->firstMultipartByte)},{"quote",c.multipart->quoteSizesInInitJson}});
    return o;
}
AgentConnection decodeConnection(const QJsonObject& o){
    AgentConnection c;c.settings=decodeSettings(object(o.value("settings"),"Missing connection settings"));
    if(o.contains("multipart")){
        auto p=object(o.value("multipart"),"Invalid multipart settings");
        c.multipart=MultipartProfile{field(p,"reference"),nonnegative(p,"firstByte"),p.value("quote").toBool()};
    }
    return c;
}
QJsonObject encode(const VdbBinding& b){
    return {{"id",q(b.id)},{"environment",q(b.environment)},{"software",q(b.software)},{"version",q(b.softwareVersion)},
        {"projectId",q(b.projectId)},{"workArea",q(b.workArea)},{"typeId",q(b.typeId)},
        {"reference",q(b.registrationReference)},{"manifest",q(b.memberManifestReference)},
        {"downloadModel",model(b.downloadModel)},{"uploadModel",model(b.uploadModel)},
        {"download",b.downloadEnabled},{"upload",b.uploadEnabled}};
}
VdbBinding decodeBinding(const QJsonObject& o){
    VdbBinding b;b.id=field(o,"id");b.environment=field(o,"environment");b.software=field(o,"software");
    b.softwareVersion=field(o,"version");b.projectId=str(o,"projectId");b.workArea=str(o,"workArea");
    b.typeId=field(o,"typeId");b.registrationReference=field(o,"reference");b.memberManifestReference=str(o,"manifest");
    b.downloadModel=readModel(o.value("downloadModel").toObject());b.uploadModel=readModel(o.value("uploadModel").toObject());
    b.downloadEnabled=o.value("download").toBool();b.uploadEnabled=o.value("upload").toBool();return b;
}
QJsonArray encodeOwners(const std::vector<WellboreRef>& owners){
    QJsonArray a;for(const auto& owner:owners)a.append(QJsonObject{{"wellId",owner.wellId},{"key",q(owner.key)}});return a;
}
std::vector<WellboreRef> decodeOwners(const QJsonArray& array){
    std::vector<WellboreRef> owners;
    for(const auto& value:array){
        const auto o=object(value,"Invalid owner");
        owners.push_back({nonnegative(o,"wellId"),field(o,"key")});
    }
    return owners;
}
QJsonObject encode(const ReceiveScope& s){
    return {{"bindingId",q(s.bindingId)},{"packageId",q(s.packageId)},{"bot",q(s.bot)},{"start",q(s.startTime)},
        {"end",q(s.endTime)},{"bos",strings(s.bos)},{"size",s.pageSize},{"targetCrs",q(s.targetCrs)}};
}
ReceiveScope decodeScope(const QJsonObject& o){
    ReceiveScope s;s.bindingId=field(o,"bindingId");s.bot=field(o,"bot");s.packageId=str(o,"packageId");
    s.startTime=str(o,"start");s.endTime=str(o,"end");s.bos=textArray(o.value("bos"));s.pageSize=o.value("size").toInt(0);
    s.targetCrs=str(o,"targetCrs");return s;
}
QJsonObject encode(const ReceiveTask& t){
    return {{"id",t.id},{"revision",t.revision},{"bindingId",q(t.bindingId)},{"resourceId",q(t.resourceId)},
        {"resourceName",q(t.resourceName)},{"typeId",q(t.typeId)},{"bo",q(t.bo)},{"bot",q(t.bot)},{"crs",q(t.crs)},
        {"format",q(t.format)},{"packageId",q(t.packageId)},{"logId",q(t.logId)},{"fileId",q(t.fileId)},
        {"stage",q(t.stage)},{"diagnostic",q(t.diagnostic)},{"storedPath",q(t.storedPath)},{"sha256",q(t.sha256)},{"targetCrs",q(t.targetCrs)}};
}
ReceiveTask decodeTask(const QJsonObject& o){
    ReceiveTask t;t.id=nonnegative(o,"id");t.revision=nonnegative(o,"revision");t.bindingId=field(o,"bindingId");
    t.resourceId=field(o,"resourceId");t.resourceName=str(o,"resourceName");t.typeId=field(o,"typeId");
    t.bo=str(o,"bo");t.bot=str(o,"bot");t.crs=str(o,"crs");t.format=str(o,"format");t.packageId=str(o,"packageId");
    t.logId=str(o,"logId");t.fileId=str(o,"fileId");t.stage=field(o,"stage");t.diagnostic=str(o,"diagnostic");
    t.storedPath=str(o,"storedPath");t.sha256=str(o,"sha256");t.targetCrs=str(o,"targetCrs");return t;
}
QJsonObject encode(const VdbSendOptions& t){
    QJsonArray meta;for(const auto& m:t.metadata)
        meta.append(QJsonObject{{"code",q(m.code)},{"name",q(m.name)},{"type",q(m.type)},{"valueJson",q(m.valueJson)},{"required",m.required}});
    return {{"bindingId",q(t.bindingId)},{"resourceId",q(t.localResourceId)},{"name",q(t.name)},{"bo",q(t.bo)},
        {"bot",q(t.bot)},{"crs",q(t.crs)},{"relatedSoftwareId",q(t.relatedSoftwareId)},
        {"receivers",strings(t.receivers)},{"metadata",meta},{"memberNames",strings(t.memberNames)}};
}
VdbSendOptions decodeTarget(const QJsonObject& o){
    VdbSendOptions t;t.bindingId=field(o,"bindingId");t.localResourceId=field(o,"resourceId");t.name=field(o,"name");
    t.bo=field(o,"bo");t.bot=field(o,"bot");t.crs=str(o,"crs");t.relatedSoftwareId=str(o,"relatedSoftwareId");
    t.receivers=textArray(o.value("receivers"));
    if(o.contains("memberNames"))t.memberNames=textArray(o.value("memberNames"));
    for(const auto& value:array(o.value("metadata"),"Invalid metadata")){
        const auto m=object(value,"Invalid metadata item");
        t.metadata.push_back({field(m,"code"),str(m,"name"),str(m,"type"),field(m,"valueJson"),m.value("required").toBool()});
    }
    return t;
}
QJsonObject encode(const VdbJob& j){
    QJsonArray files;
    for(const auto& f:j.files)files.append(QJsonObject{{"name",q(f.name)},{"digest",q(f.sha256)},
        {"path",q(f.storedPath)},{"fileId",q(f.fileId)},{"bytes",f.bytes}});
    return {{"id",j.id},{"revision",j.revision},{"generation",j.generation},{"commandId",q(j.commandId)},
        {"owner",q(j.owner)},{"logId",q(j.logId)},{"evidence",q(j.evidence)},{"error",q(j.error)},
        {"stage",int(j.stage)},{"target",encode(j.target)},{"files",files}};
}
VdbJob decodeJob(const QJsonObject& o){
    VdbJob j;j.id=nonnegative(o,"id");j.revision=nonnegative(o,"revision");j.generation=nonnegative(o,"generation");
    j.commandId=str(o,"commandId");j.owner=str(o,"owner");j.logId=str(o,"logId");j.evidence=str(o,"evidence");
    j.error=str(o,"error");const auto stage=nonnegative(o,"stage");
    check(stage<=int(VdbJobStage::Failed),"Unknown job stage");j.stage=VdbJobStage(stage);
    j.target=decodeTarget(object(o.value("target"),"Invalid recipient"));
    for(const auto& value:array(o.value("files"),"Invalid frozen files")){
        const auto f=object(value,"Invalid frozen file");
        j.files.push_back({str(f,"name"),str(f,"digest"),str(f,"path"),str(f,"fileId"),nonnegative(f,"bytes")});
    }
    return j;
}
QJsonObject encode(const Subscription& subscription){
    QJsonArray rules;for(const auto& rule:subscription.confirmedOwners)
        rules.append(QJsonObject{{"bo",q(rule.bo)},{"bot",q(rule.bot)},{"owners",encodeOwners(rule.owners)}});
    return {{"project",encode(subscription.project)},{"connection",encode(subscription.connection)},{"scope",encode(subscription.scope)},
        {"owners",rules},{"timeZone",q(subscription.timeZoneId)},{"interval",subscription.intervalSeconds},{"overlap",subscription.overlapSeconds},
        {"receiving",subscription.receiveEnabled},{"sending",subscription.sendEnabled}};
}
Subscription decodeSubscription(const QJsonObject& o){
    Subscription s;s.project=decodeWorkspace(o.value("project").toObject());s.connection=decodeConnection(o.value("connection").toObject());
    s.scope=decodeScope(o.value("scope").toObject());s.timeZoneId=str(o,"timeZone");
    s.intervalSeconds=o.value("interval").toInt(-1);s.overlapSeconds=o.value("overlap").toInt(-1);
    s.receiveEnabled=o.value("receiving").toBool();s.sendEnabled=o.value("sending").toBool();
    for(const auto& value:array(o.value("owners"),"Invalid owner rules")){
        auto rule=object(value,"Invalid owner rule");
        s.confirmedOwners.push_back({field(rule,"bo"),field(rule,"bot"),decodeOwners(array(rule.value("owners"),"Missing parsed owners"))});
    }
    return s;
}
QJsonArray encodeIds(const std::vector<long long>& ids){QJsonArray a;for(auto id:ids)a.append(id);return a;}
std::vector<long long> decodeIds(const QJsonArray& a){
    std::vector<long long> ids;for(const auto& v:a)ids.push_back(integer(v,"Invalid ID"));return ids;
}
} // namespace paleo::data::vdb::ipc
