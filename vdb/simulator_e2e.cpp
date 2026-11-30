// Cross-process acceptance client for the isolated local VDB simulator.
#include "paleo_data/service.h"
#include "paleo_data/vdb_workstation.h"
#include "simulator_profile.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace paleo::data;
using namespace paleo::data::vdb;
namespace {
constexpr auto resource="90071992547409934";
constexpr auto resultId="sim-result-side-A";
constexpr auto bindingId="sim-side-strata";
constexpr auto wellUwi="SYN-UWI-01";
constexpr auto memberName="SYN-01-SIDE-strata.json";
void require(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
struct Agent {
    WorkstationClient client{"sim-e2e-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString()};
    explicit Agent(const QString& exe){
        require(QFileInfo(exe).baseName()=="paleo_vdb_local_agent","The simulator requires its isolated local agent");
        require(client.startAgent(QFileInfo(exe).absoluteFilePath().toStdString()).processId>0,"Local agent handshake failed");
    }
    ~Agent(){try{client.stopAgent();}catch(const std::exception&){}}
};
AgentConnection connection(){
    return {simulator::settings(),{}};
}
long long wellId(DataService& db){
    std::optional<long long> id;std::string error;
    require(db.findWellByUwi(wellUwi,id,error),error);
    require(id.has_value(),"Confirmed simulator well identity absent");return *id;
}
WorkspaceRef prepare(const WorkstationClient& client,const AgentConnection& c,const QString& root){
    DataService db;std::string error;
    const auto dir=root.toStdString();
    if(QFileInfo::exists(QDir(root).filePath("data.sqlite"))){
        require(db.openProject(dir,error),error);
        require(db.projectName()=="VDB 本地模拟工区","Refusing to modify an unrelated existing project");
    }else require(db.createProject(dir,"VDB 本地模拟工区",error),error);
    WellInfo well;well.wellName="SYN-01";
    long long id=0;require(db.declareIdentifiedWell(well,wellUwi,id,error),error);
    require(db.registerWellbore({{{id,"main"},"MAIN"}, {}, {}},error),error);
    require(db.registerWellbore({{{id,"side-1"},"SIDE-1"}, ExternalWellboreKey{"simulator","sim-project","SYN-01-SIDE"}, {}},error),error);
    db.closeProject();
    const auto p=client.identifyProject(dir);
    const auto probe=client.inspectConnection(c.settings);
    require(probe.helperVerified&&probe.downloadCatalogRead&&probe.uploadCatalogRead,
        "Local simulator connection failed at "+probe.failedStep+" "+probe.reason);
    const auto checkCatalog=[&](bool up){
        auto choices=client.availableDatasets(c.settings,up,up?"":"sim-package-1");
        require(std::any_of(choices.begin(),choices.end(),[](const auto& item){
            return item.typeId=="sim-strata"&&item.typeCode=="VDB_3";
        }),"Simulator registration did not grant strata transfer");
    };
    checkCatalog(false);checkCatalog(true);
    VdbBinding b;b.id=bindingId;b.environment=c.settings.expectedBaseUrl;b.software=c.settings.software;
    b.softwareVersion=c.settings.softwareVersion;b.projectId="sim-project";b.typeId="sim-strata";
    b.registrationReference="Local simulator catalog VDB_3";b.downloadEnabled=b.uploadEnabled=true;
    b.downloadModel.typeCode="VDB_3";b.downloadModel.layout=VdbJsonLayout::RecordArray;
    b.downloadModel.layoutEvidence="Simulator strata fixture JSON record array v1";b.uploadModel=b.downloadModel;
    client.bindProject(p,b);return p;
}
void writeObject(const QString& path,const QJsonObject& object){
    QFile file(path);
    require(file.open(QIODevice::NewOnly|QIODevice::WriteOnly),"Evidence destination must be a new file");
    const auto data=QJsonDocument(object).toJson();
    require(file.write(data)==data.size() && file.flush(),"Cannot save acceptance evidence");
}
QJsonObject mainSnapshot(const WorkspaceRef& project){
    DataService db;std::string error;
    require(db.openProjectReadOnly(project.directory,error),error);
    const auto well=wellId(db);
    std::vector<WellboreObjectRef> tracks;
    require(db.listWellboreObjects({well,"main"},WellboreObjectKind::IntervalTrack,0,8,tracks,error),error);
    if(tracks.empty())return {}; // Earlier acceptance workspaces have no main-bore control.
    require(tracks.size()==1,"Unexpected number of main-bore tracks");
    const auto& track=tracks.front();
    std::vector<IntervalRecord> rows;IntervalTrack info;
    require(db.readIntervalTrackInfo(track.id,info,error) && db.readIntervals(track.id,Missing,Missing,rows,error),error);
    require(rows.size()==1,"Main-bore control interval changed");
    const auto& row=rows.front();
    return {{"wellId",QString::number(well)},{"bore","main"},{"sourceId",QString::number(track.sourceId)},
            {"trackId",QString::number(track.id)},{"intervalId",QString::number(row.id)},
            {"track",QString::fromStdString(info.trackName)},{"name",QString::fromStdString(row.value.intervalName)},
            {"depthType",QString::fromStdString(info.depthInfo.depthType)},{"unit",QString::fromStdString(info.depthInfo.depthUnit)},
            {"top",row.value.topDepth},{"bottom",row.value.bottomDepth}};
}
void seedMain(const WorkspaceRef& project,const QString& evidence){
    DataService db;std::string error;
    require(db.openProject(project.directory,error),error);
    const auto path=QDir(QString::fromStdString(project.directory)).filePath("local-MAIN.json");
    const QByteArray data=R"([{"Well_Name":"SYN-01","Wellbore_Name":"MAIN","Strata_Name":"SYN-A","STRATA_LEVEL":"Group","MD":100.25,"Bottom_MD":108.75,"Longitude":117.0,"Latitude":30.0}])";
    QFile file(path);require(file.open(QIODevice::NewOnly|QIODevice::WriteOnly)&&file.write(data)==data.size()&&file.flush(),"Cannot seed fresh control");
    file.close();
    VdbCodecProfile profile;profile.typeCode="VDB_3";profile.layout=VdbJsonLayout::RecordArray;
    profile.layoutEvidence="Local acceptance control file";
    VdbDecodedFile decoded;
    require(decodeVdbFile(profile,VdbFileFormat::Json,path.toStdString(),decoded,error),error);
    long long source=0;
    const auto digest=QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex().toStdString();
    require(db.importBoundPreparedFile(path.toStdString(),"local:main-control","local-MAIN.json",digest,
            decoded.model,{{wellId(db),"main"}},source,error),error);
    db.closeProject();
    const auto before=mainSnapshot(project);
    require(source>0 && before["sourceId"].toString()==QString::number(source) && before["name"]=="SYN-A"
            && before["top"]==100.25 && before["bottom"]==108.75 && before["depthType"]=="MD" && before["unit"]=="m",
            "Invalid main-bore control before delivery");
    writeObject(evidence,before);
}
void nativeValues(const WorkspaceRef& project,double md,const QJsonObject& mainBefore){
    require(mainSnapshot(project)==mainBefore,"Side-bore publication changed main-bore identity or values");
    DataService db;std::string error;
    require(db.openProjectReadOnly(project.directory,error),error);
    const auto well=wellId(db);
    std::vector<WellboreObjectRef> tracks;
    require(db.listWellboreObjects({well,"side-1"},WellboreObjectKind::IntervalTrack,0,8,tracks,error),error);
    require(tracks.size()==1,"Expected exactly one published side-bore interval track");
    std::vector<IntervalRecord> values;IntervalTrack info;
    require(db.readIntervals(tracks[0].id,Missing,Missing,values,error)&&db.readIntervalTrackInfo(tracks[0].id,info,error),error);
    require(values.size()==1&&values[0].value.intervalName=="SYN-B"&&values[0].value.topDepth==md
        &&values[0].value.bottomDepth==155.0&&info.depthInfo.depthType=="MD"&&info.depthInfo.depthUnit=="m",
        "Reopened native interval differs in identity, values or units");
}
VdbJob job(const WorkstationClient& client,const WorkspaceRef& project,long long id){
    const auto all=client.jobs(project,0,64);
    const auto found=std::find_if(all.begin(),all.end(),[&](const auto& j){return j.id==id;});
    require(found!=all.end(),"Frozen job missing after reopening");return *found;
}
void revisionValue(const WorkstationClient& client,const WorkspaceRef& p,long long revision,double expected){
    const auto records=client.records(p,revision,0,0,2);require(records.size()==1,"Side result row count changed");
    const auto& values=records[0].properties;
    const auto md=std::find_if(values.begin(),values.end(),[](const auto& f){return f.wireCode=="MD";});
    require(md!=values.end()&&std::stod(md->valueJson)==expected,"Revision returned different MD");
}
struct Receipt { long long job=0,a=0,b=0; QJsonObject mainBefore; };
void writeReceipt(const QString& path,const WorkspaceRef& p,const Receipt& r){
    const QJsonObject item{{"storeId",QString::fromStdString(p.storeId)},{"generation",QString::fromStdString(p.generation)},
        {"jobId",QString::number(r.job)},{"revisionA",QString::number(r.a)},{"revisionB",QString::number(r.b)},
        {"sourceResourceId",resource},{"resultId",resultId},{"binding",bindingId},{"MD_A",141.25},{"MD_B",142.75},{"mainBefore",r.mainBefore}};
    writeObject(path,item);
}
Receipt readReceipt(const QString& path,const WorkspaceRef& p){
    QFile f(path);require(f.open(QIODevice::ReadOnly)&&f.size()<65536,"Missing/oversize receipt");
    const auto item=QJsonDocument::fromJson(f.readAll()).object();
    require(item["storeId"].toString().toStdString()==p.storeId&&item["generation"].toString().toStdString()==p.generation
        &&item["resultId"].toString()==resultId,"Receipt belongs to a different model or target");
    Receipt r{item["jobId"].toString().toLongLong(),item["revisionA"].toString().toLongLong(),item["revisionB"].toString().toLongLong(),item["mainBefore"].toObject()};
    require(r.job>0&&r.a>0&&r.b>r.a,"Invalid receipt identifiers");return r;
}
void exercise(const WorkstationClient& client,const WorkspaceRef& p,const AgentConnection& c,const QString& receipt){
    const auto mainBefore=mainSnapshot(p);
    auto incorrect=c.settings;
    const auto reject=[&](const TransportSettings& settings){
        const auto probe=client.inspectConnection(settings);
        require(!probe.helperVerified&&!probe.downloadCatalogRead&&!probe.uploadCatalogRead
            &&probe.failedStep=="configuration","Local agent allowed an out-of-profile connection");
    };
    incorrect.expectedBaseUrl="http://127.0.0.1:9876";reject(incorrect);
    incorrect=c.settings;incorrect.software="petrel";reject(incorrect);
    ReceiveScope scope;scope.bindingId=bindingId;scope.packageId="sim-package-1";scope.bot="wellbore";scope.bos={"SYN-01-SIDE"};scope.pageSize=1;
    bool done=false;
    for(int page=0;page<8&&!done;++page)done=client.discover(p,c,"sim-side-receive",scope);
    require(done,"Discovery did not reach the end of the package");
    DataService db;std::string error;require(db.openProjectReadOnly(p.directory,error),error);
    const WellboreRef bore{wellId(db),"side-1"};db.closeProject();
    long long received=0;QDeadlineTimer deadline(45000);
    while(!deadline.hasExpired()){
        const auto tasks=client.inbox(p,0,8);
        require(tasks.size()==1&&tasks[0].resourceId==resource&&tasks[0].bo=="SYN-01-SIDE","Unexpected scene resource");
        if(tasks[0].stage=="published"){received=tasks[0].revision;break;}
        require(tasks[0].stage!="review"&&tasks[0].stage!="failed","Receive blocked: "+tasks[0].diagnostic);
        try{client.receiveStep(p,c,tasks[0].id,{bore});}
        catch(const TransportError& e){if(std::string(e.what()).find("VdbReceiveRetryDeferred")==std::string::npos)throw;}
        QThread::msleep(250);
    }
    require(received>0,"Timed out waiting for local conversion");nativeValues(p,140.50,mainBefore);
    const auto a=client.editResult(p,received,{{0,0,"MD","141.25"}});nativeValues(p,141.25,mainBefore);
    VdbSendOptions send;send.bindingId=bindingId;send.localResourceId=resultId;send.name="SYN-01 SIDE-1 revision A";
    send.bo="SYN-01-SIDE";send.bot="wellbore";send.crs="EPSG:4326";send.memberNames={memberName};
    const auto frozen=client.confirmResult(p,"confirm-side-A",a.revisionId,send);
    nativeValues(p,141.25,mainBefore);
    const auto b=client.editResult(p,a.revisionId,{{0,0,"MD","142.75"}});
    nativeValues(p,142.75,mainBefore);revisionValue(client,p,a.revisionId,141.25);revisionValue(client,p,b.revisionId,142.75);
    auto current=job(client,p,frozen.id);
    for(int step=0;step<12&&(current.stage==VdbJobStage::Ready||current.stage==VdbJobStage::Uploading);++step){
        try{client.sendStep(p,c,{frozen.id});}
        catch(const TransportError& e){if(std::string(e.what()).find("VdbSubmissionNeedsReconciliation")==std::string::npos)throw;}
        current=job(client,p,frozen.id);
    }
    require(current.stage==VdbJobStage::SubmissionUnknown&&current.revision==a.revisionId,"Lost submission did not enter reconciliation for A");
    writeReceipt(receipt,p,{frozen.id,a.revisionId,b.revisionId,mainBefore});
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        const auto args=app.arguments();
        require(args.size()>=4,"Usage: --prepare|--seed-main|--exercise|--resume|--ack LOCAL_AGENT PROJECT [RECEIPT] [EVIDENCE]");
        const auto mode=args[1];Agent agent(args[2]);const auto c=connection();
        if(mode=="--seed-main"){
            require(args.size()==5 && !QFileInfo::exists(args[3]),"Main-bore control requires a new project");
            seedMain(prepare(agent.client,c,args[3]),args[4]);return 0;
        }
        if(mode=="--prepare"||mode=="--exercise"){
            require(args.size()==(mode=="--prepare"?4:5),"Invalid prepare/exercise arguments");
            const auto p=prepare(agent.client,c,args[3]);
            if(mode=="--exercise")exercise(agent.client,p,c,args[4]);
            return 0;
        }
        require(args.size()==6&&(mode=="--resume"||mode=="--ack")&&!args[5].isEmpty(),"Expected reconciliation or readback evidence");
        const auto p=agent.client.identifyProject(args[3].toStdString());
        const auto r=readReceipt(args[4],p);const auto evidence=args[5].toStdString();
        if(mode=="--resume"){
            require(job(agent.client,p,r.job).stage==VdbJobStage::SubmissionUnknown,"Expected an unreconciled submission");
            agent.client.reconcileSubmission(p,r.job,evidence,"Independent simulator accepted-operation query");
            for(int attempt=0;attempt<16 && job(agent.client,p,r.job).stage==VdbJobStage::WaitingConversion;++attempt){
                agent.client.sendStep(p,c,{r.job});QThread::msleep(100);
            }
            require(job(agent.client,p,r.job).stage==VdbJobStage::Converted,"Conversion not confirmed after reconciliation");
        }else{
            require(job(agent.client,p,r.job).stage==VdbJobStage::Converted,"Readback requires a converted result");
            agent.client.recordReadBack(p,r.job,evidence);
            const auto acknowledged=job(agent.client,p,r.job);
            require(acknowledged.stage==VdbJobStage::ReadBack&&acknowledged.revision==r.a&&acknowledged.evidence==evidence,"Readback evidence not persisted for A");
        }
        nativeValues(p,142.75,r.mainBefore);revisionValue(agent.client,p,r.a,141.25);revisionValue(agent.client,p,r.b,142.75);
        if(mode=="--ack"&&!r.mainBefore.isEmpty())
            writeObject(QFileInfo(args[4]).dir().filePath("main-after.json"),mainSnapshot(p));
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
