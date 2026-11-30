// Native workstation receive, reopen, freeze and reconcile around an independent receiver.
#include "paleo_data/service.h"
#include "paleo_data/vdb_workstation.h"
#include "simulator_profile.h"
#include "../demo/vdb/local_model_catalog.h"
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace paleo::data;
using namespace paleo::data::vdb;
namespace {
void check(bool value,const std::string& message){if(!value)throw std::runtime_error(message);}
template<class Operation>void refused(Operation operation,const std::string& reason){
    try{operation();}
    catch(const TransportError& ex){check(std::string(ex.what()).find(reason)!=std::string::npos,ex.what());return;}
    throw std::runtime_error("Expected refusal: "+reason);
}
void receive(const QString& root,const WorkstationClient& client,const AgentConnection& c,const QString& registration){
    std::string error;
    DataService db;
    if(registration.isEmpty()){
        check(db.createProject(root.toStdString(),"Projected wellhead",error),error);
        check(db.setProjectCrs("EPSG:3857","m",error),error);
    }else check(db.openProject(root.toStdString(),error),error);
    WellInfo well;well.wellName="SYN-01";long long id=0;
    check(db.declareIdentifiedWell(well,"SYN-UWI-01",id,error),error);
    const auto expectedBore=qEnvironmentVariable("PDS_TEST_WELLHEAD_BORE","SIDE-1").toStdString();
    check(db.registerWellbore({{{id,"side-1"},expectedBore},{},{}},error),error);
    db.closeProject();
    const auto p=client.identifyProject(root.toStdString());
    VdbBinding b;b.id="projection";b.environment=c.settings.expectedBaseUrl;
    b.software=c.settings.software;b.softwareVersion=c.settings.softwareVersion;b.projectId="sim-project";
    b.typeId="sim-vdb-1";b.registrationReference="Synthetic wellhead projection profile";b.downloadEnabled=true;b.uploadEnabled=true;
    b.downloadModel.typeCode="VDB_1";b.downloadModel.layout=VdbJsonLayout::RecordArray;
    b.downloadModel.datePattern="yyyy-MM-dd";b.downloadModel.layoutEvidence="Synthetic wellhead record array";
    if(!registration.isEmpty()){
        const auto granted=client.availableDatasets(c.settings,false,"sim-package-1");
        const auto entry=std::find_if(granted.begin(),granted.end(),[](const auto& item){
            return item.typeCode=="VDB_1";
        });
        check(entry!=granted.end(),"Local service did not authorize wellhead downloads");
        const auto model=readLocalVdbModel(registration,b.software,b.softwareVersion,
                                           QString::fromStdString(entry->typeId),QString::fromStdString(entry->typeCode));
        check(model.download && model.upload,"Installed wellhead registration did not allow both directions");
        b.projectId=model.projectId.toStdString();b.typeId=entry->typeId;b.downloadModel=model.profile;
        b.registrationReference=model.reference.toStdString();
    }
    b.uploadModel=b.downloadModel;client.bindProject(p,b);
    const auto choices=client.availableCrs(c.settings,true,1,10,"3857");
    check(choices.size()==1&&!choices.front().wkt.empty(),"§4.19 target WKT missing");
    ReceiveScope scope;scope.bindingId=b.id;scope.packageId="sim-package-1";scope.bot="well";scope.bos={"SYN-01"};
    scope.targetCrs=choices.front().wkt;
    check(client.discover(p,c,"projection-scan",scope),"Incomplete single-resource scene");
    auto other=scope;other.targetCrs.clear();
    refused([&]{client.discover(p,c,"projection-scan",other);},"VdbScanScopeChanged");
    QDeadlineTimer wait(60000);
    while(!wait.hasExpired()){
        const auto tasks=client.inbox(p,0,2);
        check(tasks.size()==1 && tasks.front().resourceId=="90071992547411001","Unexpected scene contents");
        const auto& t=tasks.front();check(t.crs=="EPSG:32650"&&t.targetCrs==scope.targetCrs,"CRS provenance lost");
        if(t.stage=="published")return;
        check(t.stage!="review" && t.stage!="failed",t.diagnostic);
        try{client.receiveStep(p,c,t.id,{{id,"side-1"}});}
        catch(const TransportError& ex){check(std::string(ex.what()).find("VdbReceiveRetryDeferred")!=std::string::npos,ex.what());}
        QThread::msleep(120);
    }
    throw std::runtime_error("Projected receive timed out");
}
void send(const QString& root,const QString& receipt,const WorkstationClient& client,const AgentConnection& c){
    const auto p=client.identifyProject(root.toStdString());const auto task=client.inbox(p,0,2).at(0);
    std::string error;DataService db;check(db.openProject(root.toStdString(),error),error);
    VdbProject project(db);VdbRevision r;check(project.revision(task.revision,r,error),error);
    const auto& m=r.members.at(0);
    check(task.crs=="EPSG:32650" && r.crs==task.targetCrs && !r.crs.empty(),"Incorrect reopened CRS");
    WellInfo head;check(db.readWellInfo(m.owners.at(0).wellId,head,error,false),error);
    WellborePage bores;check(db.listWellbores(m.owners.at(0).wellId,{},10,bores,error),error);
    const auto bore=std::find_if(bores.items.begin(),bores.items.end(),[&](const auto& b){return b.ref.key==m.owners.at(0).key;});
    const auto expectedBore=qEnvironmentVariable("PDS_TEST_WELLHEAD_BORE","SIDE-1");
    check(head.wellName=="SYN-01" && bore!=bores.items.end() && bore->displayName==expectedBore.toStdString(),
          "Reopened well and registered bore do not match the converted identities");
    check(head.headerDetails.has_value(),"Reopened well header missing");const auto& h=*head.headerDetails;
    check(std::abs(h.projectedX-13026054.55664)<.001 && std::abs(h.projectedY-3505435.41751)<.001 &&
        h.declaredCrs=="EPSG:3857" && h.declaredCoordinateUnit=="m","Reopened native wellhead coordinate mismatch");
    VdbResourceInput wrong;wrong.bindingId=r.bindingId;wrong.resourceId="wrong-projection";wrong.resourceName=r.resourceName;
    wrong.bo=r.bo;wrong.bot=r.bot;wrong.verifyConvertedCrs=true;
    // A matching nested geographic authority cannot stand in for the projected root.
    wrong.crs=R"(PROJCS["Synthetic",GEOGCS["Other",AUTHORITY["EPSG","3857"]],AUTHORITY["EPSG","32650"]])";
    wrong.files.push_back({m.member,m.originalFileId,m.logId,QDir(root).filePath(QString::fromStdString(m.storedPath)).toStdString(),m.sha256,m.format,m.owners});
    VdbPublication rejected;
    check(!project.receive(wrong,rejected,error) && error=="VdbConvertedCrsMismatch","Inconsistent returned CRS was accepted: "+error);
    db.closeProject();
    VdbSendOptions options;options.bindingId=r.bindingId;options.bo=r.bo;options.bot=r.bot;
    options.localResourceId="sim-projected-result";options.name="Projected result";options.memberNames={m.member};
    auto incorrect=options;incorrect.crs="EPSG:32650";
    refused([&]{client.confirmResult(p,"bad-relabel",r.revisionId,incorrect);},"VdbOutgoingCrsMismatch");
    const auto frozen=client.confirmResult(p,"freeze-projection",r.revisionId,options);
    check(frozen.target.crs==task.targetCrs,"Frozen result lost actual file CRS");
    QDeadlineTimer wait(60000);
    while(!wait.hasExpired()){
        const auto job=client.jobs(p,0,2).at(0);
        if(job.stage==VdbJobStage::Converted){
            QJsonObject proof{{"sourceCrs",QString::fromStdString(task.crs)},{"conversionWkt",QString::fromStdString(task.targetCrs)},
                {"fileCrs",QString::fromStdString(h.declaredCrs)},{"X",h.projectedX},{"Y",h.projectedY},{"sourceId",m.sourceId},
                {"well",QString::fromStdString(head.wellName)},{"bore",QString::fromStdString(bore->displayName)},
                {"revision",r.revisionId},{"job",job.id},{"sha256",QString::fromStdString(m.sha256)},
                {"resultId",QString::fromStdString(options.localResourceId)},{"logId",QString::fromStdString(job.logId)}};
            QFile file(receipt);check(file.open(QIODevice::NewOnly|QIODevice::WriteOnly),"Cannot create projection receipt");
            const auto encoded=QJsonDocument(proof).toJson();check(file.write(encoded)==encoded.size()&&file.flush(),"Cannot persist projection receipt");return;
        }
        check(job.stage==VdbJobStage::Ready || job.stage==VdbJobStage::Uploading || job.stage==VdbJobStage::WaitingConversion,job.error);
        client.sendStep(p,c,{job.id});QThread::msleep(120);
    }
    throw std::runtime_error("Projected return timed out");
}
}
void verifyExistingProject(const QString& stage,const QString& root,const QString& receipt){
    DataService db;
    std::string error;
    const std::string controlName="客户已有井甲-01",controlUwi="USER-CONTROL-1",projectName="客户资料工区";
    if(stage=="--control-create"){
        check(db.createProject(root.toStdString(),projectName,error),error);
        WellInfo well;well.wellName=controlName;
        long long id=0;check(db.declareIdentifiedWell(well,controlUwi,id,error),error);
        check(db.setProjectCrs("EPSG:3857","m",error),error);
        return;
    }
    check(stage=="--control-before" || stage=="--control-after","Unknown customer verification");
    check(db.openProjectReadOnly(root.toStdString(),error),error);
    check(db.projectName()==projectName,"Project identity changed");
    std::vector<WellSummary> wells;
    std::optional<long long> control;
    check(db.listWells(wells,error) && db.findWellByUwi(controlUwi,control,error),error);
    check(control && std::any_of(wells.begin(),wells.end(),[&](const auto& w){
        return w.id==*control && w.name==controlName;
    }),"Existing well identity or name lost");
    check(wells.size()==(stage=="--control-before"?1U:2U),"Unexpected sample or missing client well");
    const QJsonObject proof{{"project",QString::fromStdString(projectName)},{"well",QString::fromStdString(controlName)},
        {"uwi",QString::fromStdString(controlUwi)},{"wellId",QString::number(*control)},{"numberOfWells",int(wells.size())}};
    QFile out(receipt);check(out.open(QIODevice::NewOnly|QIODevice::WriteOnly),"Cannot create control-well receipt");
    const auto bytes=QJsonDocument(proof).toJson();check(out.write(bytes)==bytes.size()&&out.flush(),"Cannot persist control well");
}
void projectionAcceptance(const QString& stage,const QString& root,const QString& evidence,WorkstationClient& client){
    const AgentConnection c{simulator::settings(),{}};
    if(stage=="--project-receive" || stage=="--project-receive-existing"){
        receive(root,client,c,stage=="--project-receive-existing"?evidence:QString());return;
    }
    if(stage=="--project-send"){send(root,evidence,client,c);return;}
    check(stage=="--project-readback","Unknown projection stage");
    QFile file(evidence);check(file.open(QIODevice::ReadOnly),"Missing independent projection receipt");
    const auto proof=QJsonDocument::fromJson(file.readAll()).object();
    const auto digest=proof["receiverSha256"].toString();check(digest.size()==64,"Receiver hash missing");
    const auto p=client.identifyProject(root.toStdString());const auto id=client.jobs(p,0,2).at(0).id;
    client.recordReadBack(p,id,"Independent receiver verified EPSG:32650 and control point, SHA-256 "+digest.toStdString());
    check(client.jobs(p,0,2).at(0).stage==VdbJobStage::ReadBack,"Receiver verification did not persist");
}
