#include <paleo_data/service.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <chrono>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <thread>

using namespace paleo::data;
static void check(bool ok, const std::string& why,const std::source_location& where=std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::to_string(where.line())+": "+why);
}
static std::string utf8(const QString& value) { return value.toUtf8().toStdString(); }

static void confirmWholeLasOwner() {
    QTemporaryDir dir;
    const auto project = utf8(dir.filePath("owner-project"));
    std::string error;
    DataService writer;
    check(writer.createProject(project, "owners", error), error);
    const auto saveSource = [&](const QString& name, const std::vector<std::string>& owners) {
        const QString path = dir.filePath(name);
        const QByteArray bytes = "prepared LAS " + name.toUtf8();
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "write source fixture");
        file.close();
        ParsedFile parsed;
        parsed.kind = "logs";
        parsed.status = "parsed";
        for (const auto& owner : owners) {
            WellDataset well;
            well.wellInfo.wellName = owner;
            LogSet log;
            log.logSetName = "Gamma";
            log.samplingAxis.depthValues = {100, 101};
            LogCurve curve;
            curve.curveName = "GR";
            curve.sampleValues = {12, 13};
            log.logCurves.push_back(curve);
            well.wellbore.logSets.push_back(log);
            parsed.wells.push_back(well);
        }
        long long id = 0;
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
        check(writer.importPreparedFile(utf8(path), utf8(path), utf8(path), digest, parsed, id, error), error);
        check(QFile::remove(path), "remove original; only persisted parent records may be consulted");
        return id;
    };
    const auto single = saveSource("A.LAS", {"A"});
    const auto multiple = saveSource("multiple.las", {"A", "B"});
    const auto empty = saveSource("empty.las", {});
    std::vector<long long> owners, both;
    check(writer.listSourceWells(single, owners, error) && owners.size() == 1, "single stored parent");
    check(writer.listSourceWells(multiple, both, error) && both.size() == 2, "two stored parents");
    const long long a = owners.front(), b = both.front() == a ? both.back() : both.front();
    check(writer.listSourceWells(empty, owners, error) && owners.empty(), "no stored parent");
    const ExternalWellboreKey external{"legacy", "field", "external-b"};
    WellboreDeclaration wrong{{{b, "branch-b"}, "B branch"}, external, SourceWellboreKey{single, "file"}};
    WellboreDeclaration correct{{{a, "branch-a"}, "A branch"}, {}, SourceWellboreKey{single, "file"}};
    const auto confirm = [&](const WellboreDeclaration& declaration) {
        SourceIndexEntry source;
        ModelChangeHead head;
        check(writer.readSourceIndexEntry(declaration.source->sourceId, source, error), error);
        check(writer.readModelChangeHead(head, error), error);
        return confirmSourceWellbore(project, head.storeId, head.generation, source.sha256, declaration, error);
    };
    std::optional<WellboreRef> found;
    for (const auto id : {single, multiple, empty}) {
        wrong.source->sourceId = id;
        check(!confirm(wrong) && error == "SourceWellMismatch", "wrong, ambiguous or absent parent rejected");
        check(!writer.registerWellbore(wrong, error) && error == "SourceWellMismatch", "all LAS file writes check the parent");
        check(writer.findWellbore(*wrong.source, found, error) && !found, "rejected file left no binding");
    }
    auto firstOwner = correct;
    firstOwner.source->sourceId = multiple;
    firstOwner.wellbore.ref.wellId = both.front();
    check(!confirm(firstOwner) && error == "SourceWellMismatch", "first of two stored parents is still ambiguous");
    WellborePage page;
    check(writer.findWellbore(external, found, error) && !found, "rejected confirmation left no external identity");
    check(writer.listWellbores(b, {}, 10, page, error) && page.items.size() == 1 && !page.items[0].declared,
          "rejected confirmation left no bore");

    // Existing bindings from before parent validation can be corrected only by
    // explicitly confirming the actual parent of this file.
    wrong.source->sourceId = single;
    auto oldBore = wrong;
    oldBore.source.reset();
    check(writer.registerWellbore(oldBore, error), error);
    auto otherMember = oldBore;
    otherMember.source = SourceWellboreKey{single, "legacy-member"};
    check(confirm(otherMember), "named members retain their own declared parent");
    auto otherFile = oldBore;
    otherFile.source = SourceWellboreKey{saveSource("bundle.txt", {"A", "B"}), "file"};
    check(confirm(otherFile), "non-LAS bindings retain their declaration semantics");
    writer.closeProject();
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", "old-cross-well-binding");
        db.setDatabaseName(QString::fromStdString(project) + "/data.sqlite");
        check(db.open(), "open historical fixture");
        QSqlQuery row(db);
        check(row.prepare("INSERT INTO wellbore_source_bindings(source_id,member_key,well_id,bore_key) VALUES(?,'file',?,'branch-b')"),
              "prepare historical binding fixture");
        row.addBindValue(single); row.addBindValue(b);
        check(row.exec(), "seed binding written by the historical version");
    }
    QSqlDatabase::removeDatabase("old-cross-well-binding");
    check(writer.openProject(project, error), error);
    check(!confirm(wrong) && error == "SourceWellMismatch", "legacy wrong parent cannot be reaffirmed");
    check(!writer.registerWellbore(correct, error), "generic registration cannot overwrite a bound file");
    auto conflictingExternal = correct;
    conflictingExternal.external = external;
    check(!confirm(conflictingExternal), "repair cannot move an existing external identity");
    check(writer.findWellbore(*wrong.source, found, error) && found == wrong.wellbore.ref, "failed repair rolled back");
    check(confirm(correct), error);
    ModelChangeHead repaired, repeat;
    check(writer.readModelChangeHead(repaired, error) && confirm(correct) && writer.readModelChangeHead(repeat, error) &&
          repeat.sequence == repaired.sequence, "confirming the repaired parent is idempotent");
    auto otherBore = correct;
    otherBore.wellbore = {{a, "other"}, "Another A bore"};
    check(!confirm(otherBore) && error.starts_with("WellboreConflict"), "same-parent bore conflict is preserved");
    writer.closeProject();
    DataService reader;
    check(reader.openProjectReadOnly(project, error), error);
    check(reader.findWellbore(*correct.source, found, error) && found == correct.wellbore.ref, "repaired file after reopen");
    check(reader.findWellbore(external, found, error) && found == wrong.wellbore.ref, "original external binding preserved");
    check(reader.findWellbore(*otherMember.source, found, error) && found == wrong.wellbore.ref, "other member preserved");
    check(reader.listWellbores(b, {}, 10, page, error) && page.items.size() == 2, "original declared bore preserved");
}

