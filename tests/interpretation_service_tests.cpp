#include "paleo_data/service.h"
#include "store/interpretation_store.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QJsonObject>
#include <QJsonArray>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <limits>

using namespace paleo::data;
static std::string u(const QString& s){return s.toUtf8().toStdString();}
static void require(bool ok,const std::string& what){if(!ok)throw std::runtime_error(what);}
static void file(const QString& path,const QByteArray& value){QFile f(path);require(f.open(QIODevice::WriteOnly),"fixture open");require(f.write(value)==value.size(),"fixture write");}
static void sql(const QString& dbPath,const QStringList& commands){
    const auto connection=QStringLiteral("interpretation-test-sql");
    {auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(dbPath);require(db.open(),"test connection");QSqlQuery query(db);for(const auto& command:commands)require(query.exec(command),u(query.lastError().text()));query.finish();db.close();}QSqlDatabase::removeDatabase(connection);
}
static QVariant queryValue(const QString& dbPath,const QString& statement,const QVariantList& args={}){
    const QString connection="interpretation-query-test";QVariant value;
    {auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(dbPath);require(db.open(),"query connection");QSqlQuery query(db);require(query.prepare(statement),u(query.lastError().text()));for(const auto& arg:args)query.addBindValue(arg);require(query.exec(),u(query.lastError().text()));if(query.next())value=query.value(0);query.finish();db.close();}QSqlDatabase::removeDatabase(connection);return value;
}
static QJsonObject timeDepthReference(const CorrelationInputSnapshot& snapshot){
    for(const auto& value:QJsonDocument::fromJson(QByteArray::fromStdString(snapshot.wells.at(0).sourceRefsJson)).array()){
        const auto reference=value.toObject();if(reference.value("kind").toString()=="time_depth")return reference;
        require(!reference.contains("businessConventionEvidence"),"Preferred TD evidence cannot attach to another source kind");
    }return {};
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);try{
    QTemporaryDir temp;require(temp.isValid(),"temp");const auto project=temp.path()+"/project",db=project+"/data.sqlite";DataService service;std::string error;
    require(service.createProject(u(project),"Synthetic correlation",error),error);
    const auto las=temp.path()+"/TEST-1.las";file(las,"~Version\nVERS. 2.0\nWRAP. NO\n~Well\nWELL. TEST-1\nNULL. -999.25\n~Curve\nDEPT.M\nGR.API\n~Ascii\n100 5\n101 6\n102 -999.25\n103 8\n");ImportReport report;require(service.importFile(u(las),{},report,error),error);
    std::vector<WellSummary> wells;require(service.listWells(wells,error)&&wells.size()==1,"well fixture");const auto wellId=wells.front().id;std::vector<DataEntry> curves;require(service.listData("curves",wellId,curves,error)&&curves.size()==1,"curve fixture");const auto curveId=curves.front().id;
    require(service.updateCurveValue(curveId,1,11.123456789012345,error),error);
    // Upgrade a synthetic legacy database, preserving imported IDs and manual edits.
    service.closeProject();sql(db,{"DROP TABLE interpretation_commits","DROP TABLE interpretation_revisions","DROP TABLE interpretations","DROP TABLE interpretation_templates","DROP TABLE interpretation_clusterings","DROP TABLE correlation_input_snapshots","DELETE FROM ds_meta WHERE key IN ('interpretation_schema','project_uuid')"});
    require(service.openProject(u(project),error),error);CurveSlice slice;require(service.readCurveSlice(curveId,Missing,Missing,true,slice,error)&&slice.values[1]==11.123456789012345,"migration preserves edited double");
    CorrelationInputRequest request;CorrelationWellSelection selection;selection.wellId=wellId;selection.curveId=curveId;selection.confirmedVertical=true;request.wells.push_back(selection);
    CorrelationInputSnapshot snapshot;require(service.captureCorrelationInputs(request,snapshot,error),error);require(!snapshot.projectId.empty()&&!snapshot.fingerprint.empty(),"snapshot identity");
    require(snapshot.wells[0].rawLogValues[1]==6&&snapshot.wells[0].log.values[1]==11.123456789012345&&snapshot.wells[0].sourceQuality[1]==4&&snapshot.wells[0].log.quality[1]==0,"manual source flag remains usable");
    require(snapshot.wells[0].rawLogValues[2]==-999.25&&std::isnan(snapshot.wells[0].log.values[2])&&snapshot.wells[0].log.quality[2]==1,"finite null sentinel normalized, raw retained");
    CorrelationInputSnapshot cancelled;require(!service.captureCorrelationInputs(request,cancelled,error,[]{return true;})&&cancelled.id.empty(),"cancel clears output");
    auto rawRequest=request;rawRequest.wells[0].processed=false;CorrelationInputSnapshot raw;require(service.captureCorrelationInputs(rawRequest,raw,error),error);require(raw.fingerprint!=snapshot.fingerprint&&raw.wells[0].log.values[1]==6&&std::isnan(raw.wells[0].log.values[2]),"raw/processed snapshot distinction");
    // Region extraction returns actual local points and never loads a whole regional surface.
    WellInfo info;require(service.readWellInfo(wellId,info,error),error);info.wellheadX=10;info.wellheadY=20;info.coordinateSystem="EPSG:32650";info.coordinateUnit="m";require(service.saveWellInfo(wellId,info,error),error);
    const auto horizonFile=temp.path()+"/T70.dat";file(horizonFile,"INLINE : 1 XLINE : 1 10 20 100\nINLINE : 1 XLINE : 2 10.5 20.5 101\nINLINE : 2 XLINE : 1 10000 20000 300\n");require(service.importFile(u(horizonFile),{},report,error),error);
    std::vector<DataEntry> horizonEntries;require(service.listData("horizons",0,horizonEntries,error)&&horizonEntries.size()==1,"horizon fixture");SeismicHorizon region;require(service.readHorizonRegion(horizonEntries[0].id,9,19,11,21,10,region,error)&&region.points.size()==2,"spatial region preserves local points only");require(!service.readHorizonRegion(horizonEntries[0].id,9,19,11,21,1,region,error)&&region.points.empty(),"region budget fails without decimation");
    auto regionRequest=request;regionRequest.surfaceSearchRadius=1;regionRequest.horizons.push_back({horizonEntries[0].id,"T70"});CorrelationInputSnapshot regional;require(service.captureCorrelationInputs(regionRequest,regional,error)&&regional.horizons[0].surface.points.size()==2&&!regional.horizons[0].supportRegionsJson.empty(),"snapshot captures bounded support and provenance");
    const auto tdFile=temp.path()+"/synthetic-checkshots.txt";file(tdFile,"# Petrel checkshots format\n# Unit in depth: m\n# Unit in time: ms\n# Unit in X and Y direction: m\n# Coordinate reference system X, Y: EPSG:32650\nVERSION 1\nBEGIN HEADER\nX\nY\nZ\nTWT picked\nMD\nWell\nEND HEADER\n10 20 100 200 100 \"TEST-1\"\n10 20 103 206 103 \"TEST-1\"\n");require(service.importFile(u(tdFile),{},report,error),error);std::vector<DataEntry> relations;require(service.listData("time_depth",wellId,relations,error)&&relations.size()==1,"positioned TD fixture");auto xyzRequest=request;xyzRequest.wells[0].timeDepthId=relations[0].id;xyzRequest.wells[0].confirmedVertical=false;CorrelationInputSnapshot xyz;require(service.captureCorrelationInputs(xyzRequest,xyz,error),error);require(std::none_of(xyz.wells[0].warnings.begin(),xyz.wells[0].warnings.end(),[](const auto& warning){return warning.find("直井")!=std::string::npos;}),"known TD XY-MD positions must not demand a vertical-well assumption");
    // Business evidence belongs to exactly one selected resource and must stay
    // distinct from its unknown source conventions and unchanged sample arrays.
    const auto preferredFile=temp.path()+"/preferred-checkshots.checkshots";
    const QByteArray preferredBytes="# Petrel checkshots format\n# Unit in depth: m\n# Unit in X and Y direction: m\nBEGIN HEADER\nX\nY\nZ\nTWT picked\nMD\nWell\nEND HEADER\n10 20 100 -210 100 \"TEST-1\"\n10 20 103 -216 103 \"TEST-1\"\n";
    file(preferredFile,preferredBytes);require(service.importFile(u(preferredFile),{},report,error),error);require(service.listData("time_depth",wellId,relations,error)&&relations.size()==2,"Alternative TD fixture");long long preferredId=0;for(const auto& relation:relations)if(relation.id!=xyzRequest.wells[0].timeDepthId)preferredId=relation.id;require(preferredId>0,"Alternative TD identity");
    auto preferredRequest=xyzRequest;preferredRequest.wells[0].timeDepthId=preferredId;CorrelationInputSnapshot noEvidence;require(service.captureCorrelationInputs(preferredRequest,noEvidence,error),error);require(!timeDepthReference(noEvidence).contains("businessConventionEvidence"),"No preference means no invented business evidence");
    const auto preferredPayload=queryValue(db,"SELECT payload FROM well_objects WHERE id=?",{preferredId}).toString();
    QJsonObject preferenceEvidence{{"coordinateSystem","EPSG:32650"},{"coordinateUnit","m"},{"timeUnit","ms"},{"reviewRequired",true},{"sourceMetadata",QJsonObject{{"source_crs_companions",QJsonArray{"synthetic.crsmeta.xml"}}}},{"independentVerification",QJsonObject{{"canonical_candidate_sha256_matches",true},{"checkshots_csv_exact_5columns_with_recorded_sign",true},{"companion_authorities",QJsonArray{"EPSG,32650"}}}},{"importer",QJsonObject{{"wellId",QString::number(wellId)},{"timeDepthId",QString::number(preferredId)},{"checkshotsSha256",QString(64,'a')}}}};
    const auto evidenceText=[&]{return QJsonDocument(preferenceEvidence).toJson(QJsonDocument::Compact).toStdString();};require(service.saveCorrelationTimeDepthPreferences({{wellId,preferredId,evidenceText()}},error),error);
    CorrelationInputSnapshot withEvidence;require(service.captureCorrelationInputs(preferredRequest,withEvidence,error),error);require(timeDepthReference(withEvidence).value("businessConventionEvidence").toObject()==preferenceEvidence,"Exact preferred TD evidence is retained in source refs");require(withEvidence.fingerprint!=noEvidence.fingerprint&&withEvidence.wells[0].inputFingerprint!=noEvidence.wells[0].inputFingerprint,"Business evidence participates in snapshot and well fingerprints");require(withEvidence.wells[0].timeDepth.coordinateSystem.empty()&&withEvidence.wells[0].timeDepth.timeUnit.empty()&&withEvidence.wells[0].timeDepth.depthTimePairs[0].timeValue==-210,"Evidence never confirms unknown source fields or transforms samples");
    CorrelationInputSnapshot differentResource;require(service.captureCorrelationInputs(xyzRequest,differentResource,error),error);require(!timeDepthReference(differentResource).contains("businessConventionEvidence"),"Preference for another resource on the same well cannot leak");
    const auto otherFile=temp.path()+"/other-well.checkshots";QByteArray otherBytes=preferredBytes;otherBytes.replace("TEST-1","TEST-2");file(otherFile,otherBytes);require(service.importFile(u(otherFile),{},report,error),error);std::vector<WellSummary> evidenceWells;require(service.listWells(evidenceWells,error),error);long long otherWell=0;for(const auto& value:evidenceWells)if(value.name=="TEST-2")otherWell=value.id;require(otherWell>0,"Other well for evidence isolation");std::vector<DataEntry> otherRelations;require(service.listData("time_depth",otherWell,otherRelations,error)&&otherRelations.size()==1,"Other well relation");require(service.saveCorrelationTimeDepthPreferences({{otherWell,otherRelations[0].id,"{\"source\":\"another synthetic well\"}"}},error),error);CorrelationInputSnapshot differentWell;require(service.captureCorrelationInputs(preferredRequest,differentWell,error),error);require(!timeDepthReference(differentWell).contains("businessConventionEvidence"),"Preference for another well cannot leak");
    preferenceEvidence.insert("revision","synthetic evidence revision");require(service.saveCorrelationTimeDepthPreferences({{wellId,preferredId,evidenceText()}},error),error);CorrelationInputSnapshot revisedEvidence;require(service.captureCorrelationInputs(preferredRequest,revisedEvidence,error)&&revisedEvidence.fingerprint!=withEvidence.fingerprint,"Changing preference evidence changes input identity");CorrelationInputSnapshot historicalEvidence;require(service.readCorrelationSnapshot(withEvidence.id,historicalEvidence,error),error);require(timeDepthReference(historicalEvidence)==timeDepthReference(withEvidence)&&!timeDepthReference(historicalEvidence).value("businessConventionEvidence").toObject().contains("revision"),"Saved evidence remains immutable after preference revision");require(queryValue(db,"SELECT payload FROM well_objects WHERE id=?",{preferredId}).toString()==preferredPayload,"Capture cannot alter TD source metadata or arrays");{QFile source(preferredFile);require(source.open(QIODevice::ReadOnly)&&source.readAll()==preferredBytes,"Capture cannot alter source bytes");}
    {
        ResultImpactReport hits;
        const auto key=std::to_string(wellId)+"/"+std::to_string(preferredId);
        require(service.queryResultImpact({"time-depth-preference-evidence",key,{}},hits,error),error);
        auto usesEvidence=[&](const CorrelationInputSnapshot& captured){
            return std::any_of(hits.affected.begin(),hits.affected.end(),[&](const auto& hit){
                return hit.distance==1 && hit.result==ResultVersionRef{"correlation-snapshot",captured.id,captured.fingerprint};
            });
        };
        require(usesEvidence(withEvidence) && usesEvidence(noEvidence),"adding or changing evidence affects snapshots selecting this relation");
        require(!usesEvidence(differentResource) && !usesEvidence(snapshot),"other resource and curve-only snapshots remain independent");
    }
    InterpretationDocument doc;doc.name="Enping test";doc.projectId=snapshot.projectId;doc.snapshot=snapshot;doc.author="tester";doc.viewStateJson="{\"flatten\":\"T70\"}";
    WellInterpretation well;well.wellId=wellId;well.name="TEST-1";well.input=snapshot.wells.front();
    well.input.timeDepth.timeSign="negated";well.input.timeDepth.relationName="complete-numeric-contract";well.input.timeDepth.timeType="TWT";well.input.timeDepth.timeUnit="ms";well.input.timeDepth.coordinateSystem="TEST";well.input.timeDepth.coordinateUnit="m";well.input.timeDepth.positionDepthInfo.depthType="TVDSS";TimeDepthPoint td;td.depthValue=100;td.timeValue=-50;td.x=123;td.y=456;td.z=-97;well.input.timeDepth.depthTimePairs.push_back(td);well.input.surveyDepthInfo.mdReference="KB";
    GeologicalInterval manual;manual.intervalName="Manual cycle";manual.topDepth=100;manual.bottomDepth=103;manual.properties.push_back({"direction","",-1,"descending"});well.input.manualTrack.trackName="manual";well.input.manualTrack.intervals.push_back(manual);well.input.formationTrack.trackName="formations";manual.intervalName="恩平组三段";well.input.formationTrack.intervals.push_back(manual);well.input.manualLevel3Track.trackName="三级旋回";well.input.manualLevel3Track.intervals.push_back(manual);well.input.logTvdValues={90,91,Missing,93};well.input.logTvdssValues={80,81,Missing,83};
    InterpretationSeries series;series.id="pace-1";series.name="PACE";series.kind="PACE";series.axis={100,101,102,103};series.values={1.2345678901234567,Missing,-2.5,8};series.quality={0,1,4,0};series.parametersJson="{\"ar\":24}";series.inputFingerprint=snapshot.fingerprint;series.status="stale";well.series.push_back(series);
    for(int i=0;i<3;++i){InterpretationBoundary b;b.id="b"+std::to_string(i);b.name=b.id;b.md=100+1.5*i;b.originalMd=b.md;b.locked=i==1;b.evidenceJson="{\"manual\":true}";well.boundaries.push_back(b);}
    InterpretationCycle c;c.id="c1";c.segmentId="E3";c.topBoundaryId="b0";c.bottomBoundaryId="b1";c.direction=1;well.cycles.push_back(c);c.id="c2";c.topBoundaryId="b1";c.bottomBoundaryId="b2";c.direction=-1;well.cycles.push_back(c);doc.wells.push_back(well);
    InterpretationEdit edit;edit.id="edit-1";edit.targetId="b1";edit.action="move";edit.beforeJson="{\"md\":101}";edit.afterJson="{\"md\":101.5}";edit.author="tester";doc.edits.push_back(edit);
    InterpretationRun run;run.id="run-1";run.kind="PACE";run.inputFingerprint=snapshot.fingerprint;run.snapshotId=snapshot.id;doc.runs.push_back(run);
    InterpretationTemplate templ;templ.id="template";templ.version="1";templ.name="standard";templ.referenceWellId=wellId;templ.sourceReconciliationJson="{\"tolerance\":0.5,\"originalDepth\":100.25}";InterpretationTemplateSegment segment;segment.segmentId="E3";segment.boundaryFractions={0,0.5,1};segment.directions={1,-1};segment.parentGroups={0,0};segment.parentDirections={-1,-1};segment.sequenceIdentities={"A","B"};templ.segments.push_back(segment);doc.templates.push_back(templ);doc.activeTemplateId=templ.id;
    InterpretationClustering cluster;cluster.id="cluster";cluster.version="1";cluster.name="group";cluster.members.push_back({wellId,2,true});doc.clusterings.push_back(cluster);doc.activeClusteringId=cluster.id;
    InterpretationCommitResult committed;InterpretationCommitOptions options;options.idempotencyKey="save-1";require(service.commitInterpretation(doc,options,committed,error),error);require(!committed.revision.empty()&&!committed.reused,"initial commit");
    {
        DataService reader;
        require(reader.openProjectReadOnly(u(project),error),error);
        ResultImpactReport impact;
        require(reader.queryResultImpact({"curve",std::to_string(snapshot.wells.front().curveId),{}},impact,error),error);
        const auto reached=std::find_if(impact.affected.begin(),impact.affected.end(),[&](const auto& hit){
            return hit.result==ResultVersionRef{"interpretation",committed.interpretationId,committed.revision};
        });
        require(reached!=impact.affected.end() && reached->distance==2,"curve -> captured snapshot -> interpretation after reopen");
    }
    InterpretationCommitResult duplicate;require(service.commitInterpretation(doc,options,duplicate,error)&&duplicate.reused&&duplicate.revision==committed.revision,"idempotent retry");auto altered=doc;altered.name="changed";require(!service.commitInterpretation(altered,options,duplicate,error),"same key different payload rejected");
    InterpretationDocument restored;require(service.readInterpretationRevision(committed.interpretationId,"",restored,error),error);require(restored.wells[0].series[0].values[0]==series.values[0]&&std::isnan(restored.wells[0].series[0].values[1])&&restored.wells[0].series[0].quality==series.quality,"numeric and NaN round trip");
    require(restored.wells[0].input.timeDepth.depthTimePairs[0].z==-97&&restored.wells[0].input.timeDepth.coordinateSystem=="TEST"&&restored.wells[0].input.surveyDepthInfo.mdReference=="KB","geometry context round trip");
    require(restored.wells[0].input.timeDepth.timeSign=="negated"&&restored.wells[0].input.timeDepth.depthTimePairs[0].timeValue==-50,"snapshot retains sign provenance without transforming already delivered samples");
    require(restored.wells[0].input.manualTrack.intervals[0].properties[0].numericValue==-1&&restored.templates[0].segments[0].parentDirections[0]==-1&&restored.wells[0].input.formationTrack.intervals[0].intervalName=="恩平组三段","manual attributes, formation track and explicit parent direction");
    require(restored.wells[0].input.manualLevel3Track.trackName=="三级旋回"&&restored.wells[0].input.logTvdValues[1]==91&&std::isnan(restored.wells[0].input.logTvdssValues[2]),"separate L3 and original TVD/TVDSS axes");
    require(restored.wells[0].series[0].status=="stale"&&restored.templates[0].sourceReconciliationJson==templ.sourceReconciliationJson,"stale status and explicit reconciliation preserved");
    require(restored.wells[0].cycles[0].bottomBoundaryId==restored.wells[0].cycles[1].topBoundaryId&&restored.wells[0].boundaries[1].locked&&restored.edits[0].afterJson==edit.afterJson,"shared identity and edits");
    std::vector<InterpretationTemplate> templates;std::vector<InterpretationClustering> clusters;require(service.listReferenceTemplates(templates,error)&&templates.size()==1,"template published atomically");require(service.listClusterings(clusters,error)&&clusters.size()==1,"cluster published atomically");
    auto changedTemplate=templ;changedTemplate.name="forbidden overwrite";require(!service.saveReferenceTemplate(changedTemplate,error),"template immutable");changedTemplate.version="2";require(service.saveReferenceTemplate(changedTemplate,error),error);
    // Two different callers with the same base may not overwrite each other.
    auto second=restored;second.wells[0].boundaries[1].md=101.75;second.edits[0].afterJson="{\"md\":101.75}";InterpretationCommitOptions secondOptions{committed.revision,"save-2"};InterpretationCommitResult secondResult;require(service.commitInterpretation(second,secondOptions,secondResult,error),error);
    DataService competing;require(competing.openProject(u(project),error),error);InterpretationCommitResult conflict;require(!competing.commitInterpretation(restored,{committed.revision,"stale"},conflict,error),"stale writer rejected");competing.closeProject();
    // A database failure after a template insertion must roll back the whole publication.
    const auto beforeFailedResources=queryValue(db,"SELECT count(*) FROM interpretation_payloads").toLongLong();sql(db,{"CREATE TRIGGER test_fail_revision BEFORE INSERT ON interpretation_revisions BEGIN SELECT RAISE(ABORT,'injected'); END"});auto failed=second;failed.templates[0].id="rollback-only";failed.activeTemplateId="rollback-only";failed.wells[0].series[0].values[0]=99.87654321;require(!service.commitInterpretation(failed,{secondResult.revision,"will-fail"},conflict,error),"injected transaction failure");require(queryValue(db,"SELECT count(*) FROM interpretation_payloads").toLongLong()==beforeFailedResources,"failed revision must roll back newly inserted numeric resource");
    InterpretationTemplate missing;require(!service.readReferenceTemplate("rollback-only","1",missing,error),"failed transaction rolled back template");sql(db,{"DROP TRIGGER test_fail_revision"});
    require(service.readInterpretationRevision(committed.interpretationId,"",restored,error)&&restored.revision==secondResult.revision,"failure preserved head");
    auto bad=restored;bad.wells[0].cycles[1].topBoundaryId="missing";require(!service.commitInterpretation(bad,{secondResult.revision,"bad-link"},conflict,error),"dangling boundary rejected");
    bad=restored;bad.wells[0].series[0].values[0]=std::numeric_limits<double>::infinity();require(!service.commitInterpretation(bad,{secondResult.revision,"bad-number"},conflict,error),"infinite result rejected");
    std::vector<InterpretationRevisionSummary> revisions;require(service.listInterpretationRevisions(committed.interpretationId,revisions,error)&&revisions.size()==2,"only successful revisions visible");
    // The original source can disappear while saved snapshots remain independently readable.
    require(service.deleteData("source",curves.front().sourceId,error),error);require(service.readCorrelationSnapshot(snapshot.id,cancelled,error)&&cancelled.wells[0].log.values[1]==11.123456789012345,"historical snapshot outlives source rows");
    service.closeProject();require(service.openProject(u(project),error),error);require(service.readInterpretationRevision(committed.interpretationId,committed.revision,restored,error)&&restored.wells[0].boundaries[1].md==101.5,"old revision immutable after reopen");require(service.readInterpretationRevision(committed.interpretationId,"",restored,error)&&restored.wells[0].boundaries[1].md==101.75,"head restored after reopen");
    // Numeric arrays are immutable resources; manual revisions retain only
    // lightweight refs. Source input is referenced directly from the snapshot.
    auto compact=restored;compact.id="deduplicated";compact.revision.clear();compact.parentRevision.clear();compact.wells[0].input=compact.snapshot.wells[0];
    InterpretationCommitResult compact0,compact1,compact2;require(service.commitInterpretation(compact,{"","compact-0"},compact0,error),error);
    const auto payloadCount=queryValue(db,"SELECT count(*) FROM interpretation_payloads").toLongLong();const auto payloadBytes=queryValue(db,"SELECT sum(length(payload)) FROM interpretation_payloads").toLongLong();
    auto manifest=QJsonDocument::fromJson(queryValue(db,"SELECT payload FROM interpretation_revisions WHERE revision=?",{QString::fromStdString(compact0.revision)}).toByteArray()).object();
    auto savedWell=manifest["wells"].toArray()[0].toObject();auto savedSeries=savedWell["series"].toArray()[0].toObject();
    require(manifest["schema"].toInt()==2&&!manifest.contains("snapshot")&&manifest["snapshotRef"].isObject(),"revision must reference immutable input snapshot");
    require(!savedWell.contains("input")&&savedWell["inputRef"].toObject().contains("snapshotWellId")&&!savedWell["inputRef"].toObject().contains("patchRef"),"unmodified well input must not be copied");
    require(!savedSeries.contains("axis")&&!savedSeries.contains("values")&&!savedSeries.contains("quality")&&savedSeries["dataRef"].isString(),"revision must contain a numeric resource ref");
    compact.wells[0].boundaries[1].md=101.8;compact.wells[0].series[0].status="current";require(service.commitInterpretation(compact,{compact0.revision,"compact-1"},compact1,error),error);
    compact.wells[0].boundaries[1].md=101.9;compact.wells[0].series[0].status="stale";require(service.commitInterpretation(compact,{compact1.revision,"compact-2"},compact2,error),error);
    require(queryValue(db,"SELECT count(*) FROM interpretation_payloads").toLongLong()==payloadCount&&queryValue(db,"SELECT sum(length(payload)) FROM interpretation_payloads").toLongLong()==payloadBytes,"two manual saves must not duplicate numeric payloads");
    InterpretationDocument history;require(service.readInterpretationRevision(compact.id,compact0.revision,history,error)&&history.wells[0].boundaries[1].md==101.75,"pre-drag geometry remains immutable");
    require(service.readInterpretationRevision(compact.id,compact1.revision,history,error)&&history.wells[0].series[0].status=="current","derived status belongs to its revision");
    require(service.readInterpretationRevision(compact.id,compact2.revision,history,error)&&history.wells[0].series[0].status=="stale"&&std::isnan(history.wells[0].series[0].values[1]),"resource hydration preserves status and NaN");
    const auto blobHash=savedSeries["dataRef"].toString();const auto originalBlob=queryValue(db,"SELECT payload FROM interpretation_payloads WHERE hash=?",{blobHash}).toByteArray();
    queryValue(db,"UPDATE interpretation_payloads SET payload=? WHERE hash=?",{originalBlob+" ",blobHash});
    require(!service.readInterpretationRevision(compact.id,compact2.revision,history,error)&&history.id.empty(),"content-addressed resource hash failure must reject the whole read");
    queryValue(db,"UPDATE interpretation_payloads SET payload=? WHERE hash=?",{originalBlob,blobHash});
    require(service.readInterpretationRevision(compact.id,compact2.revision,history,error),error);
    // Legacy full-document rows remain readable after the additive v1->v2
    // migration; no old snapshot/array bytes need an in-place rewrite.
    const auto legacyPayload=paleo::data::detail::interpretation::bytes(paleo::data::detail::interpretation::encode(history));
    queryValue(db,"UPDATE interpretation_revisions SET payload=?,digest=? WHERE revision=?",{legacyPayload,paleo::data::detail::interpretation::digest(legacyPayload),QString::fromStdString(history.revision)});
    service.closeProject();sql(db,{"UPDATE ds_meta SET value='1' WHERE key='interpretation_schema'"});require(service.openProject(u(project),error),error);
    require(queryValue(db,"SELECT value FROM ds_meta WHERE key='interpretation_schema'").toString()=="2","legacy store receives additive resource migration");
    require(service.readInterpretationRevision(compact.id,compact2.revision,history,error)&&history.wells[0].boundaries[1].md==101.9&&std::isnan(history.wells[0].series[0].values[1]),"legacy full document still reads after migration");
    service.closeProject();sql(db,{"UPDATE ds_meta SET value='999' WHERE key='interpretation_schema'"});require(!service.openProject(u(project),error),"future schema refused");std::vector<InterpretationSummary> summaries;require(!service.listInterpretations(summaries,error),"failed open cannot write/read unsupported store");
    std::cout<<"interpretation service tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
