#include "transport_test_fixture.h"
#include "paleo_data/service.h"
#include "paleo_data/vdb_sync.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QtEndian>

using namespace paleo::data;
namespace {
void checked(bool result,const std::string& why) { if(!result)throw std::runtime_error(why); }
void permissions(Fixture& fixture,const std::string& object="well",const std::string& code="VDB_3") {
    QJsonObject ds{{"typeId","type"},{"typeCode",QString::fromStdString(code)},{"isTable",code=="VDB_3"?1:0},
                   {"botPts",QJsonObject{{QString::fromStdString(object),QJsonArray{"pt"}}}}};
    fixture.expect("GET","/resource/modelResources?upload=false&packageId=pack",success(QJsonArray{ds}));
}
QByteArray segyBody(){
    constexpr int samples=3,stride=240+4*samples;
    QByteArray data(3600+2*stride,0);
    qToBigEndian<quint16>(2000,data.data()+3216);
    qToBigEndian<quint16>(samples,data.data()+3220);
    qToBigEndian<quint16>(5,data.data()+3224);
    qToBigEndian<quint16>(0x0100,data.data()+3500);
    qToBigEndian<quint16>(1,data.data()+3502);
    for(int i=0;i<2;++i){
        auto* trace=data.data()+3600+i*stride;
        qToBigEndian<quint16>(samples,trace+114);
        qToBigEndian<quint16>(2000,trace+116);
        qToBigEndian<qint32>(10+i,trace+188);
        qToBigEndian<qint32>(20,trace+192);
        qToBigEndian<quint32>(0x3f800000,trace+240);
    }
    return data;
}
void binaryRoundtrip(bool las){
    const QByteArray payload=las?
        QByteArray("~V\r\nVERS. 2.0\r\nWRAP. NO\r\n~W\r\nWELL. RAW\r\nNULL. -999.25\r\n"
                   "~C\r\nDEPT.FT\r\nGR.API\r\n~A\r\n-2 -999.25\r\n0 -999\r\n")
        :segyBody();
    const std::string group=las?"VDB_5":"VDB_2067";
    const std::string bot=las?"well":"survey";
    const std::string suffix=las?"las":"sgy";
    Fixture wire;auto network=TransportFixture::create(wire.settings(),wire.port());wire.login();network->authenticate();
    QTemporaryDir tmp;std::string error;
    auto path=tmp.filePath("project").toStdString();
    DataService db;checked(db.createProject(path,"originals",error),error);
    std::vector<WellboreRef> owners;
    if(las){
        WellInfo w;w.wellName="RAW";long long wid=0;
        checked(db.declareIdentifiedWell(w,"RAW-UWI",wid,error),error);
        owners.push_back({wid,"main"});
    }
    VdbBinding b;b.id="file";b.environment=wire.base();b.software="fixture";b.softwareVersion="2.0";
    b.projectId="p";b.typeId="type";b.registrationReference="fixture";b.downloadEnabled=b.uploadEnabled=true;
    b.downloadModel.typeCode=group;b.uploadModel=b.downloadModel;
    checked(VdbProject(db).bind(b,error),error);
    WorkstationSync sync(db,*network,wire.settings());ReceiveScope scope;scope.bindingId=b.id;scope.bot=bot;scope.packageId="pack";
    permissions(wire,bot,group);
    QJsonObject row{{"resourceId","resource"},{"typeId","type"},{"typeCode",QString::fromStdString(group)},
        {"bo","object"},{"bot",QString::fromStdString(bot)},{"resourceName","binary resource"},{"dataType",QString::fromStdString(suffix)}};
    wire.expect("POST","/exchange/getResourceList",success(QJsonObject{{"current",1},{"total",1},{"records",QJsonArray{row}}}));
    bool done=false;checked(sync.discover("scan",scope,done,error),error);demand(done,"Binary scan incomplete");
    std::vector<ReceiveTask> tasks;checked(sync.inbox(0,8,tasks,error),error);const auto id=tasks.at(0).id;
    permissions(wire,bot,group);
    wire.expect("POST","/exchange/downloadResources",success(QJsonArray{QJsonObject{{"resourceId","resource"},{"logId","log"}}}));
    checked(sync.receiveStep(id,{},error),error);permissions(wire,bot,group);
    wire.expect("POST","/exchange/getDownloadStatus",success(QJsonArray{QJsonObject{{"id","log"},{"resourceId","resource"},
        {"typeId","type"},{"statusCode","SUCCESS"},{"fileId","source"}}}));
    checked(sync.receiveStep(id,{},error),error);permissions(wire,bot,group);
    const auto disposition=las?"Content-Disposition: attachment\r\n":"Content-Disposition: attachment; filename=\"traces.sgy\"\r\n";
    wire.expect("GET","/exchange/downloadFile/source",response(payload,disposition));
    checked(sync.receiveStep(id,{},error),error);
    checked(sync.receiveStep(id,owners,error),error);
    db.closeProject();checked(db.openProject(path,error),error);
    checked(sync.inbox(0,5,tasks,error),error);
    VdbRevision rev;checked(VdbProject(db).revision(tasks.at(0).revision,rev,error),error);
    const auto digest=QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex().toStdString();
    demand(rev.members.size()==1 && rev.members.front().sha256==digest && rev.members.front().bytes==payload.size() &&
           rev.members.front().generatedMemberName==las,"Incoming binary identity changed");
    if(las){
        std::vector<WellboreObjectRef> sets;
        checked(db.listWellboreObjects(owners[0],WellboreObjectKind::LogSet,0,8,sets,error),error);
        demand(sets.size()==1,"LAS projection missing");
        LogSet raw,processed;checked(db.readLogSet(sets[0].id,false,raw,error),error);
        checked(db.readLogSet(sets[0].id,true,processed,error),error);
        demand(raw.depthInfo.depthUnit=="FT" && raw.samplingAxis.depthValues==std::vector<double>{-2,0} &&
            raw.logCurves.at(0).sampleValues==std::vector<double>{-999.25,-999} &&
            std::isnan(processed.logCurves.at(0).sampleValues[0]) && processed.logCurves.at(0).sampleValues[1]==-999,
            "LAS raw, source-declared null, depth units or real negative value changed");
    }else{
        std::vector<DataEntry> entries;checked(db.listData("volumes",0,entries,error),error);
        demand(entries.size()==1,"SEG-Y metadata missing");SeismicVolume volume;
        checked(db.readVolume(entries[0].id,volume,error),error);
        demand(volume.geometry.traceCount==2 && volume.sampling.sampleCount==3 && volume.traces.empty(),"SEG-Y metadata changed");
    }
    VdbJobs jobs(db);VdbSendOptions target;target.bindingId=b.id;target.bo="object";target.bot=bot;
    target.name="confirmed result";target.localResourceId="result";VdbJob job;
    if(las){
        demand(!jobs.confirm("freeze",rev.revisionId,target,job,error) && error=="VdbOutgoingFilenameRequired",
               "Locally generated filename escaped to the platform");
        target.memberNames={"confirmed.las"};
    }
    checked(jobs.confirm("freeze",rev.revisionId,target,job,error),error);
    {
        auto audit=QSqlDatabase::addDatabase("QSQLITE","receipt-publication-audit");
        audit.setDatabaseName(QString::fromStdString(path)+"/data.sqlite");
        audit.setConnectOptions("QSQLITE_OPEN_READONLY");
        demand(audit.open(),"Open published journal for independent verification");
        QSqlQuery batch(audit);
        batch.prepare("SELECT clean,lease_renewals FROM vdb_exchange_publication_journal WHERE revision=?");
        batch.addBindValue(rev.revisionId);
        demand(batch.exec() && batch.next() && batch.value(0).toInt()==1 && batch.value(1).toLongLong()>=1,
               "a real fenced lease renewal must preserve clean publication evidence");
    }
    QSqlDatabase::removeDatabase("receipt-publication-audit");
    demand(job.files.size()==1 && job.files.front().sha256==digest && job.files.front().bytes==payload.size() &&
        job.files.front().name==(las?"confirmed.las":"traces.sgy"),"Frozen original changed");
    QFile file(QString::fromStdString(path)+"/"+QString::fromStdString(job.files.front().storedPath));
    demand(file.open(QIODevice::ReadOnly) && file.readAll()==payload,"Frozen bytes differ from full incoming file");
    wire.verify();
}
void list(Fixture& fixture,int page,QString id,QString bo="W",int total=2,
          QString type="type",QString name="layer"){
    permissions(fixture);
    QJsonObject item{{"resourceId",id},{"typeId",type},{"typeCode","VDB_3"},{"dataType","json"},
                     {"resourceName",name},{"bo",bo},{"bot","well"}};
    fixture.expect("POST","/exchange/getResourceList",success(QJsonObject{{"total",total},{"current",page},
        {"records",QJsonArray{item}}}),[page](const Request& r){
        demand(r.object()==QJsonObject{{"current",page},{"size",1},{"bot","well"},{"types",QJsonArray{"type"}},
            {"bos",QJsonArray{"W"}},{"projectId","project"},{"packageId","pack"}},"Discovery escaped selected scope");
    });
}
void request(Fixture& fixture,const QString& rid,const QString& log){
    permissions(fixture);
    fixture.expect("POST","/exchange/downloadResources",success(QJsonArray{QJsonObject{
        {"resourceId",rid},{"logId",log}}}),[rid](const Request& r){
        auto o=r.object();demand(o.value("bot")=="well" && o.value("typeId")=="type" &&
            o.value("resources").toArray().first().toObject()==QJsonObject{{"bo","W"},{"bot","well"},
            {"resourceName","layer"},{"resourceId",rid}},"Wrong conversion request");
    });
}
void convert(Fixture& fixture,const QString& rid,const QString& log,const QString& file){
    permissions(fixture);
    fixture.expect("POST","/exchange/getDownloadStatus",success(QJsonArray{QJsonObject{{"id",log},
        {"typeId","type"},{"resourceId",rid},{"fileId",file},{"statusCode","SUCCESS"}}}),
        [log](const Request& r){demand(r.array()==QJsonArray{log},"status queried with wrong log");});
}
void run(){
    Fixture wire;
    auto network=TransportFixture::create(wire.settings(),wire.port());
    wire.login();network->authenticate();
    QTemporaryDir temp;
    std::string error;
    const auto path=temp.filePath("project").toUtf8().toStdString();
    DataService db;
    checked(db.createProject(path,"synthetic",error),error);
    WellInfo well;well.wellName="SYN";
    long long wid=0;checked(db.declareIdentifiedWell(well,"UWI-SYN",wid,error),error);
    WellboreDeclaration bore;bore.wellbore={{wid,"side"},"侧钻",true};
    checked(db.registerWellbore(bore,error),error);
    VdbBinding b;
    b.id="binding";b.projectId="project";b.workArea="area";b.typeId="type";
    b.environment=wire.base();b.software="fixture";b.softwareVersion="2.0";b.registrationReference="fixture registration";
    b.downloadModel.typeCode="VDB_3";b.downloadModel.layout=VdbJsonLayout::SingleRecord;
    b.downloadModel.layoutEvidence="synthetic single record";b.downloadEnabled=true;
    checked(VdbProject(db).bind(b,error),error);
    WorkstationSync sync(db,*network,wire.settings());
    ReceiveScope scope;
    scope.bindingId=b.id;scope.packageId="pack";scope.bot="well";scope.bos={"W"};scope.pageSize=1;
    bool done=false;
    permissions(wire,"unrelated");
    demand(!sync.discover("scan",scope,done,error) && error=="VdbDownloadObjectTypeNotAuthorized","Unapproved type admitted");
    list(wire,1,"R1");checked(sync.discover("scan",scope,done,error),error);demand(!done,"Page 1 closed scan");
    std::vector<ReceiveTask> pending;
    checked(sync.inbox(0,2,pending,error),error);
    demand(pending.size()==1 && !sync.receiveStep(pending[0].id,{},error) && error=="VdbScanNotComplete",
           "Conversion started before remaining pages could identify contradictory duplicates");
    auto wrong=scope;wrong.packageId="other";
    demand(!sync.discover("scan",wrong,done,error) && error=="VdbScanScopeChanged","Scan scope rebound");
    list(wire,2,"R2","different");
    demand(!sync.discover("scan",scope,done,error) && error=="VdbResourceOutsideScope","Outside-scope resource persisted");
    db.closeProject();checked(db.openProject(path,error),error);
    list(wire,2,"R2");checked(sync.discover("scan",scope,done,error),error);demand(done,"Missing final checkpoint");
    checked(sync.discover("scan",scope,done,error),error);demand(done,"Closed scan not idempotent");
    std::vector<ReceiveTask> tasks;
    checked(WorkstationSync::listInbox(db,0,1,tasks,error),error);
    demand(tasks.size()==1 && tasks[0].resourceId=="R1","First durable page");
    const auto first=tasks[0].id;
    checked(sync.inbox(first,4,tasks,error),error);
    demand(tasks.size()==1 && tasks[0].resourceId=="R2","Wrong keyset page");
    const auto second=tasks[0].id;

    request(wire,"R1","L1");checked(sync.receiveStep(first,{},error),error);
    db.closeProject();checked(db.openProject(path,error),error);
    convert(wire,"R1","L1","F1");checked(sync.receiveStep(first,{},error),error);
    const QByteArray body=R"({"Well_Name":"SYN","Wellbore_Name":"侧钻","Strata_Name":"T","STRATA_LEVEL":"组","MD":-19,"Bottom_MD":0,"Longitude":120,"Latitude":32})";
    permissions(wire);
    wire.expect("GET","/exchange/downloadFile/F1",response(body,"Content-Disposition: attachment; filename=x.json; filename*=UTF-8''%E5%88%86%E5%B1%82.json\r\n"));
    checked(sync.receiveStep(first,{},error),error);
    db.closeProject();checked(db.openProject(path,error),error);
    demand(!sync.receiveStep(first,{},error) && error=="VdbWellboreBindingRequired","Missing owner allowed");
    checked(sync.receiveStep(first,{{wid,"side"}},error),error);
    checked(sync.receiveStep(first,{},error),error); // No request or second publication.
    checked(sync.inbox(0,10,tasks,error),error);
    demand(tasks[0].stage=="published" && tasks[0].revision>0,"Receipt did not commit atomically");
    VdbRevision rev;checked(VdbProject(db).revision(tasks[0].revision,rev,error),error);
    demand(rev.members.size()==1 && rev.members[0].member=="分层.json" && rev.members[0].originalFileId=="F1" &&
        rev.members[0].sha256==QCryptographicHash::hash(body,QCryptographicHash::Sha256).toHex().toStdString(),
        "Original file identity lost");
    std::vector<WellboreObjectRef> native;
    checked(db.listWellboreObjects({wid,"side"},WellboreObjectKind::IntervalTrack,0,8,native,error),error);
    demand(native.size()==1,"Published projection escaped selected wellbore");
    request(wire,"R2","L2");checked(sync.receiveStep(second,{},error),error);
    convert(wire,"WRONG","L2","F2");
    demand(!sync.receiveStep(second,{},error) && error=="VdbConversionReceiptMismatch","Foreign receipt accepted");
    checked(sync.inbox(first,8,tasks,error),error);demand(tasks.at(0).stage=="review","Contract failure not retained");
    demand(!sync.resumeReceive(second,"other diagnostic","operator receipt","",error) &&
        error=="VdbReceiveReviewStale","Stale intervention accepted");
    convert(wire,"R2","L2","F2");
    checked(sync.resumeReceive(second,"VdbConversionReceiptMismatch","synthetic platform reconciliation","",error),error);
    convert(wire,"R2","L2","F2");checked(sync.receiveStep(second,{},error),error);
    permissions(wire);
    wire.expect("GET","/exchange/downloadFile/F2",response(body,"Content-Disposition: attachment; filename=\"../bad.json\"\r\n"));
    demand(!sync.receiveStep(second,{},error) && error=="VdbOriginalFileNameUnconfirmed","Unsafe name used for publication");
    demand(!sync.resumeReceive(second,"VdbOriginalFileNameUnconfirmed","synthetic review","",error) &&
        error=="VdbReceiveNeedsCorrectedSource","Unverified filename substituted");

    // Inject the state of a completed takeover immediately before the first
    // worker's HTTP response returns. Its delayed remote log must not win.
    permissions(wire);
    QJsonObject rf{{"resourceId","R3"},{"typeId","type"},{"typeCode","VDB_3"},{"dataType","json"},
                   {"resourceName","layer"},{"bo","W"},{"bot","well"}};
    wire.expect("POST","/exchange/getResourceList",success(QJsonObject{{"current",1},{"total",1},{"records",QJsonArray{rf}}}));
    checked(sync.discover("fence-scan",scope,done,error),error);
    checked(sync.inbox(second,8,tasks,error),error);const auto last=tasks.at(0).id;
    permissions(wire);
    wire.expect("POST","/exchange/downloadResources",success(QJsonArray{QJsonObject{{"resourceId","R3"},{"logId","stale-log"}}}),
        [&](const Request&){
            std::string nested;
            demand(!sync.receiveStep(last,{},nested) && nested=="VdbReceiveLeaseBusy","Live worker's lease was not exclusive");
            {
                auto takeover=QSqlDatabase::addDatabase("QSQLITE","vdb-fence-fixture");
                takeover.setDatabaseName(QString::fromStdString(path)+"/data.sqlite");
                demand(takeover.open(),"Takeover connection");
                QSqlQuery q(takeover);
                q.prepare("UPDATE vdb_exchange_inbox SET generation=generation+1,owner=NULL,lease_end=0,"
                          "stage='converting',log_id='winning-log' WHERE id=? AND stage='requesting'");
                q.addBindValue(last);demand(q.exec() && q.numRowsAffected()==1,"Inject newer generation");
            }
            QSqlDatabase::removeDatabase("vdb-fence-fixture");
        });
    demand(!sync.receiveStep(last,{},error) && error=="VdbReceiveLeaseExpired","Stale worker committed after takeover");
    checked(sync.inbox(second,8,tasks,error),error);
    demand(tasks.at(0).logId=="winning-log" && tasks.at(0).stage=="converting","Lost winning worker's log");
    list(wire,1,"foreign","W",3,"another-software-model");
    checked(sync.discover("overlap",scope,done,error),error);demand(!done,"Foreign row closed the scan");
    list(wire,2,"allowed","W",2);
    demand(!sync.discover("overlap",scope,done,error) && error=="VdbScanPageCoverageChanged","Changed total accepted");
    list(wire,2,"allowed","W",3);checked(sync.discover("overlap",scope,done,error),error);
    db.closeProject();checked(db.openProject(path,error),error);
    list(wire,3,"allowed","W",3,"type","different layer");
    demand(!sync.discover("overlap",scope,done,error) && error=="VdbDuplicateResourceMetadataChanged","Divergent duplicates accepted");
    list(wire,3,"allowed","W",3);checked(sync.discover("overlap",scope,done,error),error);
    demand(done,"A repeated wire row must still advance the page checkpoint");
    checked(sync.inbox(last,8,tasks,error),error);
    demand(tasks.size()==1 && tasks[0].resourceId=="allowed","Duplicate task or wrong scope in shared result");
    wire.verify();
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{run();binaryRoundtrip(true);binaryRoundtrip(false);return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