static void confirmWhileLegacyWriterCommits(const std::string& project, long long wellId, long long sourceId) {
    DataService reader;
    std::string error;
    check(reader.openProjectReadOnly(project, error), error);
    ModelChangeHead before, after;
    SourceIndexEntry source;
    check(reader.readModelChangeHead(before, error) && reader.readSourceIndexEntry(sourceId, source, error), error);
    WellboreDeclaration branch{{{wellId, "legacy-race"}, "Legacy race"}, {},
                               SourceWellboreKey{sourceId, "legacy-member"}};

    // ProjectStore numbers successive Qt connections. Once the writable connection
    // appears, the read-only check has completed. SQLite still holds our legacy write.
    const auto connections = QSqlDatabase::connectionNames().filter("paleo_data_");
    check(connections.size() == 1, "single review reader before concurrent confirmation");
    const auto readerNumber = connections.front().section('_', -1).toLongLong();
    const auto writableConnection = QStringLiteral("paleo_data_%1").arg(readerNumber + 2);
    bool accepted = false;
    std::string decision;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", "legacy-wellbore-writer");
        db.setDatabaseName(QString::fromStdString(project) + "/data.sqlite");
        check(db.open(), "open legacy database connection");
        QSqlQuery query(db);
        check(query.exec("BEGIN IMMEDIATE") &&
              query.exec("UPDATE wells SET remark='changed by legacy client'"), "start legacy change");
        std::jthread confirmation([&] {
            accepted = confirmSourceWellbore(project, before.storeId, before.generation, source.sha256, branch, decision);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (!QSqlDatabase::contains(writableConnection) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const bool reachedWritableOpen = QSqlDatabase::contains(writableConnection);
        check(query.exec("COMMIT"), "commit legacy change");
        confirmation.join();
        check(reachedWritableOpen, "confirmation reached writable open after read-only preflight");
    }
    QSqlDatabase::removeDatabase("legacy-wellbore-writer");
    check(!accepted && decision == "StaleModelGeneration", "old generation confirmation rejected after rebuild");
    check(reader.readModelChangeHead(after, error) && before.generation != after.generation, "legacy edit rebuilt the generation");
    std::optional<WellboreRef> found;
    check(reader.findWellbore(*branch.source, found, error) && !found, "stale confirmation left no binding");
    check(confirmSourceWellbore(project, after.storeId, after.generation, source.sha256, branch, error), error);
    check(reader.findWellbore(*branch.source, found, error) && found == branch.wellbore.ref, "fresh confirmation persisted");
}

static void runContract() {
    QTemporaryDir dir;
    check(dir.isValid(), "temporary directory");
    const auto project = utf8(dir.filePath("工区"));
    std::string error;
    long long wellId = 0, sourceId = 0;
    {
        DataService writer;
        check(writer.createProject(project, "wellbores", error), error);
        WellInfo well; well.wellName = "A-1";
        check(writer.createWell(well, wellId, error), error);
        QFile source(dir.filePath("来源.txt"));
        const QByteArray bytes("two independently identified worksheet members");
        check(source.open(QIODevice::WriteOnly) && source.write(bytes) == bytes.size(), "write source"); source.close();
        ParsedFile parsed; parsed.kind = "synthetic"; parsed.status = "parsed";
        WellDataset dataset; dataset.wellInfo = well; parsed.wells.push_back(dataset);
        const auto path = utf8(source.fileName());
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
        check(writer.importPreparedFile(path, path, path, digest, parsed, sourceId, error), error);
    }
    const WellboreRef main{wellId, "main"}, first{wellId, "side-a"}, second{wellId, "side-b"};
    const ExternalWellboreKey external{"system", "project-a", "same-object"};
    const SourceWellboreKey member{sourceId, "sheet:1"};
    WellboreDeclaration branch{{first, "重名分支"}, external, member};
    WellborePage page;
    std::optional<WellboreRef> found;
    {
        DataService legacy;
        check(legacy.openProjectReadOnly(project, error), error);
        check(legacy.listWellbores(wellId, {}, 1, page, error), error);
        check(page.items.size() == 1 && page.items[0].ref == main &&
              page.items[0].displayName == "主井筒" && page.nextKey.empty(), "legacy main key");
        check(legacy.findWellbore(member, found, error) && !found, "legacy file did not declare a bore member");
        check(!legacy.registerWellbore(branch, error), "read-only registration");
    }
    {
        DataService writer;
        check(writer.openProject(project, error), error);
        ModelChangeHead before, after, repeat;
        check(writer.readModelChangeHead(before, error), error);
        SourceIndexEntry source;
        check(writer.readSourceIndexEntry(sourceId, source, error), error);
        check(!confirmSourceWellbore(project, before.storeId, "another-generation", source.sha256, branch, error) &&
              error == "StaleModelGeneration", "stale generation must not receive the binding");
        check(!confirmSourceWellbore(project, before.storeId, before.generation, "changed", branch, error) &&
              error == "SourceRevisionChanged", "stale source must not receive the binding");
        check(confirmSourceWellbore(project, before.storeId, before.generation, source.sha256, branch, error), error);
        check(writer.readModelChangeHead(after, error) && after.sequence > before.sequence, "identity change published");
        check(writer.registerWellbore(branch, error) && writer.readModelChangeHead(repeat, error) &&
              repeat.sequence == after.sequence, "repeat does not create a new model change");
        auto conflict = branch;
        conflict.wellbore.ref = second;
        conflict.external->project = "other-project";
        check(!writer.registerWellbore(conflict, error) && error.find("WellboreConflict") != std::string::npos,
              "source member already belongs to first branch");
        check(writer.findWellbore(*conflict.external, found, error) && !found, "external registration was rolled back");
        check(writer.listWellbores(wellId, {}, 10, page, error) && page.items.size() == 2, "conflicting branch was rolled back");
        conflict.source->member = "sheet:2";
        check(writer.registerWellbore(conflict, error), error);
        check(writer.findWellbore(*conflict.external, found, error) && found == second, "external project scopes the key");
        conflict.external = external;
        check(!writer.registerWellbore(conflict, error) && error.find("WellboreConflict") != std::string::npos,
              "external identity cannot switch branches");
        branch.wellbore.displayName = "different";
        check(!writer.registerWellbore(branch, error), "same stable key with contradictory name");
        auto missing = branch; missing.source->sourceId += 1000;
        check(!writer.registerWellbore(missing, error), "missing source");
        check(!writer.listWellbores(wellId + 10000, {}, 1, page, error), "missing parent well");
        check(!writer.listWellbores(wellId, {}, 0, page, error), "invalid limit");
    }
    {
        DataService reader;
        check(reader.openProjectReadOnly(project, error), error);
        check(reader.findWellbore(external, found, error) && found == first, "read external after reopening");
        check(reader.findWellbore(member, found, error) && found == first, "read source member after reopening");
        check(reader.listWellbores(wellId, {}, 2, page, error) && page.items.size() == 2 &&
              page.items[0].ref == main && page.items[1].ref == first && page.nextKey == first.key, "first page");
        check(!page.items[0].declared && page.items[1].declared, "implicit main and confirmed branch");
        check(reader.listWellbores(wellId, page.nextKey, 2, page, error) && page.items.size() == 1 &&
              page.items[0].ref == second && page.items[0].displayName == "重名分支" && page.nextKey.empty(), "second page");
        WellInfo old;
        check(reader.readWellInfo(wellId, old, error) && old.wellName == "A-1", "legacy well API");
    }
    confirmWhileLegacyWriterCommits(project, wellId, sourceId);
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", "future-wellbore");
        db.setDatabaseName(dir.filePath("工区/data.sqlite"));
        check(db.open(), "open version fixture");
        QSqlQuery version(db);
        check(version.exec("UPDATE ds_meta SET value=2 WHERE key='wellbore_identity_schema'"), "future schema fixture");
    }
    QSqlDatabase::removeDatabase("future-wellbore");
    DataService future;
    check(future.openProjectReadOnly(project, error), error);
    check(!future.listWellbores(wellId, {}, 1, page, error) && error.find("Unsupported") != std::string::npos,
          "future schema is not interpreted as legacy");
}

static void publishToExplicitBores() {
    QTemporaryDir dir;
    DataService service;
    std::string error;
    const auto project=utf8(dir.filePath("explicit"));
    check(service.createProject(project,"confirmed",error),error);
    WellInfo head;
    head.wellName="SAME";
    long long first=0,second=0;
    check(service.createWell(head,first,error),error);
    check(service.registerWellbore({{{first,"lateral"},"支井"}, {}, {}},error),error);

    // An existing source and declared bore must survive the name-index migration.
    const auto path=dir.filePath("layers.json");
    const QByteArray bytes="synthetic layers";
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size(),"write layer fixture");
    file.close();
    const auto sha=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString();
    auto layer=[&](double top) {
        WellDataset well;
        well.wellInfo.wellName="SAME";
        IntervalTrack track;
        track.trackName="层";
        GeologicalInterval interval;
        interval.intervalName="顶部";
        interval.topDepth=top;
        track.intervals.push_back(interval);
        well.wellbore.intervalTracks.push_back(track);
        return well;
    };
    ParsedFile parsed;
    parsed.status="parsed"; parsed.kind="intervals"; parsed.wells={layer(42)};
    long long legacySource=0;
    check(service.importPreparedFile(utf8(path),utf8(path),utf8(path),sha,parsed,legacySource,error),error);
    check(service.confirmWellUwi(first,"001-X",error),error);
    check(service.declareIdentifiedWell(head,"002-X",second,error) && first!=second,error);
    check(!service.confirmWellUwi(second,"001-X",error),"conflicting UWI must fail");
    WellQueryValue query;
    bool found=false;
    check(!service.readWellQueryValue(0,"SAME",query,found,error) && !found && error.find("AmbiguousWellName")!=std::string::npos,
          "name-only read must reject two physical wells");
    check(service.readWellQueryValue(second,{},query,found,error) && found && query.id==second,error);
    check(service.registerWellbore({{{second,"lateral"},"支井"}, {}, {}},error),error);
    parsed.wells={layer(101),layer(202)};
    parsed.wells[0].wellInfo.uwi="001-X";
    parsed.wells[1].wellInfo.uwi="002-X";
    {
        auto& member=parsed.wells[0];
        auto& details=member.wellInfo.headerDetails.emplace();
        details.longitude=110.25; details.projectedX=503201.5; details.kellyBushingElevation=0;
        details.kellyBushingUnit="m"; details.wellCategory="探井"; details.spudDate="2025-02-11";
        details.declaredCrs="local datum";
        member.wellInfo.fieldName="A field"; member.wellInfo.totalDrilledDepth=311.5;
        member.defaultDepthInfo.depthType="MD";member.defaultDepthInfo.depthUnit="m";
        SurveyPoint station{10,12,14,9.5,0,-7,300.5,800.5,-1.5,"001"};
        member.wellbore.trajectories.push_back({"survey","grid",{station}});
        auto& td=member.timeDepthRelations.emplace_back();
        td.relationName="td";td.timeUnit="ms";td.depthTimePairs.push_back({10,20,300,800,-2.5,9.5});
        member.wellbore.faciesEvidence.push_back({0,1.25,"测井相","0004","钟形","GR"});
        member.wellbore.faciesEvidence.back().inputSha256.push_back(sha);
        member.wellbore.faciesEvidence.back().interpretationMethod="reviewed";
    }
    SeismicInterpretation horizon;
    horizon.kind=SeismicInterpretationKind::Horizon;horizon.dimension=SeismicDimension::Line2D;
    horizon.domain=SeismicVerticalDomain::Time;horizon.name="H1";horizon.surveyName="survey";
    horizon.verticalUnit="ms"; horizon.points.resize(2);
    horizon.points[0].lineName="L1";horizon.points[0].cdp="001";horizon.points[0].zTime=-25.5;
    horizon.points[1]=horizon.points[0];horizon.points[1].cdp="002";horizon.points[1].zTime=0;
    SeismicInterpretation fault;
    fault.kind=SeismicInterpretationKind::Fault;fault.dimension=SeismicDimension::Survey3D;
    fault.domain=SeismicVerticalDomain::Depth;fault.points.resize(1);fault.points[0].inlineLabel="001";
    fault.points[0].crosslineLabel="008";fault.points[0].stickLabel="seg-03";fault.points[0].zDepth=0;
    SeismicInterpretation boundary;
    boundary.kind=SeismicInterpretationKind::FaultBoundary;boundary.dimension=SeismicDimension::Unknown;
    boundary.points.resize(1);boundary.points[0].x=-20;
    parsed.seismicInterpretations={horizon,fault,boundary};
    std::vector<WellboreRef> owners{{first,"lateral"},{second,"lateral"}};
    long long sourceId=0;
    {
        const auto valid=parsed.wells[0].wellbore.faciesEvidence.front();
        auto& evidence=parsed.wells[0].wellbore.faciesEvidence.front();
        const auto expectRejection=[&]{
            check(!service.importBoundPreparedFile(utf8(path),"invalid-evidence",utf8(path),sha,parsed,owners,sourceId,error)
                  && sourceId==0 && error.find("Invalid facies evidence")!=std::string::npos,
                  "invalid evidence must roll back the import");
            evidence=valid;
        };
        evidence.evidenceType="unknown";expectRejection();
        evidence.logFaciesTag=" ";expectRejection();
        evidence.evidenceDescription=" ";expectRejection();
        evidence.topMeasuredDepth=0.001;expectRejection();
        evidence.evidenceCode=std::string(65,'c');expectRejection();
        evidence.evidenceDescription=std::string(1001,'d');expectRejection();
        evidence.logFaciesTag=std::string(129,'t');expectRejection();
        const QString nonBmp=QString::fromUtf8("𠀀");
        for(const auto type:{"岩心","井壁取心","岩屑录井","测井相","气测","成像测井","地震"}){
            evidence.evidenceType=type;
            evidence.topMeasuredDepth=-0.01;
            evidence.evidenceCode=utf8(nonBmp.repeated(64));
            evidence.evidenceDescription=utf8(nonBmp.repeated(1000));
            evidence.logFaciesTag=evidence.evidenceType=="测井相"?utf8(nonBmp.repeated(128)):"";
            check(service.importBoundPreparedFile(utf8(path),"evidence-boundary",utf8(path),sha,
                  parsed,owners,sourceId,error),error);
            check(service.deleteData("source",sourceId,error),error);
        }
        evidence=valid;
    }
    check(service.importBoundPreparedFile(utf8(path),"bound-input",utf8(path),sha,parsed,owners,sourceId,error),error);
    const long long published=sourceId;
    parsed.seismicInterpretations[0].points[0].zDepth=4;
    check(!service.importBoundPreparedFile(utf8(path),"invalid-geometry",utf8(path),sha,parsed,owners,sourceId,error)
          && sourceId==0 && error.find("domain mismatch")!=std::string::npos,"time/depth mismatch rolls back file");
    parsed.seismicInterpretations.clear();
    check(!service.registerWellbore({{{first,"lateral"},"支井"},{},SourceWellboreKey{published,"file"}},error)
          && error=="SourceWellboreMismatch","whole-file binding cannot override split members");
    auto wrong=owners;
    wrong[1]=wrong[0];
    check(!service.importBoundPreparedFile(utf8(path),"wrong-branch",utf8(path),sha,parsed,wrong,sourceId,error)
          && sourceId==0,"UWI mismatch must roll back the whole file");
    // Same physical well, two distinct bores in a single subsequent source.
    parsed.wells[1].wellInfo.uwi="001-X";
    parsed.wells[1].wellbore.intervalTracks[0].intervals[0].topDepth=303;
    owners[1]={first,"main"};
    check(service.importBoundPreparedFile(utf8(path),"split-input",utf8(path),sha,parsed,owners,sourceId,error),error);
    const auto splitSource=sourceId;
    ParsedFile headerFile;
    headerFile.kind="well_head";headerFile.status="parsed";headerFile.wells.emplace_back().wellInfo.uwi="002-X";
    check(service.importBoundPreparedFile(utf8(path),"only well header",utf8(path),sha,headerFile,{{second,"main"}},sourceId,error),error);
    std::vector<long long> headerWells;
    check(service.listSourceWells(sourceId,headerWells,error) && headerWells==std::vector<long long>{second},
        "header-only source enumerates its confirmed well");
    service.closeProject();
    check(service.openProjectReadOnly(project,error),error);
    WellInfo reopened;
    check(service.readWellInfo(first,reopened,error) && reopened.uwi=="001-X",error);
    check(reopened.headerDetails && reopened.headerDetails->longitude==110.25 && reopened.headerDetails->projectedX==503201.5
          && reopened.headerDetails->kellyBushingElevation==0 && std::isnan(reopened.headerDetails->surfaceElevation)
          && reopened.headerDetails->spudDate=="2025-02-11" && reopened.headerDetails->declaredCrs=="local datum"
          && reopened.fieldName=="A field" && std::isnan(reopened.totalDrilledDepth),"well header values retain nulls, zero and both coordinate pairs");
    DepthInfo depthInfo;double drilled=Missing;
    check(service.readWellboreDepthInfo({first,"lateral"},depthInfo,drilled,error) && depthInfo.depthUnit=="m" && drilled==311.5,error);
    check(service.readWellboreDepthInfo({first,"main"},depthInfo,drilled,error) && std::isnan(drilled),"lateral drilled MD stays on its bore");
    std::optional<long long> matched;
    check(service.findWellByUwi("002-X",matched,error) && matched==second,error);
    std::vector<WellboreObjectRef> rows;
    auto get=[&](long long well,const char* key) {
        check(service.listWellboreObjects({well,key},WellboreObjectKind::IntervalTrack,0,20,rows,error),error);
    };
    get(first,"lateral");
    check(rows.size()==2 && rows.front().sourceId==published,"first lateral only contains its own two tracks");
    get(first,"main");
    check(rows.size()==1 && rows.front().sourceId==splitSource,"main omits unknown legacy owner");
    std::vector<IntervalRecord> intervals;
    check(service.readIntervals(rows.front().id,Missing,Missing,intervals,error) && intervals.size()==1
          && intervals.front().value.topDepth==303,"main retains its independent value");
    get(second,"lateral");
    check(rows.size()==1 && rows[0].sourceId==published,"second lateral ownership survives reopening");
    check(service.readIntervals(rows.front().id,Missing,Missing,intervals,error) && intervals.size()==1
          && intervals.front().value.topDepth==202,"second lateral retains its independent value");
    get(second,"main"); check(rows.empty(),"other main unaffected");
    check(service.listWellboreObjects({first,"lateral"},WellboreObjectKind::WellObject,0,32,rows,error),error);
    int checked=0;
    for(const auto& row:rows){
        if(row.sourceId!=published)continue;
        if(row.kind=="trajectories"){
            TrajectorySurvey survey;
            check(service.readTrajectory(row.id,survey,error) && survey.surveyPoints.size()==1,error);
            const auto& p=survey.surveyPoints.front();
            check(p.eastOffset==0 && p.northOffset==-7 && p.verticalDepth==9.5 && p.projectedY==800.5 && p.horizontalBranch=="001","trajectory fields");
        }else if(row.kind=="time_depth"){
            TimeDepthTable relations;
            check(service.readTimeDepth(row.id,relations,error) && relations.depthTimePairs.size()==1,error);
            const auto& p=relations.depthTimePairs.front();
            check(p.depthValue==10 && p.verticalDepth==9.5 && p.z==-2.5 && p.timeValue==20,"MD, TVD and Z stay independent");
        }else if(row.kind=="facies_evidence"){
            FaciesEvidence evidence;
            check(service.readFaciesEvidence(row.id,evidence,error) && evidence.evidenceCode=="0004"
                  && evidence.evidenceDescription=="钟形" && evidence.topMeasuredDepth==0 && evidence.interpretationMethod=="reviewed"
                  && evidence.inputSha256==std::vector<std::string>{sha},"facies evidence readback");
        }else continue;
        ++checked;
    }
    check(checked==3,"all projected well object kinds published exactly once");
    std::vector<SeismicInterpretationInfo> geometries;
    std::vector<SeismicInterpretationPoint> picks;
    check(service.listSourceSeismicInterpretations(published,0,10,geometries,error) && geometries.size()==3,error);
    check(geometries[0].pointCount==2 && geometries[0].description.verticalUnit=="ms","2D header");
    check(service.readSeismicInterpretationPoints(geometries[0].id,1,1,picks,error) && picks.size()==1
        && picks[0].lineName=="L1" && picks[0].cdp=="002" && picks[0].zTime==0 && std::isnan(picks[0].zDepth),"2D negative and zero times have distinct positions");
    check(service.readSeismicInterpretationPoints(geometries[1].id,0,1,picks,error) && picks.size()==1
        && picks[0].inlineLabel=="001" && picks[0].crosslineLabel=="008" && picks[0].zDepth==0 && std::isnan(picks[0].zTime),"3D depth pick preserves zero and leading zeroes");
    check(geometries[2].description.dimension==SeismicDimension::Unknown && service.readSeismicInterpretationPoints(geometries[2].id,0,1,picks,error)
        && picks.size()==1 && picks[0].x==-20 && std::isnan(picks[0].y),"unclassified fault boundary stays unclassified");
    service.closeProject();
    check(service.openProject(project,error),error);
    check(service.findWellByUwi("001-X",matched,error) && matched==first,error);
    check(!service.createWell(head,sourceId,error),"name-only explicit create keeps its original collision rule");
    parsed.wells={layer(900)};
    check(!service.importPreparedFile(utf8(path),"ambiguous",utf8(path),sha,parsed,sourceId,error) && sourceId==0,
          "ordinary import must never pick the first same-name well");
    WellInfo next;next.wellName="revisioned";
    long long revisioned=0;check(service.createWell(next,revisioned,error),error);
    ParsedFile headerRevision;headerRevision.status="parsed";headerRevision.kind="well_head";
    auto& report=headerRevision.wells.emplace_back().wellInfo;
    report.wellName=next.wellName;report.wellType="S";report.totalDrilledDepth=125;
    report.headerDetails.emplace().surfaceElevation=8.25;
    const auto sendHeader=[&](const char* key,long long& id){
        return service.importBoundPreparedFile(utf8(path),key,utf8(path),sha,headerRevision,{{revisioned,"main"}},id,error);
    };
    long long one=0,two=0,replacement=0;
    check(sendHeader("head-1",one)&&sendHeader("same-observation",two),error);
    check(service.deleteData("source",one,error),error);
    report.wellType="H";report.totalDrilledDepth=124;report.headerDetails->surfaceElevation=9;
    check(!sendHeader("disputed",replacement) && replacement==0,"another live source prevents a field overwrite");
    check(service.deleteData("source",two,error)&&sendHeader("head-2",replacement),error);
    WellInfo verified;
    check(service.readWellInfo(revisioned,verified,error,false) && verified.headerDetails && verified.headerDetails->surfaceElevation==9
          && verified.wellType=="H" && verified.totalDrilledDepth==124,"superseded source-only well fields follow their revision");
    verified.headerDetails->surfaceElevation=8.25;
    check(service.saveWellInfo(revisioned,verified,error)&&service.deleteData("source",replacement,error),error);
    check(!sendHeader("manual-conflict",replacement) && replacement==0,"manually restored historical value remains protected");
    check(service.readWellInfo(revisioned,verified,error,false) && verified.headerDetails->surfaceElevation==8.25,
          "refused update leaves the manual value intact");
    verified.headerDetails->plannedVerticalDepthUnit="m";
    verified.headerDetails->plannedVerticalDepth=657.251;
    check(!service.saveWellInfo(revisioned,verified,error) && error.find("A01 row 23")!=std::string::npos,
          "over-precision metric planned depth must be refused");
    verified.headerDetails->plannedVerticalDepth=657.25;
    check(service.saveWellInfo(revisioned,verified,error),error);
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try { runContract(); confirmWholeLasOwner(); publishToExplicitBores(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    return 0;
}
