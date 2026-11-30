// Test-only operator exercising each registered group through the local agent.
#include "group_native_checks.h"
#include "paleo_data/vdb_workstation.h"
#include "simulator_profile.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <QUuid>
#include <iostream>
#include <map>
#include <set>

using namespace paleo::data;
using namespace paleo::data::vdb;
using group_checks::check;
using group_checks::str;
namespace {
QJsonObject read(const QString& path){
    QFile f(path);check(f.open(QIODevice::ReadOnly)&&f.size()<8*1024*1024,"Cannot read acceptance input");
    const auto doc=QJsonDocument::fromJson(f.readAll());check(doc.isObject(),"Invalid acceptance JSON");return doc.object();
}
void write(const QString& path,const QJsonObject& report){
    QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::NewOnly),"A new receipt path is required");
    const auto data=QJsonDocument(report).toJson();check(f.write(data)==data.size()&&f.flush(),"Could not save receipt");
}
struct Session{
    WorkstationClient client{"sim-groups-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString()};
    explicit Session(const QString& path){
        check(QFileInfo(path).baseName()=="paleo_vdb_local_agent","Expected the controlled local agent");
        client.startAgent(QFileInfo(path).absoluteFilePath().toStdString());
    }
    ~Session(){try{client.stopAgent();}catch(const std::exception&){}}
};
struct Case{
    QJsonObject seed;
    VdbBinding binding;
    std::vector<WellboreRef> owners;
    long long task=0,revision=0,job=0;
    QJsonObject report;
};
template<class Action> void refused(Action action,const std::string& reason){
    try{action();}catch(const TransportError& ex){check(std::string(ex.what()).find(reason)!=std::string::npos,ex.what());return;}
    throw std::runtime_error("Agent accepted disallowed operation: "+reason);
}
VdbBinding binding(const AgentConnection& connection,const QJsonObject& seed,const std::string& project){
    VdbBinding b;b.id="binding-"+str(seed,"typeCode");b.environment=connection.settings.expectedBaseUrl;
    b.software=connection.settings.software;b.softwareVersion=connection.settings.softwareVersion;b.projectId=project;
    b.registrationReference="locally authorized simulator registration v2";b.typeId=str(seed,"typeId");
    b.downloadModel.typeCode=str(seed,"typeCode");b.downloadEnabled=true;b.uploadEnabled=seed["upload"].toBool();
    if(str(seed,"format")=="json"){
        b.downloadModel.layout=VdbJsonLayout::RecordArray;
        b.downloadModel.layoutEvidence="simulator fixture v2 registration of JSON record arrays";
        b.downloadModel.datePattern="yyyy-MM-dd";
        b.downloadModel.offsetReference=str(seed,"offsetReference");
        b.downloadModel.offsetReferenceEvidence=str(seed,"offsetReferenceEvidence");
    }
    b.uploadModel=b.downloadModel;return b;
}
std::vector<WellboreRef> approvedOwners(long long well,const QJsonObject& seed){
    // This local operator declares LAS for MAIN (ft), and the synthetic metric
    // well datasets for SIDE-1, including files whose standard omits a bore label.
    if(str(seed,"bot")=="survey")return {};
    if(str(seed,"typeCode")=="VDB_5")return {{well,"main"}};
    for(const auto row:seed["rows"].toArray()){
        const auto r=row.toObject();
        check(str(r,"Well_Name")=="SYN-01","Unconfirmed well identity in simulator");
        check(!r.contains("Wellbore_Name")||str(r,"Wellbore_Name")=="SIDE-1","Unconfirmed bore in simulator");
    }
    return {{well,"side-1"}};
}
bool hasRegistration(const std::vector<DatasetChoice>& choices,const VdbBinding& b){
    return std::any_of(choices.begin(),choices.end(),[&](const auto& d){return d.typeId==b.typeId&&d.typeCode==b.downloadModel.typeCode;});
}
WorkspaceRef init(const WorkstationClient& client,const QString& path,const QJsonObject& manifest,long long& wellId){
    check(!QFileInfo::exists(QDir(path).filePath("data.sqlite")),"Expected new acceptance workspace");
    DataService db;std::string err;
    check(db.createProject(path.toStdString(),"VDB dataset acceptance",err),err);
    // The synthetic study area has an explicitly surveyed horizontal CRS.
    // Individual source depth axes and geographic coordinates retain their own units.
    check(db.setProjectCrs(str(manifest,"workspaceCrs"),str(manifest,"workspaceCoordinateUnit"),err),err);
    WellInfo well;well.wellName="SYN-01";check(db.declareIdentifiedWell(well,"SYN-UWI-01",wellId,err),err);
    check(db.registerWellbore({{{wellId,"main"},"MAIN"},{},{}},err),err);
    check(db.registerWellbore({{{wellId,"side-1"},"SIDE-1"},ExternalWellboreKey{"simulator","sim-project","SYN-01-SIDE"},{}},err),err);
    db.closeProject();return client.identifyProject(path.toStdString());
}
QJsonArray checkUnregistered(const WorkstationClient& client,const WorkspaceRef& p,const VdbBinding& example){
    QJsonArray result;
    for(const auto& d:vdbDatasets()){
        if(vdbDatasetDirection(d,VdbDirection::Download).status==VdbMappingStatus::ModelDefined)continue;
        auto forbidden=example;forbidden.id="forbidden-"+std::string(d.key);forbidden.typeId="sim-unregistered";
        forbidden.downloadModel.typeCode=std::string(d.typeCode);forbidden.uploadModel=forbidden.downloadModel;
        for(bool upload:{false,true}){
            forbidden.uploadEnabled=upload;forbidden.downloadEnabled=!upload;
            refused([&]{client.bindProject(p,forbidden);},"VdbBindingInvalid");
        }
        const char* reason=d.key=="exchangeMetadata"?"resource metadata":d.typeCode.empty()?"missing independent dataset code":"unconfirmed transfer format";
        result.append(QJsonObject{{"key",QString::fromStdString(std::string(d.key))},{"typeCode",QString::fromStdString(std::string(d.typeCode))},
            {"reason",reason},{"registrationBlocked",true}});
    }
    check(result.size()==4,"Unexpected number of unregistered groups");return result;
}
void receiveAll(const WorkstationClient& client,const WorkspaceRef& p,const AgentConnection& c,
                const std::string& package,std::vector<Case>& cases){
    for(auto& item:cases){
        client.bindProject(p,item.binding);ReceiveScope scope;scope.bindingId=item.binding.id;scope.packageId=package;
        scope.bot=str(item.seed,"bot");scope.bos={str(item.seed,"bo")};
        check(client.discover(p,c,"scan-"+item.binding.id,scope),"Incomplete discovery: "+item.binding.id);
    }
    QDeadlineTimer timeout(180000);
    while(!timeout.hasExpired()){
        const auto tasks=client.inbox(p,0,128);check(tasks.size()==cases.size(),"Unexpected incoming resource count");
        size_t finished=0;
        for(auto& item:cases){
            auto match=std::find_if(tasks.begin(),tasks.end(),[&](const auto& t){return t.resourceId==str(item.seed,"resourceId")&&t.bindingId==item.binding.id;});
            check(match!=tasks.end(),"Missing scene source: "+item.binding.id);item.task=match->id;
            if(match->stage=="published"){item.revision=match->revision;++finished;continue;}
            check(match->stage!="review"&&match->stage!="failed","Receive "+item.binding.id+" "+match->diagnostic);
            try{client.receiveStep(p,c,item.task,item.owners);}
            catch(const TransportError& err){if(std::string(err.what()).find("VdbReceiveRetryDeferred")==std::string::npos)
                    throw std::runtime_error("Receive "+item.binding.id+": "+err.what());}
        }
        if(finished==cases.size())return;
        QThread::msleep(150);
    }
    throw std::runtime_error("Group receipt deadline exceeded");
}
void verifyReopened(DataService& db,const WorkstationClient& client,const WorkspaceRef& p,Case& item){
    std::string err;VdbRevision v;check(VdbProject(db).revision(item.revision,v,err),err);
    check(v.members.size()==1 && v.revisionId==v.currentRevisionId && v.resourceId==str(item.seed,"resourceId")
        &&v.bo==str(item.seed,"bo")&&v.bot==str(item.seed,"bot")&&v.bindingId==item.binding.id,"Reopened resource identity mismatch");
    const auto& m=v.members.front();
    check(m.sha256==str(item.seed,"sha256")&&m.member==str(item.seed,"fileName")&&!m.originalFileId.empty()&&!m.logId.empty(),"Reopened original file receipt mismatch");
    const auto rows=item.seed["rows"].toArray();
    check(m.recordCount==rows.size(),"Structured record count mismatch");
    std::vector<VdbRecord> records;
    if(!rows.isEmpty()){
        records=client.records(p,v.revisionId,0,0,512);check(records.size()==size_t(rows.size()),"Structured records truncated");
        for(size_t i=0;i<records.size();++i){
            QJsonObject actual;
            for(const auto& prop:records[i].properties){
                const auto key=QString::fromStdString(prop.wireCode);check(!actual.contains(key),"Duplicate wire key");
                actual.insert(key,group_checks::token(prop.valueJson));
            }
            check(actual==rows[int(i)].toObject(),"Reopened structured record differs from original");
        }
    }
    const auto native=group_checks::verify(db,item.seed,m,item.owners,records);
    item.report={{"typeCode",item.seed["typeCode"]},{"resourceId",item.seed["resourceId"]},{"revision",QString::number(item.revision)},
        {"sourceId",QString::number(m.sourceId)},{"fileId",QString::fromStdString(m.originalFileId)},{"logId",QString::fromStdString(m.logId)},
        {"sha256",QString::fromStdString(m.sha256)},{"bytes",m.bytes},{"recordCount",m.recordCount},{"reopened",true},{"frozen",false},{"nativeProof",native}};
}
void freeze(const WorkstationClient& client,const WorkspaceRef& p,Case& item){
    VdbSendOptions send;send.bindingId=item.binding.id;send.bo=str(item.seed,"bo");send.bot=str(item.seed,"bot");send.crs=str(item.seed,"crs");
    send.localResourceId="result-"+str(item.seed,"typeCode");send.name="Verified "+send.localResourceId;
    send.memberNames={str(item.seed,"fileName")};send.relatedSoftwareId="sim-receiver";send.receivers={"sim-reader"};
    const auto confirm=[&]{return client.confirmResult(p,"freeze-"+send.localResourceId,item.revision,send);};
    if(!item.binding.uploadEnabled){
        refused(confirm,"VdbUploadDirectionDisabled");item.report["stage"]="upload-blocked";return;
    }
    const auto job=confirm();check(job.revision==item.revision && job.files.size()==1&&job.files[0].name==send.memberNames[0],"Frozen wrong revision/file");
    if(str(item.seed,"format")!="json")check(job.files[0].sha256==str(item.seed,"sha256"),"Frozen original binary mismatch");
    item.job=job.id;item.report["jobId"]=QString::number(job.id);item.report["resultId"]=QString::fromStdString(send.localResourceId);
    item.report["frozen"]=true;item.report["frozenSha256"]=QString::fromStdString(job.files[0].sha256);
}
void sendAll(const WorkstationClient& client,const WorkspaceRef& p,const AgentConnection& c,std::vector<Case>& cases){
    QDeadlineTimer timeout(180000);
    while(!timeout.hasExpired()){
        const auto jobs=client.jobs(p,0,128);size_t finished=0;
        for(auto& item:cases){
            if(!item.job){++finished;continue;}
            const auto job=std::find_if(jobs.begin(),jobs.end(),[&](const auto& j){return j.id==item.job;});
            check(job!=jobs.end(),"Missing frozen job");
            if(job->stage==VdbJobStage::Converted){
                check(job->revision==item.revision && !job->logId.empty() && !job->files.at(0).fileId.empty(),"Unassociated conversion");
                item.report["stage"]="converted";item.report["resultFileId"]=QString::fromStdString(job->files[0].fileId);
                item.report["conversionLogId"]=QString::fromStdString(job->logId);++finished;continue;
            }
            check(job->stage==VdbJobStage::Ready||job->stage==VdbJobStage::Uploading||job->stage==VdbJobStage::WaitingConversion,
                "Unexpected outgoing state for "+item.binding.id+" "+job->error);
            try{client.sendStep(p,c,{item.job});}catch(const std::exception& ex){throw std::runtime_error("Send "+item.binding.id+": "+ex.what());}
        }
        if(finished==cases.size())return;
        QThread::msleep(100);
    }
    throw std::runtime_error("Conversion deadline exceeded");
}
void checkLocalOnly(const WorkspaceRef& p,long long well,const std::vector<Case>& cases,QJsonArray& blocked,
                    const QJsonObject& localFields){
    const auto facies=std::find_if(cases.begin(),cases.end(),[](const auto& v){return str(v.seed,"typeCode")=="VDB_17";});
    check(facies!=cases.end(),"No persisted local interpretation input");
    const auto layer=facies->seed["rows"].toArray()[0].toObject();
    const auto evidencePath=QDir(QString::fromStdString(p.directory)).filePath("local-facies-evidence.json");
    const auto category=localFields.value("170").toString("测井相");
    const auto code=localFields.value("171").toString("LOCAL-01");
    const auto description=localFields.value("172").toString("synthetic test observation");
    const auto logTag=localFields.value("173").toString("SYN-GR");
    write(evidencePath,{{"type",category},{"sourceSha",facies->seed["sha256"]},
        {"code",code},{"interval",layer},{"logTag",logTag},{"description",description}});
    QFile bytes(evidencePath);check(bytes.open(QIODevice::ReadOnly),"Could not open local source");
    const auto digest=QCryptographicHash::hash(bytes.readAll(),QCryptographicHash::Sha256).toHex().toStdString();bytes.close();
    DataService db;std::string err;check(db.openProject(p.directory,err),err);
    WellInfo head;check(db.readWellInfo(well,head,err,false),err);check(head.headerDetails.has_value(),"No existing well header");
    head.headerDetails->plannedVerticalDepth=657.25;head.headerDetails->plannedVerticalDepthUnit="m";
    check(db.saveWellInfo(well,head,err),err);
    ParsedFile parsed;parsed.status="parsed";parsed.kind="local-interpretation";auto& dataset=parsed.wells.emplace_back();
    dataset.wellInfo.wellName="SYN-01";dataset.wellbore.wellboreName="SIDE-1";
    auto& ev=dataset.wellbore.faciesEvidence.emplace_back();ev.topMeasuredDepth=layer["Top_MD"].toDouble();
    ev.bottomMeasuredDepth=layer["Bottom_MD"].toDouble();ev.evidenceType=category.toStdString();ev.evidenceCode=code.toStdString();
    ev.evidenceDescription=description.toStdString();ev.logFaciesTag=logTag.toStdString();ev.inputSha256={str(facies->seed,"sha256")};
    long long source=0;const WellboreRef owner{well,"side-1"};
    check(db.importBoundPreparedFile(evidencePath.toStdString(),"local:facies-evidence","local-facies-evidence.json",digest,parsed,{owner},source,err),err);
    const auto imagePath=QDir(QString::fromStdString(p.directory)).filePath("local-synthetic-facies.ppm");QFile file(imagePath);
    const QByteArray image="P3\n2 1\n255\n12 85 105  208 140 82\n";
    check(file.open(QIODevice::WriteOnly|QIODevice::NewOnly)&&file.write(image)==image.size(),"Failed to create local map specimen");file.close();
    GeologicalMap map;map.mapName="Synthetic local facies map";map.mapType="sedimentary facies";map.areaName="SYN-3D";
    map.stratigraphicNames={"SYN-B"};map.imagePath=map.sourceFile="local-synthetic-facies.ppm";map.georeferenceStatus=-1;
    long long mapId=0;check(db.saveMap(mapId,map,err),err);
    db.closeProject();check(db.openProjectReadOnly(p.directory,err),err);
    check(db.readWellInfo(well,head,err,false)&&head.headerDetails&&head.headerDetails->plannedVerticalDepth==657.25&&head.headerDetails->plannedVerticalDepthUnit=="m","Local planned vertical depth lost");
    FaciesEvidence saved;check(db.readFaciesEvidence(group_checks::ownedObject(db,owner,source,WellboreObjectKind::WellObject),saved,err),err);
    check(saved.evidenceCode==ev.evidenceCode&&saved.topMeasuredDepth==ev.topMeasuredDepth&&saved.bottomMeasuredDepth==ev.bottomMeasuredDepth
        &&saved.inputSha256==ev.inputSha256 && saved.logFaciesTag==ev.logFaciesTag
        &&saved.evidenceType==ev.evidenceType && saved.evidenceDescription==ev.evidenceDescription,"Local evidence changed");
    GeologicalMap savedMap;check(db.readMap(mapId,savedMap,err)&&savedMap.mapName==map.mapName&&savedMap.stratigraphicNames==map.stratigraphicNames
        &&savedMap.sourceFile==map.sourceFile&&savedMap.georeferenceStatus==-1,"Local map changed");
    for(int i=0;i<blocked.size();++i){
        auto row=blocked[i].toObject();const auto key=str(row,"key");QJsonObject proof;
        if(key=="drillingBasics")proof={{"plannedTvd",head.headerDetails->plannedVerticalDepth},{"unit","m"}};
        else if(key=="faciesEvidence")proof={{"code",QString::fromStdString(saved.evidenceCode)},{"sourceSha256",facies->seed["sha256"]},{"bore","side-1"},{"top",saved.topMeasuredDepth},{"bottom",saved.bottomMeasuredDepth},
            {"type",QString::fromStdString(saved.evidenceType)},{"description",QString::fromStdString(saved.evidenceDescription)},{"logTag",QString::fromStdString(saved.logFaciesTag)}};
        else if(key=="sedimentaryFacies")proof={{"mapId",QString::number(mapId)},{"name",QString::fromStdString(savedMap.mapName)},{"source",QString::fromStdString(savedMap.sourceFile)},{"georeferenceStatus",savedMap.georeferenceStatus}};
        else if(key=="exchangeMetadata")proof={{"resourceId",facies->report["resourceId"]},{"fileId",facies->report["fileId"]},{"logId",facies->report["logId"]},{"revision",facies->report["revision"]}};
        check(!proof.isEmpty(),"Unknown local-only group");row["localProof"]=proof;blocked[i]=row;
    }
}
QJsonObject reopenLocalFieldSamples(const WorkspaceRef& project,const QString& manifestPath,const QJsonObject& expected){
    // Older bundled simulators have no workstation-only field specimen.
    if(expected.isEmpty())return {};
    const auto root=QDir(QString::fromStdString(project.directory));
    const auto fixtureDir=QDir(QFileInfo(manifestPath).dir().filePath("local-inputs"));
    const QString relative="sources/local-attachment-fields";
    check(root.mkpath(relative),"Cannot create local source directory");
    const auto files=expected["166"].toObject();check(files.size()==2,"Map input must include image and registration");
    for(auto it=files.begin();it!=files.end();++it){
        check(QFileInfo(it.key()).fileName()==it.key() && !it.key().contains(':'),"Invalid local input filename");
        check(QFile::copy(fixtureDir.filePath(it.key()),root.filePath(relative+"/"+it.key())),"Cannot retain map member");
    }
    const auto name=relative+"/local-field-samples.json";
    const auto supplied=fixtureDir.filePath("local-field-samples.json");
    check(QFile::copy(supplied,root.filePath(name)),"Cannot retain local field specimen");
    QFile file(root.filePath(name));check(file.open(QIODevice::ReadOnly),"Cannot read local specimen");
    const auto bytes=file.readAll();file.close();
    check(QJsonDocument::fromJson(bytes).object()==expected,"Input fields differ from their manifest");
    const auto hash=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString();
    DataService db;std::string error;check(db.openProject(project.directory,error),error);
    ParsedFile input;input.kind="local-vdb-project-fields";input.status="registered";input.documentText=bytes.toStdString();
    long long id=0;
    check(db.importPreparedFile(root.filePath(name).toStdString(),supplied.toStdString(),name.toStdString(),
                                hash,input,id,error),error);
    db.closeProject();check(db.openProjectReadOnly(project.directory,error),error);
    std::string document;check(db.verifySource(id,error) && db.readDocument(id,document,error),error);
    const auto reopened=QJsonDocument::fromJson(QByteArray::fromStdString(document)).object();
    check(reopened==expected,"A local value or its data type changed on reopening");
    const auto attachments=reopened["166"].toObject();
    for(auto it=attachments.begin();it!=attachments.end();++it){
        QFile member(root.filePath(relative+"/"+it.key()));check(member.open(QIODevice::ReadOnly),"Reopened map member missing");
        check(QCryptographicHash::hash(member.readAll(),QCryptographicHash::Sha256).toHex()==it.value().toString().toLatin1(),
              "Reopened map or registration bytes differ");
    }
    return {{"sourceId",QString::number(id)},{"sha256",QString::fromStdString(hash)},{"values",reopened}};
}
QJsonObject checkReferenceQueries(WorkstationClient& client,const TransportSettings& settings,const std::string& projectId){
    const auto user=client.localUser(settings);
    check(!user.loginName.empty() && user.software==settings.software && user.softwareVersion==settings.softwareVersion,
          "Local user is outside the registered software session");
    const auto projects=client.availableProjects(settings,1,10,"",user.loginName);
    check(projects.total==1 && projects.records.at(0).id==projectId,"Signed-in workstation user cannot see its project");
    const auto areas=client.availableWorkAreas(settings,1,10,"work");
    check(areas.total==1 && areas.records.at(0).code=="SYN-AREA","Missing registered work area");
    const auto objects=client.availableObjects(settings,"wellbore",1,5,projectId,"SIDE");
    check(objects.total==2 && objects.records.size()==2,"Missing project-specific bore candidates");
    const auto unassigned=client.availableObjects(settings,"wellbore",1,5,"unassigned-fixture-project","SIDE");
    check(unassigned.total==0 && unassigned.records.empty(),"Object lookup ignored project scope");
    const auto crs=client.availableCrs(settings,true,1,10,"4326");
    check(crs.size()==1 && crs.front().code=="4326" && crs.front().wkt.starts_with("GEOGCS["),
          "CRS search did not return its WKT");
    return {{"software",QString::fromStdString(user.software)},{"loginName",QString::fromStdString(user.loginName)},
            {"projectId",QString::fromStdString(projects.records.front().id)},{"areaCode",QString::fromStdString(areas.records.front().code)},
            {"filteredObjectCount",objects.total},{"outsideProjectCount",unassigned.total},{"crsCode",QString::fromStdString(crs.front().code)}};
}
void exercise(const QStringList& args){
    const auto manifest=read(args[4]);const auto package=str(manifest,"packageId");
    const auto all=manifest["groups"].toArray();check(all.size()==21&&!package.empty(),"Invalid local registration manifest");
    AgentConnection c{simulator::settings(),{}};long long well=0;WorkspaceRef p;std::vector<Case> cases;QJsonArray unregistered;
    QJsonObject reference;
    {
        Session s(args[2]);p=init(s.client,args[3],manifest,well);
        if(manifest["workstationReferenceQueries"].toBool())
            reference=checkReferenceQueries(s.client,c.settings,str(manifest,"projectId"));
        const auto related=s.client.availableSoftware(c.settings,true);const auto recipients=s.client.availableReceivers(c.settings);
        check(std::any_of(related.begin(),related.end(),[](const auto& software){return software.id=="sim-receiver";})
              &&std::find(recipients.begin(),recipients.end(),"sim-reader")!=recipients.end(),"Expected receiver authorization missing");
        const auto down=s.client.availableDatasets(c.settings,false,package);const auto up=s.client.availableDatasets(c.settings,true,{},"sim-receiver");
        std::set<std::string> codes,resources;
        for(auto entry:all){
            Case item;item.seed=entry.toObject();item.binding=binding(c,item.seed,str(manifest,"projectId"));const auto code=item.binding.downloadModel.typeCode;
            const auto* def=vdbDatasetByCode(code);
            check(def&&codes.insert(code).second&&resources.insert(str(item.seed,"resourceId")).second,"Duplicate or unknown fixture group");
            check(vdbDatasetDirection(*def,VdbDirection::Download).status==VdbMappingStatus::ModelDefined && item.seed["download"].toBool()
                && hasRegistration(down,item.binding),"Download registration mismatch: "+code);
            check((vdbDatasetDirection(*def,VdbDirection::Upload).status==VdbMappingStatus::ModelDefined)==item.binding.uploadEnabled
                &&hasRegistration(up,item.binding)==item.binding.uploadEnabled,"Upload registration mismatch: "+code);
            check((vdbDatasetDirection(*def,VdbDirection::ScenePush).status==VdbMappingStatus::ModelDefined)==item.seed["scene"].toBool(),"Scene declaration mismatch");
            item.owners=approvedOwners(well,item.seed);cases.push_back(std::move(item));
        }
        unregistered=checkUnregistered(s.client,p,cases.front().binding);
        receiveAll(s.client,p,c,package,cases);
    }
    Session s(args[2]);const auto reopened=s.client.identifyProject(args[3].toStdString());
    check(p.storeId==reopened.storeId && p.generation==reopened.generation,"Reopened project identity changed");
    DataService db;std::string err;check(db.openProjectReadOnly(p.directory,err),err);
    check(db.projectCrs()==str(manifest,"workspaceCrs"),"Reopened study-area CRS changed");
    for(auto& item:cases)try{verifyReopened(db,s.client,p,item);}
        catch(const std::exception& ex){throw std::runtime_error(item.binding.id+": "+ex.what());}
    db.closeProject();
    for(auto& item:cases)try{freeze(s.client,p,item);}
        catch(const std::exception& ex){throw std::runtime_error(item.binding.id+": "+ex.what());}
    sendAll(s.client,p,c,cases);checkLocalOnly(p,well,cases,unregistered,manifest["localFieldSamples"].toObject());
    const auto localFields=reopenLocalFieldSamples(p,args[4],manifest["localFieldSamples"].toObject());
    QJsonArray results;for(auto& item:cases)results.append(item.report);
    write(args[5],{{"storeId",QString::fromStdString(p.storeId)},{"generation",QString::fromStdString(p.generation)},
                   {"groups",results},{"blockedGroups",unregistered},{"localFieldReadback",localFields},{"referenceQueries",reference}});
}
void acknowledge(const QStringList& args){
    const auto receipt=read(args[4]),evidence=read(args[5]);
    int count=0;WorkspaceRef previous;
    {
        Session s(args[2]);previous=s.client.identifyProject(args[3].toStdString());
        check(str(receipt,"storeId")==previous.storeId&&str(receipt,"generation")==previous.generation,"Receipt belongs to another project");
        for(const auto item:receipt["groups"].toArray()){
            const auto r=item.toObject();if(r["stage"]!="converted")continue;
            const auto id=group_checks::text(r,"jobId").toLongLong();const auto proof=evidence.value(r["resultId"].toString()).toString();
            check(id>0&&!proof.isEmpty(),"Missing independent receiver evidence");s.client.recordReadBack(previous,id,proof.toStdString());++count;
        }
    }
    Session s(args[2]);const auto p=s.client.identifyProject(args[3].toStdString());
    check(p.storeId==previous.storeId&&p.generation==previous.generation,"Readback workspace identity changed");
    const auto jobs=s.client.jobs(p,0,128);check(jobs.size()==size_t(count)&&count==19,"Unexpected readback count");
    QJsonObject persisted;
    for(const auto& job:jobs){
        const auto resultId=QString::fromStdString(job.target.localResourceId);
        check(job.stage==VdbJobStage::ReadBack && !persisted.contains(resultId) && evidence.contains(resultId)
              && job.evidence==evidence.value(resultId).toString().toStdString(),"Readback evidence not durable");
        persisted.insert(resultId,QJsonObject{{"jobId",QString::number(job.id)},{"stage","read-back"},
                                              {"evidence",QString::fromStdString(job.evidence)}});
    }
    write(QFileInfo(args[4]).dir().filePath("workstation-readback.json"),persisted);
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{const auto args=app.arguments();check(args.size()==6,"Expected --exercise AGENT PROJECT MANIFEST RECEIPT or --ack AGENT PROJECT RECEIPT EVIDENCE");
        if(args[1]=="--exercise")exercise(args);else if(args[1]=="--ack")acknowledge(args);else throw std::runtime_error("Unknown group acceptance mode");
        return 0;
    }catch(const std::exception& ex){std::cerr<<ex.what()<<'\n';return 1;}
}
