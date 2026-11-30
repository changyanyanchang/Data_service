#include "paleo_data/vdb_project.h"
#include "paleo_data/vdb_jobs.h"
#include "paleo_data/service.h"
#include "store/project_store.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>
#include <source_location>
#include <stdexcept>

using namespace paleo::data;
namespace {
const char* phase="create project";
void check(bool ok,const std::string& message,const std::source_location& where=std::source_location::current()){
    if(!ok)throw std::runtime_error(std::to_string(where.line())+": "+message);
}
void store(const QString& path,const QByteArray& data){
    QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"open fixture");
    check(f.write(data)==data.size(),"write fixture");
}
QByteArray layer(int top){
    return QByteArray("[{\"Well_Name\":\"SYNTH\",\"Wellbore_Name\":\"SIDE\",\"Strata_Name\":\"L1\",\"STRATA_LEVEL\":\"组\",\"MD\":")
        +QByteArray::number(top)+",\"Bottom_MD\":200,\"Longitude\":105.5,\"Latitude\":30.25}]";
}
void surveyOrigins() {
    phase="derive well survey coordinates from a verified wellhead";
    QTemporaryDir tmp;check(tmp.isValid(),"temporary survey project");
    const auto root=tmp.filePath("project").toStdString();
    DataService db;std::string error;
    check(db.createProject(root,"survey reference",error),error);
    check(db.setProjectCrs("EPSG:32650","m",error),error);
    WellInfo well;well.wellName="SYN";
    long long wellId=0;check(db.declareIdentifiedWell(well,"SYN-UWI",wellId,error),error);
    WellboreDeclaration side;side.wellbore={{wellId,"side"},"SIDE",true};
    check(db.registerWellbore(side,error),error);
    VdbProject project(db);
    for(const auto* code:{"VDB_4","VDB_1"}) {
        VdbBinding binding;binding.id=code;binding.environment="fixture";binding.projectId="P";
        binding.workArea="A";binding.software="fixture";binding.softwareVersion="1";binding.typeId=code;
        binding.registrationReference="fixture";binding.downloadEnabled=binding.uploadEnabled=true;
        binding.downloadModel.typeCode=code;binding.downloadModel.layout=VdbJsonLayout::RecordArray;
        binding.downloadModel.layoutEvidence="fixture";binding.uploadModel=binding.downloadModel;
        if(binding.id=="VDB_4"){
            auto unknown=binding;unknown.id="unknown";check(project.bind(unknown,error),error);
            binding.downloadModel.offsetReference="wellhead";
            binding.downloadModel.offsetReferenceEvidence="fixture E/N metre offsets relative to bound wellhead";
            binding.uploadModel=binding.downloadModel;
        }
        check(project.bind(binding,error),error);
    }
    auto receive=[&](const char* code,const char* id,const QByteArray& content,std::string crs,VdbPublication& result){
        const auto name=tmp.filePath("payload.json");store(name,content);
        VdbResourceInput input;input.bindingId=code;input.resourceId=id;input.resourceName=id;
        input.bo="SIDE";input.bot="井筒";input.crs=std::move(crs);
        input.files={{"payload.json","f","l",name.toStdString(),{},VdbFileFormat::Json,{{wellId,"side"}}}};
        return project.receive(input,result,error);
    };
    auto field=[&](long long revision,std::string_view code) {
        std::vector<VdbRecord> rows;
        check(project.records(revision,0,0,1,rows,error)&&rows.size()==1,error);
        for(const auto& f:rows.front().properties)if(f.wireCode==code)return f.valueJson;
        return std::string();
    };
    const QByteArray survey=R"([{"Well_Name":"SYN","Wellbore_Name":"SIDE","MD":100,"AZIM":270,"INCL":10,"DX":-12.50,"DY":2.25}])";
    const QByteArray head=R"([{"Well_Name":"SYN","Wellbore_Name":"SIDE","Longitude":117,"Latitude":30,"X":501450.25,"Y":3320410.75,"Coord_Units":"m","Horizontal_coordinate_system":"EPSG:32650"}])";
    VdbPublication early,header,projected,other;
    check(receive("VDB_4","early",survey,"EPSG:32650",early),error);
    check(field(early.revisionId,"Coord_X").empty(),"survey used a missing wellhead");
    check(!project.resolveSurveyCoordinates(early.revisionId,other,error)&&error=="VdbSurveyOriginUnconfirmed",error);
    check(receive("VDB_1","header",head,"EPSG:32650",header),error);
    check(receive("unknown","offset-unknown",survey,"EPSG:32650",other),error);
    check(field(other.revisionId,"Coord_X").empty(),"undeclared offset origin inferred from a matching wellhead");
    check(!project.resolveSurveyCoordinates(other.revisionId,projected,error)&&error=="VdbSurveyOffsetReferenceUnconfirmed",error);
    VdbPublication refreshed;
    check(project.resolveSurveyCoordinates(early.revisionId,refreshed,error)&&refreshed.revisionId!=early.revisionId,error);
    check(project.resolveSurveyCoordinates(refreshed.revisionId,other,error)&&other.duplicate&&
          other.revisionId==refreshed.revisionId,"resolution was not idempotent");
    check(!project.resolveSurveyCoordinates(early.revisionId,other,error)&&error=="VdbRevisionConflict","stale survey revision");
    check(receive("VDB_4","survey",survey,"EPSG:32650",projected),error);
    check(std::stod(field(projected.revisionId,"Coord_X"))==501437.75 &&
          std::stod(field(projected.revisionId,"Coord_Y"))==3320413.0,"verified metre offsets");
    QByteArray wrong=survey;wrong.replace("\"DX\":-12.50","\"DX\":-12.50,\"Coord_X\":501437.751");
    check(!receive("VDB_4","conflict",wrong,"EPSG:32650",other)&&error.starts_with("VdbTrajectoryCoordinateConflict"),error);
    check(receive("VDB_4","other-crs",survey,"EPSG:3857",other),error);
    check(field(other.revisionId,"Coord_X").empty(),"used a wellhead in a different CRS");
    db.closeProject();check(db.openProject(root,error),error);
    check(field(early.revisionId,"Coord_X").empty() && std::stod(field(refreshed.revisionId,"Coord_Y"))==3320413.0 &&
          std::stod(field(projected.revisionId,"Coord_X"))==501437.75,
          "reopen changed a historical survey");
    VdbRevision reopened;check(project.revision(projected.revisionId,reopened,error),error);
    QFile raw(QDir(QString::fromStdString(root)).filePath(QString::fromStdString(reopened.members[0].storedPath)));
    check(raw.open(QIODevice::ReadOnly)&&raw.readAll()==survey,"original survey bytes were replaced");
    VdbJobs jobs(db);VdbSendOptions target;target.bindingId="VDB_4";target.localResourceId="survey-result";
    target.name="survey result";target.bo="SIDE";target.bot="井筒";target.crs="EPSG:32650";
    VdbJob frozen;check(jobs.confirm("survey-send",projected.revisionId,target,frozen,error),error);
    QFile output(QDir(QString::fromStdString(root)).filePath(QString::fromStdString(frozen.files.at(0).storedPath)));
    check(output.open(QIODevice::ReadOnly)&&output.readAll().contains("\"Coord_X\":501437.75"),"frozen result lacks derived X");
}
void run(){
    QTemporaryDir tmp;check(tmp.isValid(),"temporary project");
    const auto root=tmp.filePath("project").toStdString(),input=tmp.filePath("strata.json").toStdString();
    std::string e;DataService db;
    check(db.createProject(root,"integration",e),e);
    WellInfo well;well.wellName="SYNTH";
    long long wellId=0;check(db.declareIdentifiedWell(well,"SYNTH-UWI",wellId,e),e);
    WellboreDeclaration side;side.wellbore={WellboreRef{wellId,"side"},"SIDE",true};
    check(db.registerWellbore(side,e),e);
    VdbBinding b;b.id="b";b.software="synthetic";b.softwareVersion="1";b.projectId="p";b.environment="fixture";
    b.typeId="9007199254740993";b.registrationReference="synthetic registration";b.memberManifestReference="synthetic manifest";
    b.downloadEnabled=b.uploadEnabled=true;b.downloadModel.typeCode="VDB_3";b.downloadModel.layout=VdbJsonLayout::RecordArray;
    b.downloadModel.layoutEvidence="synthetic approved record array";b.uploadModel=b.downloadModel;
    VdbProject p(db);check(p.bind(b,e),e);check(p.bind(b,e),e);
    auto other=b;other.environment="other";check(!p.bind(other,e),"binding mutation accepted");
    VdbResourceInput in;in.bindingId=b.id;in.resourceId="9007199254740997";in.resourceName="layers";in.bot="井筒";in.bo="SIDE";
    in.files={{"strata.json","f1","l1",input,{},VdbFileFormat::Json,{{wellId,"side"}}}};
    store(QString::fromStdString(input),layer(105));
    phase="receive first resource";
    VdbPublication received;check(p.receive(in,received,e),e);const auto first=received.revisionId;
    check(first>0 && !received.conflict && first==received.currentRevisionId,"first publish");
    VdbPublication repeated;check(p.receive(in,repeated,e)&&repeated.duplicate && repeated.revisionId==first,e);
    std::vector<WellboreObjectRef> tracks;
    check(db.listWellboreObjects({wellId,"side"},WellboreObjectKind::IntervalTrack,0,20,tracks,e)&&tracks.size()==1,e);
    check(db.listWellboreObjects({wellId,"main"},WellboreObjectKind::IntervalTrack,0,20,tracks,e)&&tracks.empty(),e);
    phase="edit project resource";
    VdbPublication edited;check(p.edit(first,{{0,0,"MD","110"}},edited,e),e);
    check(!p.edit(first,{{0,0,"MD","111"}},repeated,e),"stale edit");
    const auto local=edited.revisionId;
    auto value=[&](long long revision){
        std::vector<VdbRecord> rows;check(p.records(revision,0,0,1,rows,e)&&rows.size()==1,e);
        for(const auto& field:rows.front().properties)if(field.wireCode=="MD")return std::stod(field.valueJson);
        throw std::runtime_error("missing MD");
    };
    check(value(local)==110 && value(first)==105,"revision immutability");
    store(QString::fromStdString(input),layer(115));
    VdbPublication conflict;check(p.receive(in,conflict,e)&&conflict.conflict&&conflict.currentRevisionId==local,e);
    check(value(conflict.revisionId)==115 && value(local)==110,"competing versions");
    store(QString::fromStdString(input),layer(114));
    VdbPublication keep;check(p.receive(in,keep,e)&&keep.conflict,e);
    check(!p.keepLocal(first,keep.revisionId,"stale head",e),"stale keep-local decision");
    check(p.keepLocal(local,keep.revisionId,"reviewed synthetic layer",e),e);
    check(p.receive(in,repeated,e)&&repeated.duplicate&&!repeated.conflict&&repeated.currentRevisionId==local,e);
    check(!p.adopt(local,keep.revisionId,e),"resolved version was silently adopted");
    store(QString::fromStdString(input),layer(115));
    auto broken=in;broken.files.push_back({"missing.json","f2","l2","missing-file",{},VdbFileFormat::Json,{{wellId,"side"}}});
    check(!p.receive(broken,repeated,e),"partial multi-file commit");
    check(p.adopt(local,conflict.revisionId,e),e);
    db.closeProject();check(db.openProject(root,e),e);
    VdbRevision current;check(p.revision(conflict.revisionId,current,e)&&current.currentRevisionId==conflict.revisionId,e);
    check(value(current.currentRevisionId)==115,"reopened chosen values");
    phase="collect unreferenced service assets";
    store(QString::fromStdString(input),"invalid synthetic JSON");
    check(!p.receive(in,repeated,e),"invalid JSON published");
    VdbAssetCollection candidates;
    check(p.collectUnusedAssets(0,100,false,candidates,e) && candidates.eligible==1 && candidates.removed==0,e);
    check(p.collectUnusedAssets(0,100,true,candidates,e) && candidates.removed==1,e);
    check(p.collectUnusedAssets(0,100,false,candidates,e) && candidates.eligible==0,e);
    check(value(first)==105 && value(local)==110 && value(current.currentRevisionId)==115,"collected referenced member");
    phase="freeze send jobs";
    VdbJobs live(db);
    VdbSendOptions target;target.bindingId=b.id;target.localResourceId="result-1";
    target.name="Reviewed layer";target.bo="SIDE";target.bot="井筒";
    VdbJob queued;check(live.confirm("cmd-result-1",current.currentRevisionId,target,queued,e),e);
    ResultImpactReport impact;
    const auto immutable=ResultVersionRef{"vdb-object",std::to_string(received.objectId),std::to_string(current.currentRevisionId)};
    const auto frozen=ResultVersionRef{"vdb-delivery",std::to_string(queued.id),immutable.version};
    if(!db.queryResultImpact({"vdb-asset",current.members.at(0).sha256,{}},impact,e))
        throw std::runtime_error("Could not query native asset "+current.members.at(0).sha256+": "+e);
    check(std::any_of(impact.affected.begin(),impact.affected.end(),[&](const auto& x){return x.result==frozen && x.distance==2;}),
          "file digest to frozen VDB delivery dependency lost");
    check(db.queryResultImpact({"vdb-object",immutable.key,std::to_string(first)},impact,e),e);
    check(std::none_of(impact.affected.begin(),impact.affected.end(),[&](const auto& x){return x.result==frozen;}),
          "independent remote replacement incorrectly depends on an older revision");
    VdbJob pending;
    target.localResourceId="result-2";check(live.confirm("cmd-result-2",current.currentRevisionId,target,pending,e),e);
    VdbJob previousLease;
    check(live.claim(pending.id,"pre-snapshot uploader",60,previousLease,e)
        && live.recordFile(previousLease,0,"transient-upload",e),e);
    const auto bundle=tmp.filePath("backup").toStdString(),recovery=tmp.filePath("recovered").toStdString();
    const ResultVersionRef review{"peer-review","strata-handoff","1"};
    check(db.registerResultDependencies(review,{frozen},e),e);
    phase="create backup";check(db.backupVdbProject(bundle,e),e);
    check(!db.backupVdbProject(bundle,e),"backup never overwrites a preceding bundle");
    check(!db.backupVdbProject(tmp.filePath("cancelled").toStdString(),e,[]{return true;})
          && !QFileInfo::exists(tmp.filePath("cancelled")),"cancelled bundle not published");
    // Simulate remote acceptance after the snapshot. A recovered Ready row must be reconciled.
    VdbJob claim;
    check(live.claim(queued.id,"live worker",60,claim,e),e);
    check(live.recordFile(claim,0,"remote-file",e)&&live.beginSubmission(claim,e)&&live.recordSubmission(claim,"accepted-after-snapshot",e),e);
    phase="restore backup";check(DataService::restoreVdbProject(bundle,recovery,e),e);
    check(!DataService::restoreVdbProject(bundle,recovery,e),"restore never overwrites another project");
    {
        phase="recover jobs";DataService restored;check(restored.openProject(recovery,e),e);
        ResultImpactReport restoredImpact;
        check(restored.queryResultImpact({"vdb-asset",current.members.at(0).sha256,{}},restoredImpact,e),e);
        check(std::any_of(restoredImpact.affected.begin(),restoredImpact.affected.end(),[&](const auto& x){
            return x.result==review && x.distance==3;
        }),"recovered bundle lost the original -> VDB object -> delivery -> reviewed product chain");
        VdbProject copy(restored);VdbRevision before;
        check(copy.revision(first,before,e)&&before.members.size()==1,e);
        QFile original(QDir(QString::fromStdString(recovery)).filePath(QString::fromStdString(before.members[0].storedPath)));
        check(original.open(QIODevice::ReadOnly)&&original.readAll()==layer(105),"historical original restored");
        VdbJobs isolated(restored);VdbJob old;
        check(isolated.get(queued.id,old,e) && old.stage==VdbJobStage::SubmissionUnknown && old.owner.empty()
            && old.files.size()==1 && QFileInfo::exists(QDir(QString::fromStdString(recovery)).filePath(QString::fromStdString(old.files[0].storedPath))),"frozen outbox and unknown outcome preserved");
        check(!isolated.claim(queued.id,"new worker",60,old,e)&&e=="VdbRestoreBindingNeedsReview","restored binding is suspended");
        check(isolated.reviewRestoredBinding(b.id,"operator checked environment and remote list",e),e);
        check(!isolated.claim(queued.id,"new worker",60,old,e),"binding review alone cannot replay older ready job");
        check(isolated.reconcile(queued.id,"accepted-after-snapshot","remote status readback",e),e);
        check(isolated.get(queued.id,old,e)&&old.stage==VdbJobStage::WaitingConversion&&old.logId=="accepted-after-snapshot",
              "accepted result resumes monitoring without submitting again");
        check(!isolated.releaseRestoredUnsubmitted(queued.id,"invalid",e),"known accepted result cannot be marked unsubmitted");
        check(!isolated.beginSubmission(previousLease,e),"a stale worker cannot submit after restore");
        check(!isolated.releaseRestoredUnsubmitted(pending.id,{},e),"resend requires an individual reconciliation record");
        check(isolated.releaseRestoredUnsubmitted(pending.id,"verified by receiver: no second result",e),e);
        check(isolated.claim(pending.id,"reviewed retry",60,old,e) && old.stage==VdbJobStage::Uploading
            && old.files.size()==1 && old.files[0].fileId.empty(),"approved retry starts with fresh upload identifiers");
    }
    {
        phase="reject damaged backup";
        const auto asset=QDir(QString::fromStdString(bundle)).filePath(QString::fromStdString(current.members[0].storedPath));
        check(QFile::setPermissions(asset,QFileDevice::ReadOwner|QFileDevice::WriteOwner),"unlock fixture for corruption");
        QFile bad(asset);check(bad.open(QIODevice::ReadWrite)&&bad.write("X")==1,"damage byte without changing length");bad.close();
        check(!DataService::restoreVdbProject(bundle,tmp.filePath("bad").toStdString(),e) && e=="VdbBackupDigestMismatch"
              &&!QFileInfo::exists(tmp.filePath("bad")),"broken asset never publishes a restored directory");
        check(QFile::remove(asset),"remove corrupted fixture");
        check(!DataService::restoreVdbProject(bundle,tmp.filePath("missing").toStdString(),e) && !QFileInfo::exists(tmp.filePath("missing")),
            "missing referenced original prevents restoration");
    }
    phase="distinguish neighboring managed projections from native edits";
    auto sampleBinding=b;sampleBinding.id="neighbouring-samples";sampleBinding.typeId="sample-type";
    sampleBinding.downloadModel.typeCode="VDB_11";sampleBinding.uploadModel=sampleBinding.downloadModel;
    check(p.bind(sampleBinding,e),e);
    const auto samplesFile=tmp.filePath("samples.json");
    store(samplesFile,R"([{"Well_Name":"SYNTH","Wellbore_Name":"SIDE","MD":142.5,"Sample_No":"A","Porosity":12.5}])");
    auto neighboring=in;neighboring.bindingId=sampleBinding.id;neighboring.resourceId="sample-A";
    neighboring.files={{"samples.json","sample-file","sample-log",samplesFile.toStdString(),{},VdbFileFormat::Json,{{wellId,"side"}}}};
    check(p.receive(neighboring,repeated,e)&&!repeated.conflict,e);
    VdbRevision sampleA;
    check(p.revision(repeated.revisionId,sampleA,e)&&sampleA.members.size()==1,e);
    target.localResourceId="unchanged-original";VdbJob approved;
    check(live.confirm("permitted-after-neighbour",current.currentRevisionId,target,approved,e),e);
    std::vector<WellboreObjectRef> owned;
    check(db.listWellboreObjects({wellId,"side"},WellboreObjectKind::IntervalTrack,0,64,owned,e),e);
    const auto native=std::find_if(owned.begin(),owned.end(),[&](const auto& tr){return tr.sourceId==current.members[0].sourceId;});
    check(native!=owned.end(),"current interval ownership missing");
    std::vector<IntervalRecord> intervals;check(db.readIntervals(native->id,Missing,Missing,intervals,e)&&intervals.size()==1,e);
    intervals[0].value.topDepth=118;check(db.saveInterval(native->id,intervals.front(),e),e);
    neighboring.resourceId="sample-B";check(p.receive(neighboring,repeated,e)&&!repeated.conflict,e);
    target.localResourceId="requires-manual-review";
    check(!live.confirm("refuse-native-edit",current.currentRevisionId,target,approved,e)&&e=="VdbNativeEditNeedsReview",
        "a later independent VDB resource masked a real native interval edit");

    phase="preserve changes to an automatically selected project coordinate system";
    target.bindingId=sampleBinding.id;
    const auto beforeCrs=repeated.revisionId;
    {
        // Stage a declared CRS on another source, independently of this
        // projection. The next normal VDB receipt will recalculate project CRS.
        detail::ProjectStore staged;
        check(staged.open(QString::fromStdString(root),false,{},e),e);
        check(staged.saveCoordinateSystemCandidate(sampleA.members.front().sourceId,"source",1,"EPSG:32649","m",e),e);
        staged.close();
    }
    check(db.projectCrs()!="EPSG:32649","fixture already uses the new automatic CRS");
    target.localResourceId="before-automatic-crs";
    check(live.confirm("before-automatic-crs",beforeCrs,target,approved,e),e);
    neighboring.resourceId="sample-with-automatic-crs";
    check(p.receive(neighboring,repeated,e)&&!repeated.conflict&&db.projectCrs()=="EPSG:32649",e);
    target.localResourceId="after-automatic-crs";
    check(!live.confirm("after-automatic-crs",beforeCrs,target,approved,e)&&e=="VdbNativeEditNeedsReview",
          "automatically changing the coordinate system of older projections was ignored");

    phase="distinguish a host edit committed inside a neighboring publication";
    const auto protectedRevision=repeated.revisionId;
    target.localResourceId="sample-before-host-edit";
    check(live.confirm("sample-before-host-edit",protectedRevision,target,approved,e),e);
    const auto samplesAfter=[&](long long cursor){
        std::vector<WellboreObjectRef> rows;
        std::string error;
        check(db.listWellboreObjects({wellId,"side"},WellboreObjectKind::SampleTable,cursor,64,rows,error),error);
        return rows;
    };
    const auto existing=samplesAfter(0);
    check(!existing.empty(),"fixture must have a published sample table");
    const auto cursor=existing.back().id;
    ModelChangeHead before,after;
    check(db.readModelChangeHead(before,e),e);
    bool hostChangedCrs=false;
    const auto hostCallback=[&]{
        // Same-connection reads see the new table before the publication commits.
        if(!hostChangedCrs && !samplesAfter(cursor).empty()){
            std::string error;
            check(db.setProjectCrs("EPSG:4267","deg",error),error);
            hostChangedCrs=true;
        }
        return false;
    };
    neighboring.resourceId="sample-with-host-edit";
    check(p.receive(neighboring,repeated,e,hostCallback)&&!repeated.conflict,e);
    check(hostChangedCrs && db.projectCrs()=="EPSG:4267","manual change must be durable");
    check(db.readModelChangeHead(after,e) && after.generation==before.generation
          && after.sequence==before.sequence+1,"expected one joint model change batch");
    target.localResourceId="sample-after-host-edit";
    check(!live.confirm("sample-after-host-edit",protectedRevision,target,approved,e)&&e=="VdbNativeEditNeedsReview",
          "a neighbor publication masked a real CRS edit in its own transaction");
    target.localResourceId="mixed-birth";
    check(!live.confirm("mixed-birth",repeated.revisionId,target,approved,e)&&e=="VdbNativeEditNeedsReview",
          "the new member silently inherited a mixed transaction as a clean baseline");

    phase="keep the freeze transaction outside host callbacks";
    neighboring.resourceId="sample-after-mixed";
    check(p.receive(neighboring,repeated,e)&&!repeated.conflict,e);
    target.localResourceId="callback-freeze";
    bool sawCallback=false;
    const auto checkPendingJobs=[&]{
        sawCallback=true;
        std::vector<VdbJob> jobs;
        std::string error;
        check(live.list(0,128,jobs,error),error);
        check(std::none_of(jobs.begin(),jobs.end(),[](const auto& job){return job.commandId=="callback-freeze";}),
              "host callback observed an uncommitted frozen job");
        return false;
    };
    check(live.confirm("callback-freeze",repeated.revisionId,target,approved,e,checkPendingJobs)&&sawCallback,e);

    phase="protect inactive and unknown projection history";
    VdbRevision retired;
    check(p.revision(repeated.revisionId,retired,e)&&retired.members.size()==1,e);
    check(db.deleteData("source",retired.members.front().sourceId,e),e);
    check(!live.confirm("retired-source",retired.revisionId,target,approved,e)&&e=="VdbNativeEditNeedsReview",
          "a retired source was accepted");
    neighboring.resourceId="sample-before-generation-fork";
    check(p.receive(neighboring,repeated,e)&&!repeated.conflict,e);
    check(live.confirm("before-generation-fork",repeated.revisionId,target,approved,e),e);
    check(db.readModelChangeHead(before,e)&&db.forkModelGeneration(before,after,e)&&before.generation!=after.generation,e);
    check(!live.confirm("after-generation-fork",repeated.revisionId,target,approved,e)&&e=="VdbNativeEditNeedsReview",
          "an unknown projection history was accepted");
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{surveyOrigins();run();return 0;}catch(const std::exception& e){std::cerr<<phase<<": "<<e.what()<<'\n';return 1;}
}
