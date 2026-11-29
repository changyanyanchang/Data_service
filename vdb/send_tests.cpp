#include "transport_test_fixture.h"
#include "paleo_data/vdb_sync.h"
#include "paleo_data/service.h"

using namespace paleo::data;
namespace {
void check(bool ok,const std::string& message){
    if(!ok)throw std::runtime_error(message);
}
void run(){
    Fixture endpoint;
    auto settings=endpoint.settings();
    auto transport=TransportFixture::create(settings,endpoint.port());
    endpoint.login();
    transport->authenticate();
    QTemporaryDir tmp;
    DataService service;
    std::string error;
    const auto root=tmp.filePath("project").toStdString();
    check(service.createProject(root,"VDB",error),error);
    WellInfo well;well.wellName="TEST";
    long long wellId=0;
    check(service.declareIdentifiedWell(well,"TEST-UWI",wellId,error),error);
    const WellboreRef owner{wellId,"side"};
    WellboreDeclaration bore;bore.wellbore={owner,"SIDE",true};
    check(service.registerWellbore(bore,error),error);
    VdbBinding binding;binding.id="binding";binding.projectId="project";binding.typeId="type";
    binding.environment=settings.expectedBaseUrl;binding.software=settings.software;
    binding.softwareVersion=settings.softwareVersion;
    binding.registrationReference="fixture registration";
    binding.uploadEnabled=binding.downloadEnabled=true;
    binding.downloadModel.typeCode="VDB_3";binding.downloadModel.layout=VdbJsonLayout::RecordArray;
    binding.downloadModel.layoutEvidence="fixture model";binding.uploadModel=binding.downloadModel;
    VdbProject project(service);
    check(project.bind(binding,error),error);
    QFile file(tmp.filePath("strata.json"));
    check(file.open(QIODevice::WriteOnly),"fixture file");
    const QByteArray bytes=R"([{"Well_Name":"TEST","Wellbore_Name":"SIDE","Strata_Name":"A","STRATA_LEVEL":"组","Longitude":100.1,"Latitude":30.2,"MD":100,"Bottom_MD":200}])";
    check(file.write(bytes)==bytes.size(),"fixture bytes");file.close();
    VdbResourceInput input;input.bindingId=binding.id;input.resourceId="input";input.resourceName="strata";input.bo="SIDE";input.bot="well";
    input.files={{"strata.json","f","l",file.fileName().toStdString(),{},VdbFileFormat::Json,{owner}}};
    VdbPublication base,revisionA,revisionB;
    check(project.receive(input,base,error),error);
    check(project.edit(base.currentRevisionId,{{0,0,"MD","110"}},revisionA,error),error);
    VdbJobs jobs(service);
    VdbSendOptions target;target.bindingId=binding.id;target.name="strata edited";
    target.bo="SIDE";target.bot="well";target.localResourceId="result-1";
    VdbJob a,b;
    check(jobs.confirm("confirm-A",revisionA.revisionId,target,a,error),error);
    check(project.edit(revisionA.revisionId,{{0,0,"MD","120"}},revisionB,error),error);
    target.localResourceId="result-2";
    check(jobs.confirm("confirm-B",revisionB.revisionId,target,b,error),error);
    service.closeProject();check(service.openProject(root,error),error);
    WorkstationSync sync(service,*transport,settings);
    const QJsonArray models{QJsonObject{{"typeId","type"},{"typeCode","VDB_3"},{"isTable",1},
                                        {"metaFeilds",QJsonArray{}},{"botPts",QJsonObject{{"well",QJsonArray{}}}}}};
    auto authorized=[&](int n){
        for(int i=0;i<n;++i)endpoint.expect("GET","/resource/modelResources?upload=true",success(models));
    };
    const std::vector<long long> batch{a.id,b.id};
    auto step=[&]{check(sync.sendStep(batch,"test-worker",error),error);endpoint.verify();};
    for(int i=0;i<2;++i){
        authorized(2);
        endpoint.expect("POST","/exchange/uploadFile",success(i==0?"file-A":"file-B"),[&](const Request& request){
            const auto headerEnd=request.body.indexOf("\r\n\r\n");
            const auto end=request.body.indexOf("\r\n--",headerEnd+4);
            demand(headerEnd>=0 && end>headerEnd,"no multipart payload");
            auto object=QJsonDocument::fromJson(request.body.mid(headerEnd+4,end-headerEnd-4)).array().at(0).toObject();
            demand(request.body.contains("name=\"fileContent\"") && object["MD"].toInt()==(i==0?110:120)
                   && object["Wellbore_Name"]=="SIDE","sent wrong frozen revision");
        });
        step();
    }
    authorized(3);
    endpoint.expect("POST","/exchange/saveResourceList",success(QJsonArray{"log-B","log-A"}),[](const Request& r){
        auto list=r.object()["resourceList"].toArray();
        demand(list.size()==2 && list.at(0).toObject()["fileIds"]=="file-A" &&
               list.at(1).toObject()["fileIds"]=="file-B","incorrect list of frozen files");
    });
    step();
    QJsonArray status;
    status.append(QJsonObject{{"id","log-B"},{"typeId","type"},{"resourceId","result-2"},{"statusCode","FAIL"}});
    status.append(QJsonObject{{"id","log-A"},{"typeId","type"},{"resourceId","result-1"},{"statusCode","SUCCESS"}});
    for(int i=0;i<2;++i)endpoint.expect("POST","/exchange/getDownloadStatus",success(status));
    step();
    check(jobs.get(a.id,a,error)&&a.stage==VdbJobStage::Converted&&a.logId=="log-A","wrong result A");
    check(jobs.get(b.id,b,error)&&b.stage==VdbJobStage::Failed&&b.logId=="log-B","wrong result B");
    check(jobs.readBack(a.id,"fixture recipient independently checked received bytes",error),error);
    target.localResourceId="ambiguous";
    VdbJob unknown;check(jobs.confirm("confirm-loss",revisionB.revisionId,target,unknown,error),error);
    authorized(2);endpoint.expect("POST","/exchange/uploadFile",success("file-loss"));
    check(sync.sendStep({unknown.id},"test-worker",error),error);
    authorized(3);endpoint.expect("POST","/exchange/saveResourceList",response("{"));
    check(!sync.sendStep({unknown.id},"test-worker",error),"lost response acknowledged");
    endpoint.verify();
    check(jobs.get(unknown.id,unknown,error)&&unknown.stage==VdbJobStage::SubmissionUnknown,"lost response replayable");
    check(!sync.sendStep({unknown.id},"new-worker",error),"blind resend");
    endpoint.verify();
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{run();return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
