#include "paleo_data/vdb_project.h"
#include "paleo_data/vdb_jobs.h"
#include "paleo_data/service.h"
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
    VdbJob pending;
    target.localResourceId="result-2";check(live.confirm("cmd-result-2",current.currentRevisionId,target,pending,e),e);
    VdbJob previousLease;
    check(live.claim(pending.id,"pre-snapshot uploader",60,previousLease,e)
        && live.recordFile(previousLease,0,"transient-upload",e),e);
    const auto bundle=tmp.filePath("backup").toStdString(),recovery=tmp.filePath("recovered").toStdString();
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
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{run();return 0;}catch(const std::exception& e){std::cerr<<phase<<": "<<e.what()<<'\n';return 1;}
}
