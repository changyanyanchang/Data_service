// 相邻解释界面的完整层段及其历史兼容性。
#include "paleo_data/service.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace paleo::data;
namespace fw = paleo::data::framework;
static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; std::cerr << "FAIL " << __LINE__ << ": " #cond "\n"; } } while (0)
static bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

static StratigraphicScheme synthetic()
{
    StratigraphicScheme s;
    s.id = "scheme-a"; s.name = "合成方案";
    for (auto [name, order] : {std::pair{"T71", 2}, {"T70", 1}, {"T72", 3}}) { // 输入乱序：顺序只由 order 决定
        StratigraphicBoundary b; b.name = name; b.order = order; b.kind = "horizon"; s.boundaries.push_back(b);
    }
    fw::deriveUnits(s);
    // 两口井 T70/T71/T72 深度不同
    const auto& i1 = s.intervals.at(0).id; const auto& i2 = s.intervals.at(1).id;
    s.wellOccurrences.push_back({1, i1, "MD", "m", 1000, 1100});
    s.wellOccurrences.push_back({1, i2, "MD", "m", 1100, 1180});
    s.wellOccurrences.push_back({2, i1, "MD", "m", 1250, 1290});
    WellIntervalOccurrence np{2, i2, "MD", "m", 1290, Missing}; np.status = "not_penetrated";
    s.wellOccurrences.push_back(np);
    return s;
}

static void pureModel()
{
    auto s = synthetic();
    CHECK(fw::schemeDisplayName("地震层序地层方案（四等分小层）") == "地震层序地层方案");
    CHECK(fw::schemeDisplayName(s.name) == s.name);
    CHECK(s.boundaries.size() == 3);
    CHECK(s.intervals.size() == 2);       // 三个界面 ≠ 三个单元
    CHECK(s.subIntervals.empty() && s.divisions.empty() && fw::validate(s).empty());
    const auto id=s.intervals.front().id;
    CHECK(fw::displayName(s,id)=="T70–T71");
    auto again=s;fw::deriveUnits(again);CHECK(again.intervals.front().id==id);
    const auto first=fw::wellIntervalRange(s,1,id),second=fw::wellIntervalRange(s,2,id);
    CHECK(first.resolved&&!first.provisional&&first.index==0&&near(first.top,1000)&&near(first.bottom,1100));
    CHECK(second.resolved&&near(second.top,1250)&&near(second.bottom,1290));
    CHECK(!fw::wellIntervalRange(s,2,s.intervals[1].id).resolved);
    // 倒置、重叠、尖灭
    auto bad = s; bad.wellOccurrences[0].top = 1200;
    CHECK(fw::hasErrors(fw::validate(bad)));
    auto ov = s; ov.wellOccurrences[1].top = 1090;
    bool overlap = false; for (auto& i : fw::validate(ov)) overlap |= i.code == "overlap"; CHECK(overlap);
    auto pinch = s; pinch.wellOccurrences[2].bottom = 1250; pinch.wellOccurrences[2].status = "pinched_out";
    CHECK(!fw::hasErrors(fw::validate(pinch)));
    CHECK(!fw::wellIntervalRange(pinch, 2, id).resolved);
    auto gap = s; gap.wellOccurrences[1].top = 1105;
    bool g = false; for (auto& i : fw::validate(gap)) g |= i.code == "gap"; CHECK(g);
    gap.wellOccurrences[1].status = "faulted"; g = false; for (auto& i : fw::validate(gap)) g |= i.code == "gap"; CHECK(!g);
    // 顺序冲突 / 同名
    auto dup = synthetic(); dup.boundaries[0].order = 1; CHECK(fw::hasErrors(fw::validate(dup)));
    CHECK(fw::resolveLegacyLabel(s,"T70-T71/S2").status=="legacy_unresolved");
    CHECK(!fw::resolveInterval(s,"T70-T71/S2"));
    CHECK(fw::resolveLegacyLabel(s,"T70-T72").status=="legacy_unresolved");
    CHECK(fw::resolveLegacyLabel(s,"D61").status=="legacy_unresolved");

}

static void seismicMask()
{
    SubIntervalDivision d;
    // 4 道：正常、倾斜、缺失顶、倒置；时间轴 0..196 ms，dt 4
    std::vector<double> top{100, 60, NAN, 150}, bottom{140, 180, 140, 120};
    const auto mask=fw::seismicMask(top,bottom,0,4,50,d,0);
    CHECK(mask.reviewTraceCount==2 && mask.insideCount==11+31);
    for (std::size_t k=0;k<50;++k) {
        CHECK(mask.values[k]==(4*k>=100&&4*k<=140));
        CHECK(mask.values[50+k]==(4*k>=60&&4*k<=180));
        CHECK(mask.values[100+k]==2&&mask.values[150+k]==2);
    }
    CHECK(fw::seismicMask(top,bottom,0,4,50,d,1).insideCount==0);

}

static void persistence()
{
    QTemporaryDir dir; CHECK(dir.isValid());
    const std::string path = dir.path().toStdString() + "/area";
    std::string err;
    StratigraphicScheme committed; std::vector<FrameworkIssue> issues;
    {
        DataService ds; CHECK(ds.createProject(path, "合成工区", err));
        std::vector<StratigraphicSchemeSummary> none; CHECK(ds.listStratigraphicSchemes(none, err) && none.empty()); // 新/旧工程无方案
        StratigraphicScheme r; CHECK(!ds.readStratigraphicScheme("x", {}, r, err));
        auto bad = synthetic(); bad.wellOccurrences[0].top = 1500;
        CHECK(!ds.commitStratigraphicScheme(bad, {}, committed, issues, err)); // 失败不留半套数据
        CHECK(ds.listStratigraphicSchemes(none, err) && none.empty());
        CHECK(ds.commitStratigraphicScheme(synthetic(), {}, committed, issues, err));
        CHECK(!committed.revision.empty() && committed.subIntervals.empty());
        // 成果登记：单井相、单因素、综合与未解析的历史标签。

        SubIntervalResultBinding b, out;
        b.kind = "well_facies"; b.schemeId = committed.id; b.aggregate=true; b.interval=committed.intervals[0].id; b.wellId = 1; b.assetRef = "asset:wf1";
        CHECK(ds.bindSubIntervalResult(b, out, err) && out.interval == committed.intervals[0].id);
        b.kind = "single_factor"; b.interval=committed.intervals[0].id; b.wellId = 0; CHECK(ds.bindSubIntervalResult(b, out, err));
        b.kind = "map"; b.interval=committed.intervals[1].id; CHECK(ds.bindSubIntervalResult(b, out, err));
        SubIntervalResultBinding agg; agg.kind = "composite"; agg.schemeId = committed.id; agg.interval = committed.intervals[0].id; agg.aggregate = true;
        CHECK(ds.bindSubIntervalResult(agg, out, err));
        SubIntervalResultBinding legacy; legacy.kind = "map"; legacy.schemeId = committed.id; legacy.legacyLabel = "T70";
        CHECK(ds.bindSubIntervalResult(legacy, out, err) && out.status == "legacy_unresolved");
        SubIntervalResultBinding none2; none2.kind = "map"; none2.schemeId = committed.id;
        CHECK(!ds.bindSubIntervalResult(none2, out, err)); // 新任务必须选有效层段
        none2.subInterval.value = "T70"; CHECK(!ds.bindSubIntervalResult(none2, out, err)); // 显示名不是身份
    }
    // 关闭重开：身份不丢
    DataService ds; CHECK(ds.openProject(path, err));
    StratigraphicScheme head; CHECK(ds.readStratigraphicScheme(committed.id, {}, head, err));
    CHECK(head.revision == committed.revision);
    CHECK(head.subIntervals.empty() && head.intervals.front().id==committed.intervals.front().id);
    CHECK(near(fw::wellIntervalRange(head,2,head.intervals.front().id).top,1250));
    // 预演影响
    auto edit=head;edit.wellOccurrences[0].top=990;
    std::vector<SubIntervalId> hit; std::vector<SubIntervalResultBinding> hitResults;
    CHECK(ds.previewStratigraphicImpact(edit, hit, hitResults, err) && hit.empty());
    CHECK(hitResults.size()==3); // Well, factor and composite use this interval.
    // 版本冲突
    StratigraphicScheme next; std::vector<FrameworkIssue> issues2;
    CHECK(!ds.commitStratigraphicScheme(edit, "stale-revision", next, issues2, err));
    CHECK(ds.commitStratigraphicScheme(edit, head.revision.value, next, issues2, err));
    std::vector<SubIntervalResultBinding> all; CHECK(ds.listSubIntervalResults(head.id, {}, all, err) && all.size() == 5);
    int stale = 0, current = 0, legacyCount = 0;
    for (auto& b : all) { stale += b.status == "stale"; current += b.status == "current"; legacyCount += b.status == "legacy_unresolved"; }
    CHECK(stale == 3 && current == 1 && legacyCount == 1); // 另一层段的成果保持当前。
    // 回退：生成新头，内容等于历史修订，不混用
    StratigraphicScheme restored; CHECK(ds.restoreStratigraphicSchemeRevision(head.id, head.revision.value, next.revision.value, restored, err));
    CHECK(restored.parentRevision == next.revision && near(restored.wellOccurrences[0].top, 1000));
    StratigraphicScheme old; CHECK(ds.readStratigraphicScheme(head.id, next.revision.value, old, err) && near(old.wellOccurrences[0].top, 990));
    std::vector<StratigraphicSchemeRevisionSummary> revs; CHECK(ds.listStratigraphicSchemeRevisions(head.id, revs, err) && revs.size() == 3);
    std::string invalidated;
    for (const auto& b : all) if (b.kind == "single_factor") invalidated = b.id;
    CHECK(!invalidated.empty());
    CHECK(!ds.invalidateSubIntervalResult({}, err));
    CHECK(ds.invalidateSubIntervalResult(invalidated, err));
    CHECK(ds.invalidateSubIntervalResult(invalidated, err)); // idempotent, preserves identity/history
    ds.closeProject();
    // 只读工程：可读不可写
    DataService ro; CHECK(ro.openProjectReadOnly(path, err));
    StratigraphicScheme roHead; CHECK(ro.readStratigraphicScheme(head.id, {}, roHead, err));
    CHECK(!ro.commitStratigraphicScheme(roHead, roHead.revision.value, next, issues2, err));
    SubIntervalResultBinding rb, ro2; rb.kind = "map"; rb.schemeId = head.id; rb.aggregate=true;rb.interval=committed.intervals[0].id;
    CHECK(!ro.bindSubIntervalResult(rb, ro2, err));
    CHECK(!ro.invalidateSubIntervalResult(invalidated, err));
    CHECK(ro.listSubIntervalResults(head.id, {}, all, err) && all.size() == 5);
    bool retained = false;
    for (const auto& b : all) if (b.id == invalidated) retained = b.status == "stale";
    CHECK(retained);
}

static void legacyProjectWithoutFramework()
{
    QTemporaryDir dir; std::string err;
    const std::string path = dir.path().toStdString() + "/old";
    { DataService ds; CHECK(ds.createProject(path, "旧工程", err)); }
    DataService ro; CHECK(ro.openProjectReadOnly(path, err));
    std::vector<StratigraphicSchemeSummary> list; CHECK(ro.listStratigraphicSchemes(list, err) && list.empty());
    std::vector<SubIntervalResultBinding> r; CHECK(ro.listSubIntervalResults("x", {}, r, err) && r.empty());
}

static void consumerScopedInvalidation()
{
    QTemporaryDir dir;std::string error;DataService service;
    CHECK(service.createProject(dir.filePath("consumer-model").toStdString(),"consumer invalidation",error));
    StratigraphicScheme original;std::vector<FrameworkIssue> issues;
    CHECK(service.commitStratigraphicScheme(synthetic(),{},original,issues,error));
    const auto bind=[&](const std::string& id,const std::string& kind,long long well,const StratigraphicScheme& scheme) {
        SubIntervalResultBinding binding,stored;binding.id=id;binding.kind=kind;binding.wellId=well;binding.schemeId=scheme.id;
        binding.schemeRevision=scheme.revision;binding.aggregate=true;binding.interval=scheme.intervals.front().id;binding.assetRef="frozen:"+id;
        CHECK(service.bindSubIntervalResult(binding,stored,error));
    };
    bind("well-1","well_facies",1,original);bind("well-2","well_facies",2,original);
    bind("seismic","seismic_facies",0,original);bind("factor","single_factor",0,original);
    auto other=synthetic();other.id="other-scheme";StratigraphicScheme otherHead;
    CHECK(service.commitStratigraphicScheme(other,{},otherHead,issues,error));bind("other-result","seismic_facies",0,otherHead);
    const auto status=[&](const std::string& scheme,const std::string& id) {
        std::vector<SubIntervalResultBinding> rows;CHECK(service.listSubIntervalResults(scheme,{},rows,error));
        const auto found=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.id==id;});
        CHECK(found!=rows.end());return found==rows.end()?std::string():found->status;
    };
    auto changed=original;
    changed.wellOccurrences.front().top=990;
    StratigraphicScheme wellHead;CHECK(service.commitStratigraphicScheme(changed,original.revision.value,wellHead,issues,error));
    CHECK(status(original.id,"well-1")=="stale"&&status(original.id,"well-2")=="current");
    CHECK(status(original.id,"factor")=="stale"&&status(original.id,"seismic")=="current");
    auto rebound=wellHead;
    for(auto& boundary:rebound.boundaries)if(boundary.id==rebound.intervals.front().top)boundary.seismicHorizonResourceId=987;
    std::vector<SubIntervalId> affected;std::vector<SubIntervalResultBinding> outputs;
    CHECK(service.previewStratigraphicImpact(rebound,affected,outputs,error));
    CHECK(affected.empty()&&outputs.size()==1&&outputs.front().id=="seismic");
    StratigraphicScheme surfaceHead;CHECK(service.commitStratigraphicScheme(rebound,wellHead.revision.value,surfaceHead,issues,error));
    service.closeProject();CHECK(service.openProjectReadOnly(dir.filePath("consumer-model").toStdString(),error));
    CHECK(status(original.id,"seismic")=="stale"&&status(original.id,"well-2")=="current");
    CHECK(status(otherHead.id,"other-result")=="current");

}

static void writeSegyFixture(const QString& path)
{
    auto u16 = [](QByteArray& bytes, int offset, quint16 value) { qToBigEndian(value, bytes.data() + offset); };
    auto u32 = [](QByteArray& bytes, int offset, quint32 value) { qToBigEndian(value, bytes.data() + offset); };
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    QByteArray text(3200, ' ');
    const QByteArray label("C01 SEISMIC HORIZON WINDOW TEST");
    std::memcpy(text.data(), label.constData(), size_t(label.size()));
    file.write(text);
    // 200 samples, dt = 2000 us (2 ms), firstTime = 1000 ms -> 1000..1398 ms
    QByteArray binary(400, '\0');
    u16(binary, 16, 2000);
    u16(binary, 20, 200);
    u16(binary, 24, 5); // IEEE float32
    u16(binary, 300, 0x100);
    u16(binary, 302, 1);
    file.write(binary);
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 2; ++j) {
            QByteArray head(240, '\0');
            u32(head, 0, quint32(i * 2 + j + 1));
            u16(head, 70, 1);
            u16(head, 88, 1);
            u16(head, 108, 1000); // delay time 1000 ms
            u16(head, 114, 200);
            u16(head, 116, 2000);
            u32(head, 180, quint32(500000 + j * 100));
            u32(head, 184, quint32(4000000 + i * 100));
            u32(head, 188, quint32(100 + i * 2));
            u32(head, 192, quint32(200 + j * 2));
            file.write(head);
            QByteArray samples(200 * 4, '\0');
            for (int s = 0; s < 200; ++s) {
                const float amp = float((i + 1) * 100.0 + (j + 1) * 10.0 + s * 0.5);
                quint32 bits = 0;
                std::memcpy(&bits, &amp, 4);
                u32(samples, s * 4, bits);
            }
            file.write(samples);
        }
    }
}

static void seismicStratigraphyAndQueryApis()
{
    QTemporaryDir dir; CHECK(dir.isValid());
    const std::string projPath = dir.path().toStdString() + "/hy_area";
    std::string err;
    DataService ds;
    CHECK(ds.createProject(projPath, "HY井震联合测试工区", err));

    // 1. 准备含 3 个倾斜地震层位 (T70, T72, T80)、带负 TWT 的时深关系、测井曲线 (GR, DT) 与地质分层道 (组/段) 的数据包
    ParsedFile parsed;
    parsed.kind = "synthetic";parsed.status="parsed";
    for (auto [hname, baseTwt] : {std::pair{"T80", 1320.0}, {"T70", 1040.0}, {"T72", 1160.0}}) {
        SeismicHorizon h;
        h.horizonName = hname;
        h.coordinateSystem = "EPSG:32650";
        h.coordinateUnit = "m";
        h.timeUnit = "ms";
        h.timeType = "TWT";
        h.timeReference = "fixture-datum";
        for (int i = 0; i < 2; ++i) {
            for (int j = 0; j < 2; ++j) {
                // 随 (i, j) 倾斜，使每个空间点拥有不同的层位时间与深度范围
                const double dipMs = i * 16.0 + j * 8.0;
                h.points.push_back({100 + i * 2, 200 + j * 2, 500000.0 + j * 100.0, 4000000.0 + i * 100.0, baseTwt + dipMs});
            }
        }
        parsed.horizons.push_back(std::move(h));
    }

    WellDataset well;
    well.wellInfo.wellName = "HZ19-1-1";
    well.wellInfo.wellheadX = 500000.0;
    well.wellInfo.wellheadY = 4000000.0;
    well.wellInfo.coordinateSystem = "EPSG:32650";
    well.wellInfo.coordinateUnit = "m";
    well.defaultDepthInfo.depthType = "MD";
    well.defaultDepthInfo.depthUnit = "m";
    well.defaultDepthInfo.mdReference = "KB";

    // Petrel 风格负值 TWT 时深关系：1000 ms -> 1500 m, 1400 ms -> 2300 m（斜率 2.0 m/ms）
    TimeDepthTable td;
    td.relationName = "HZ19-1-1_TDR";
    td.depthInfo.depthType = "MD";
    td.depthInfo.depthUnit = "m";
    td.depthInfo.mdReference = "KB";
    td.timeUnit = "ms";
    td.timeType = "TWT";
    td.timeReference = "fixture-datum";
    td.timeSign = "negated";
    td.depthTimePairs = {
        {1500.0, -1000.0, 500000.0, 4000000.0, -1500.0},
        {1900.0, -1200.0, 500000.0, 4000000.0, -1900.0},
        {2300.0, -1400.0, 500000.0, 4000000.0, -2300.0}
    };
    well.timeDepthRelations.push_back(std::move(td));

    // 测井曲线组：1500..2200 m，步长 2 m
    LogSet ls;
    ls.logSetName = "常规测井";
    ls.depthInfo.depthType = "MD";
    ls.depthInfo.depthUnit = "m";
    ls.depthInfo.mdReference = "KB";
    ls.samplingAxis.sampleStep = 2.0;
    LogCurve gr{"GR", "API", {}, "自然伽马"}, dt{"DT", "us/ft", {}, "声波时差"};
    for (double d = 1500.0; d <= 2200.0; d += 2.0) {
        ls.samplingAxis.depthValues.push_back(d);
        gr.sampleValues.push_back(40.0 + 0.05 * (d - 1500.0));
        dt.sampleValues.push_back(95.0 - 0.02 * (d - 1500.0));
    }
    ls.logCurves.push_back(std::move(gr));
    ls.logCurves.push_back(std::move(dt));
    well.wellbore.logSets.push_back(std::move(ls));

    // 常规地质分层道（段：文三段 1560..1840 m）
    IntervalTrack segTrack;
    segTrack.trackName = "段";
    segTrack.trackType = "地层";
    segTrack.depthInfo.depthType = "MD";
    segTrack.depthInfo.depthUnit = "m";
    segTrack.depthInfo.mdReference = "KB";
    GeologicalInterval segIv;
    segIv.intervalName = "文三段";
    segIv.topDepth = 1560.0;
    segIv.bottomDepth = 1840.0;
    segTrack.intervals.push_back(segIv);
    well.wellbore.intervalTracks.push_back(std::move(segTrack));
    parsed.wells.push_back(std::move(well));

    const QString dummySrc = dir.path() + "/synthetic.xml";
    { QFile f(dummySrc); CHECK(f.open(QIODevice::WriteOnly)); f.write("synthetic"); }
    SourceEntry src;
    long long srcId = 0;
    // 用 importFile 导入 SEG-Y，并写入井/层位/时深
    const QString segyPath = dir.path() + "/cube.sgy";
    writeSegyFixture(segyPath);
    ImportOptions impOpts; impOpts.copySources = false;
    ImportReport impRep;
    CHECK(ds.importFile(segyPath.toUtf8().toStdString(), impOpts, impRep, err));
    std::vector<DataEntry> volumeEntries;CHECK(ds.listData("volumes",0,volumeEntries,err)&&volumeEntries.size()==1);
    SeismicVolume volume;CHECK(ds.readVolume(volumeEntries.front().id,volume,err));
    volume.sampling.timeType="TWT";volume.sampling.timeReference="fixture-datum";
    CHECK(ds.saveVolume(volumeEntries.front().id,volume,err));

    // 借用内部 ProjectStore 保存合成井与层位（或通过 SQL/importPreparedFile）
    // 计算 dummySrc 的 SHA-256 以调用 importPreparedFile
    const bool imported=ds.importPreparedFile(dummySrc.toUtf8().toStdString(), dummySrc.toUtf8().toStdString(),
                                dummySrc.toUtf8().toStdString(),
                                QCryptographicHash::hash(QByteArray("synthetic"),QCryptographicHash::Sha256).toHex().toStdString(),
                                parsed, srcId, err);
    CHECK(imported);if(!imported){std::cerr<<"framework fixture import: "<<err<<"\n";return;}

    // 2. 调用 buildSeismicStratigraphicFramework 建立完整井震地层方案
    SeismicStratigraphyBuildOptions buildOpts;
    SeismicStratigraphyBuildReport buildRep;
    CHECK(ds.buildSeismicStratigraphicFramework(buildOpts, buildRep, err));
    CHECK(buildRep.horizonCount == 3);
    CHECK((buildRep.orderedHorizonNames == std::vector<std::string>{"T70", "T72", "T80"}));
    CHECK(buildRep.intervalCount == 2);
    CHECK(buildRep.subIntervalCount == 0);
    CHECK(buildRep.matchedWellCount == 1);

    // 验证井上已生成 '地震层位'（T70-T72, T72-T80）
    std::vector<WellSummary> wells;
    CHECK(ds.listWells(wells, err) && wells.size() == 1);
    const long long wellId = wells.front().id;
    WellPlotData plotData;
    CHECK(ds.readWellPlotData(wellId, {}, plotData, err));
    bool foundSeismicIvTrack = false, foundSeismicSubTrack = false;
    for (const auto& trk : plotData.intervals) {
        if (trk.value.trackName == "地震层位") {
            foundSeismicIvTrack = true;
            CHECK(trk.value.intervals.size() == 2);
            // T70 (1040 ms -> 1580 m), T72 (1160 ms -> 1820 m)
            CHECK(trk.value.intervals[0].intervalName == "T70-T72");
            CHECK(near(trk.value.intervals[0].topDepth, 1580.0));
            CHECK(near(trk.value.intervals[0].bottomDepth, 1820.0));
        } else if (trk.value.trackName == "地震小层") {
            foundSeismicSubTrack = true;
        }
    }
    CHECK(foundSeismicIvTrack && !foundSeismicSubTrack);

    // 3. 验证 listAvailableStratigraphicTracks 与 queryWellLogsByStratigraphy（地震层段与常规地质分层道）
    std::vector<StratigraphicTrackDescriptor> availTracks;
    CHECK(ds.listAvailableStratigraphicTracks(availTracks, err));
    CHECK(availTracks.size() >= 3);

    // 3a. 查询完整层段 T70-T72（1580..1820 m）
    StratigraphicScheme builtScheme;CHECK(ds.readStratigraphicScheme(buildRep.schemeId,buildRep.revision.value,builtScheme,err));
    const auto* interval=fw::resolveInterval(builtScheme,"T70-T72");CHECK(interval);if(!interval)return;
    WellIntervalLogQuery logQ;
    logQ.stratigraphy.source = StratigraphicTrackSource::SeismicFramework;
    logQ.stratigraphy.intervalId=interval->id;
    logQ.curveNames = {"GR", "DT"};
    logQ.normalizedSampleCount = 16;
    std::vector<WellStratigraphicLogSlice> logSlices;
    CHECK(ds.queryWellLogsByStratigraphy(logQ, logSlices, err) && logSlices.size() == 1);
    CHECK(logSlices[0].resolved);
    CHECK(logSlices[0].unitName == "T70-T72");
    CHECK(near(logSlices[0].topDepth, 1580.0) && near(logSlices[0].bottomDepth, 1820.0));
    CHECK(near(logSlices[0].topTimeMs, 1040.0) && near(logSlices[0].bottomTimeMs, 1160.0));
    CHECK(logSlices[0].featureTable.columns.size() == 2);
    CHECK(!logSlices[0].featureTable.depths.empty());
    CHECK(near(logSlices[0].featureTable.depths.front(), 1580.0));
    CHECK(near(logSlices[0].featureTable.depths.back(), 1820.0));
    CHECK(logSlices[0].normalizedFeatureTable.depths.size() == 16);

    // 3b. 查询其他地层道：段 / 文三段（1560..1840 m）
    WellIntervalLogQuery geoQ;
    geoQ.stratigraphy.source = StratigraphicTrackSource::WellIntervalTrack;
    geoQ.stratigraphy.trackName = "段";
    geoQ.stratigraphy.unitName = "文三段";
    geoQ.curveNames = {"GR"};
    std::vector<WellStratigraphicLogSlice> geoSlices;
    CHECK(ds.queryWellLogsByStratigraphy(geoQ, geoSlices, err) && geoSlices.size() == 1);
    CHECK(geoSlices[0].resolved && geoSlices[0].trackName == "段" && geoSlices[0].unitName == "文三段");
    CHECK(near(geoSlices[0].topDepth, 1560.0) && near(geoSlices[0].bottomDepth, 1840.0));
    CHECK(geoSlices[0].featureTable.columns.size() == 1);

    // 4. 验证 readSeismicHorizonWindow：每个空间点具有不同的时间窗与深度窗
    SeismicHorizonWindowQuery winQ;
    winQ.undeclaredTimeUnit="ms";winQ.undeclaredTimeType="TWT";
    winQ.target.intervalId=interval->id;
    winQ.domainKind = HorizonSpatialDomainKind::FullHorizonGrid;
    winQ.sampleMode = HorizonWindowSampleMode::ResampledFixedCount;
    winQ.resampledSampleCount = 12;
    winQ.computeWindowAttributes = true;
    winQ.computeDepthRange = true;
    std::vector<DataEntry> timeDepths;CHECK(ds.listData("time_depth",wellId,timeDepths,err)&&timeDepths.size()==1);
    winQ.timeDepthBindings={{wellId,timeDepths.front().id}};
    SeismicHorizonWindowResult winRes;
    CHECK(ds.readSeismicHorizonWindow(winQ, winRes, err));
    CHECK(winRes.validTraceCount == 4);
    CHECK(winRes.traces.size() == 4);
    CHECK(winRes.amplitudes.size() == 4 * 12);
    // 点 0 (IL=100, XL=200): T70=1040, T72=1160 ms
    // 点 3 (IL=102, XL=202): T70=1064, T72=1184 ms
    CHECK(near(winRes.traces[0].windowTopTimeMs, 1040.0) && near(winRes.traces[0].windowBottomTimeMs, 1160.0));
    CHECK(near(winRes.traces[3].windowTopTimeMs, 1064.0) && near(winRes.traces[3].windowBottomTimeMs, 1184.0));
    CHECK(winRes.traces[0].windowTopDepthM < winRes.traces[3].windowTopDepthM);
    CHECK(std::isfinite(winRes.traces[0].rmsAmplitude) && winRes.traces[0].rmsAmplitude > 0.0f);
}

static void strictSelectionAndBudgets()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"strict queries",error));
    const auto source=temp.filePath("synthetic.txt");const QByteArray bytes="strict-stratigraphy-fixture";
    {QFile file(source);CHECK(file.open(QIODevice::WriteOnly));CHECK(file.write(bytes)==bytes.size());}
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";WellDataset well;well.wellInfo.wellName="A";
    well.wellInfo.wellheadX=500000;well.wellInfo.wellheadY=4000000;well.wellInfo.coordinateSystem="EPSG:32650";well.wellInfo.coordinateUnit="m";
    well.defaultDepthInfo.depthType="MD";well.defaultDepthInfo.depthUnit="m";well.defaultDepthInfo.mdReference="KB";
    TimeDepthTable td;td.relationName="checks";td.depthInfo=well.defaultDepthInfo;td.timeUnit="ms";td.timeType="TWT";td.timeReference="fixture";
    td.depthTimePairs={{100,0,500000,4000000},{200,16,500000,4000000}};well.timeDepthRelations.push_back(td);
    LogSet logs;logs.logSetName="logs";logs.depthInfo=well.defaultDepthInfo;logs.samplingAxis.depthValues={100,150,200};
    LogCurve curve;curve.curveName="GR";curve.curveUnit="API";curve.sampleValues={10,20,30};logs.logCurves.push_back(curve);well.wellbore.logSets.push_back(logs);
    auto bareDepth=well.defaultDepthInfo;bareDepth.mdReference.clear();auto bareLogs=logs;bareLogs.logSetName="bare-md-logs";bareLogs.depthInfo=bareDepth;
    well.wellbore.logSets.push_back(bareLogs);
    const auto track=[&](const std::string& name,const std::string& unit,DepthInfo depth,double top,double bottom) {
        IntervalTrack result;result.trackName=name;result.trackType="stratigraphy";result.depthInfo=depth;
        GeologicalInterval interval;interval.intervalName=unit;interval.topDepth=top;interval.bottomDepth=bottom;result.intervals.push_back(interval);
        return result;
    };
    well.wellbore.intervalTracks.push_back(track("地震小层","USER",well.defaultDepthInfo,100,150));
    well.wellbore.intervalTracks.push_back(track("ordinary","T1-T2-S1",well.defaultDepthInfo,100,200));
    well.wellbore.intervalTracks.push_back(track("bare-md","BARE",bareDepth,100,200));
    well.wellbore.intervalTracks.push_back(track("unknown","UNKNOWN",{},100,200));
    auto feet=well.defaultDepthInfo;feet.depthUnit="ft";well.wellbore.intervalTracks.push_back(track("feet","FEET",feet,100,200));
    auto tvd=well.defaultDepthInfo;tvd.depthType="TVD";tvd.tvdReference="KB";well.wellbore.intervalTracks.push_back(track("tvd","TVD",tvd,100,200));
    auto other=well.defaultDepthInfo;other.mdReference="OTHER";well.wellbore.intervalTracks.push_back(track("other","OTHER",other,100,200));
    well.wellbore.intervalTracks.push_back(track("duplicate","DUP",well.defaultDepthInfo,100,150));
    well.wellbore.intervalTracks.push_back(track("duplicate","DUP",well.defaultDepthInfo,150,200));
    auto repeated=track("repeated","REPEAT",well.defaultDepthInfo,100,125);
    repeated.intervals.push_back(repeated.intervals.front());repeated.intervals.back().topDepth=150;repeated.intervals.back().bottomDepth=175;
    well.wellbore.intervalTracks.push_back(repeated);
    auto auxOrder=track("aux-order","LOWER",well.defaultDepthInfo,150,175);
    auxOrder.intervals.push_back(auxOrder.intervals.front());auxOrder.intervals.back().intervalName="UPPER";
    auxOrder.intervals.back().topDepth=100;auxOrder.intervals.back().bottomDepth=125;
    well.wellbore.intervalTracks.push_back(auxOrder);parsed.wells.push_back(well);
    for(int i=0;i<2;++i){SeismicHorizon h;h.horizonName=i==0?"T1":"T2";h.coordinateSystem="EPSG:32650";h.coordinateUnit="m";
        h.timeUnit="ms";h.timeType="TWT";h.timeReference="fixture";h.points.push_back({100,200,500000,4000000,double(2+i*4)});parsed.horizons.push_back(h);}
    long long sourceId=0;
    const bool imported=ds.importPreparedFile(source.toUtf8().toStdString(),source.toUtf8().toStdString(),source.toUtf8().toStdString(),
        QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString(),parsed,sourceId,error);
    CHECK(imported);if(!imported){std::cerr<<error<<'\n';return;}
    std::vector<WellSummary> wells;CHECK(ds.listWells(wells,error)&&wells.size()==1);if(wells.empty())return;const auto wellId=wells.front().id;
    std::vector<DataEntry> before;CHECK(ds.listData("intervals",wellId,before,error));
    SeismicStratigraphyBuildOptions options;options.schemeId="scheme-A";SeismicStratigraphyBuildReport a,b;
    CHECK(ds.buildSeismicStratigraphicFramework(options,a,error));CHECK(a.matchedWellCount==1);
    std::vector<DataEntry> afterA;CHECK(ds.listData("intervals",wellId,afterA,error));
    for(const auto& original:before)CHECK(std::any_of(afterA.begin(),afterA.end(),[&](const auto& entry){return entry.id==original.id;}));
    std::vector<StratigraphicTrackDescriptor> available;
    CHECK(ds.listAvailableStratigraphicTracks(available,error));
    CHECK(std::any_of(available.begin(),available.end(),[](const auto& track){
        return track.source==StratigraphicTrackSource::WellIntervalTrack && track.trackName=="地震小层" &&
            std::find(track.unitNames.begin(),track.unitNames.end(),"USER")!=track.unitNames.end();
    }));
    options.schemeId="scheme-B";CHECK(ds.buildSeismicStratigraphicFramework(options,b,error));
    std::vector<DataEntry> afterB;CHECK(ds.listData("intervals",wellId,afterB,error));
    for(const auto& original:afterA)CHECK(std::any_of(afterB.begin(),afterB.end(),[&](const auto& entry){return entry.id==original.id;}));
    options.schemeId="scheme-A";SeismicStratigraphyBuildReport nextA;CHECK(ds.buildSeismicStratigraphicFramework(options,nextA,error));
    CHECK(nextA.revision!=a.revision);std::vector<DataEntry> afterNext;CHECK(ds.listData("intervals",wellId,afterNext,error));
    for(const auto& original:afterB)CHECK(std::any_of(afterNext.begin(),afterNext.end(),[&](const auto& entry){return entry.id==original.id;}));
    StratigraphicScheme old;CHECK(ds.readStratigraphicScheme("scheme-A",a.revision.value,old,error));
    const auto faultConnection="stratigraphy_fault_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        auto faultDb=QSqlDatabase::addDatabase("QSQLITE",faultConnection);faultDb.setDatabaseName(temp.filePath("model/data.sqlite"));CHECK(faultDb.open());
        QSqlQuery fault(faultDb);
        CHECK(fault.exec("CREATE TRIGGER reject_framework_track BEFORE INSERT ON tracks WHEN NEW.source_id IS NULL BEGIN SELECT RAISE(ABORT,'injected materialization failure'); END"));
        fault.finish();SeismicStratigraphyBuildReport failed;
        CHECK(!ds.buildSeismicStratigraphicFramework(options,failed,error));CHECK(failed.schemeId.empty()&&failed.revision.empty());
        StratigraphicScheme preserved;CHECK(ds.readStratigraphicScheme("scheme-A",{},preserved,error));CHECK(preserved.revision==nextA.revision);
        std::vector<DataEntry> preservedTracks;CHECK(ds.listData("intervals",wellId,preservedTracks,error));CHECK(preservedTracks.size()==afterNext.size());
        for(const auto& original:afterNext)CHECK(std::any_of(preservedTracks.begin(),preservedTracks.end(),[&](const auto& entry){return entry.id==original.id;}));
        CHECK(fault.exec("DROP TRIGGER reject_framework_track"));
    }
    QSqlDatabase::removeDatabase(faultConnection);
    // Independent source declarations must remain independent, including missing
    // MD/time datums. A preferred second relation must never borrow the first's.
    ParsedFile additional;additional.kind="test";additional.status="parsed";WellDataset tdWell;
    tdWell.wellInfo=well.wellInfo;tdWell.defaultDepthInfo=well.defaultDepthInfo;
    auto missingMd=td;missingMd.relationName="missing-md-reference";missingMd.depthInfo.mdReference.clear();
    auto missingTime=td;missingTime.relationName="missing-time-reference";missingTime.timeReference.clear();
    tdWell.timeDepthRelations={missingMd,missingTime};
    tdWell.wellbore.intervalTracks.push_back(track("independent-auxiliary","AUX",well.defaultDepthInfo,100,200));
    additional.wells.push_back(tdWell);
    const auto tdSource=temp.filePath("independent-time-depth.txt");const QByteArray tdBytes="independent-time-depth-fixture";
    {QFile file(tdSource);CHECK(file.open(QIODevice::WriteOnly));CHECK(file.write(tdBytes)==tdBytes.size());}
    long long tdSourceId=0;CHECK(ds.importPreparedFile(tdSource.toUtf8().toStdString(),tdSource.toUtf8().toStdString(),tdSource.toUtf8().toStdString(),
        QCryptographicHash::hash(tdBytes,QCryptographicHash::Sha256).toHex().toStdString(),additional,tdSourceId,error));
    std::vector<DataEntry> tdEntries;CHECK(ds.listData("time_depth",wellId,tdEntries,error));
    const auto relationId=[&](const std::string& name){const auto it=std::find_if(tdEntries.begin(),tdEntries.end(),[&](const auto& entry){return entry.name==name;});return it==tdEntries.end()?0LL:it->id;};
    const auto prefer=[&](long long id){return ds.saveCorrelationTimeDepthPreferences({{wellId,id,"{\"basis\":\"explicit fixture selection\"}"}},error);};
    CHECK(relationId("checks")>0&&relationId("missing-md-reference")>0&&relationId("missing-time-reference")>0);
    CHECK(prefer(relationId("checks")));
    std::vector<WellStratigraphicLogSlice> results;
    WellIntervalLogQuery query;query.wellIds={wellId};query.includeAuxiliaryIntervals=false;
    query.stratigraphy.source=StratigraphicTrackSource::WellIntervalTrack;query.stratigraphy.trackName="ordinary";query.stratigraphy.unitName="T1-T2-S1";
    query.stratigraphy.schemeId="scheme-A";query.stratigraphy.subIntervalId={"T1-T2-S1"};query.stratigraphy.intervalId={"T1-T2"};
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.size()==1);
    if(results.empty())return;CHECK(results.front().resolved&&near(results.front().topDepth,100)&&near(results.front().bottomDepth,200));
    CHECK(results.front().featureTable.depths.size()==3);CHECK(results.front().trackId>0);
    CHECK(near(results.front().topTimeMs,0)&&near(results.front().bottomTimeMs,16));
    for(const auto* name:{"missing-md-reference","missing-time-reference"}) {
        CHECK(prefer(relationId(name)));CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);
        CHECK(results.front().featureTable.depths.size()==3&&std::isnan(results.front().topTimeMs)&&std::isnan(results.front().bottomTimeMs));
    }
    CHECK(prefer(relationId("checks")));
    const auto ordinaryId=results.front().trackId;
    query.stratigraphy.trackName="bare-md";query.stratigraphy.unitName="BARE";
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved&&results.front().featureTable.depths.size()==3);
    CHECK(std::isnan(results.front().topTimeMs)&&std::isnan(results.front().bottomTimeMs));
    query.stratigraphy.trackName="ordinary";query.stratigraphy.unitName="T1-T2-S1";
    query.stratigraphy.source=StratigraphicTrackSource::SeismicFramework;query.stratigraphy.revision="missing-revision";
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.stratigraphy.revision=a.revision.value;
    const auto& interval=old.intervals.front();
    query.stratigraphy.subIntervalId={"historical-child"};query.stratigraphy.intervalId=interval.id;
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());
    query.stratigraphy.subIntervalId={};query.stratigraphy.intervalId={fw::displayName(old,interval.id)};
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());
    query.stratigraphy.intervalId=interval.id;query.stratigraphy.unitName="T1-T2-S1";
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());
    query.stratigraphy.unitName.clear();
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.size()==1);
    CHECK(results.front().resolved&&near(results.front().topDepth,112.5)&&near(results.front().bottomDepth,137.5));
    CHECK(results.front().schemeRevision==a.revision.value);
    query.stratigraphy.intervalId={};query.stratigraphy.unitName="T1-T2";
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);
    StratigraphicScheme ambiguous;ambiguous.id="scheme-label-ambiguity";
    for(const auto& [name,order]:{std::pair{"A",1},std::pair{"B-C",2},std::pair{"A-B",3},std::pair{"C",4}}) {
        StratigraphicBoundary boundary;boundary.name=name;boundary.order=order;ambiguous.boundaries.push_back(boundary);
    }
    StratigraphicScheme committedAmbiguous;std::vector<FrameworkIssue> ambiguityIssues;
    CHECK(ds.commitStratigraphicScheme(ambiguous,{},committedAmbiguous,ambiguityIssues,error));
    query.stratigraphy.schemeId=ambiguous.id;query.stratigraphy.revision=committedAmbiguous.revision.value;query.stratigraphy.unitName="A-B-C";
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());
    query.stratigraphy.schemeId="scheme-A";
    query.stratigraphy.source=StratigraphicTrackSource::WellIntervalTrack;query.stratigraphy.revision.clear();
    for(auto names:{std::pair{"unknown","UNKNOWN"},std::pair{"feet","FEET"},std::pair{"tvd","TVD"},std::pair{"other","OTHER"},std::pair{"duplicate","DUP"}}) {
        query.stratigraphy.trackName=names.first;query.stratigraphy.unitName=names.second;
        CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.size()==1);CHECK(!results.front().resolved);CHECK(results.front().featureTable.depths.empty());
        if(std::string(names.first)=="unknown")CHECK(results.front().depthType.empty()&&results.front().depthUnit.empty());
    }
    const auto duplicate=std::find_if(before.begin(),before.end(),[](const auto& entry){return entry.name=="duplicate";});CHECK(duplicate!=before.end());if(duplicate==before.end())return;
    query.stratigraphy.trackId=duplicate->id;query.stratigraphy.trackName="renamed-display";
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);CHECK(results.front().trackId==duplicate->id);
    query.stratigraphy.trackId=0;query.stratigraphy.trackName="repeated";query.stratigraphy.unitName="REPEAT";
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&!results.front().resolved);
    const auto repeatedEntry=std::find_if(before.begin(),before.end(),[](const auto& entry){return entry.name=="repeated";});CHECK(repeatedEntry!=before.end());if(repeatedEntry==before.end())return;
    std::vector<IntervalRecord> records;CHECK(ds.readIntervals(repeatedEntry->id,Missing,Missing,records,error)&&records.size()==2);if(records.empty())return;
    query.stratigraphy.intervalRecordId=records.front().id;query.stratigraphy.unitName.clear();
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);CHECK(near(results.front().bottomDepth,125));
    query.stratigraphy.intervalRecordId=0;query.stratigraphy.trackId=ordinaryId;query.stratigraphy.unitName="T1-T2-S1";
    query.resampleStepMeters=1e-300;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.resampleStepMeters=0;query.normalizedSampleCount=std::numeric_limits<int>::max();CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.normalizedSampleCount=0;query.maxValues=2;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.maxValues=8000000;query.resampleStepMeters=1;query.maxSamplesPerWell=2;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.resampleStepMeters=25;query.maxSamplesPerWell=100;query.normalizedSampleCount=4;query.maxValues=12;
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);
    CHECK((results.front().featureTable.depths==std::vector<double>{100,125,150,175,200}));CHECK(results.front().normalizedFeatureTable.depths.size()==4);
    CHECK(results.front().normalizedFeatureTable.depthUnit=="1");
    query.maxValues=11;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());
    query.maxValues=8000000;int cancellationChecks=0;query.cancelled=[&]{return ++cancellationChecks>1;};
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error));CHECK(results.empty());query.cancelled={};
    query.resampleStepMeters=0;query.normalizedSampleCount=0;query.includeAuxiliaryIntervals=true;
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved);
    std::vector<long long> auxiliaryIds;for(const auto& group:results.front().auxiliaryTracks)auxiliaryIds.push_back(group.trackId);
    CHECK(!auxiliaryIds.empty()&&std::is_sorted(auxiliaryIds.begin(),auxiliaryIds.end()));
    std::vector<IntervalTrackResult> expectedAuxiliary;CHECK(ds.compareIntervals(auxiliaryIds,100,200,expectedAuxiliary,error));
    CHECK(expectedAuxiliary.size()==results.front().auxiliaryTracks.size());
    for(size_t i=0;i<expectedAuxiliary.size()&&i<results.front().auxiliaryTracks.size();++i) {
        const auto& expected=expectedAuxiliary[i];const auto& actual=results.front().auxiliaryTracks[i];
        CHECK(expected.name==actual.name&&expected.trackId==actual.trackId&&expected.wellId==actual.wellId);
        CHECK(expected.intervals.size()==actual.intervals.size());
        for(size_t j=0;j<expected.intervals.size()&&j<actual.intervals.size();++j) {
            CHECK(expected.intervals[j].id==actual.intervals[j].id&&expected.intervals[j].value.intervalName==actual.intervals[j].value.intervalName);
        }
    }
    query.maxAuxiliaryTracks=1;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());query.maxAuxiliaryTracks=64;
    query.maxAuxiliaryRecords=1;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());query.maxAuxiliaryRecords=100000;
    query.maxAuxiliaryBytes=1;CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty());query.maxAuxiliaryBytes=16777216;
    const auto metadataConnection="stratigraphy_metadata_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        auto metadataDb=QSqlDatabase::addDatabase("QSQLITE",metadataConnection);metadataDb.setDatabaseName(temp.filePath("model/data.sqlite"));CHECK(metadataDb.open());
        QSqlQuery metadata(metadataDb);CHECK(metadata.prepare("SELECT options FROM sources WHERE id=?"));metadata.addBindValue(tdSourceId);CHECK(metadata.exec()&&metadata.next());
        const auto originalOptions=metadata.value(0);metadata.finish();
        CHECK(metadata.prepare("UPDATE sources SET options=? WHERE id=?"));
        metadata.addBindValue(QString("{\"padding\":\"")+QString(262144,'x')+"\"}");metadata.addBindValue(tdSourceId);CHECK(metadata.exec());metadata.finish();
        query.maxAuxiliaryBytes=131072;
        CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty()&&error.find("辅助分层")!=std::string::npos);
        CHECK(metadata.prepare("UPDATE sources SET options=? WHERE id=?"));metadata.addBindValue(originalOptions);metadata.addBindValue(tdSourceId);CHECK(metadata.exec());metadata.finish();
        query.maxAuxiliaryBytes=16777216;
    }
    QSqlDatabase::removeDatabase(metadataConnection);
    query.curveNames={"NO-MATCH"};cancellationChecks=0;query.cancelled=[&]{return ++cancellationChecks==4;};
    CHECK(!ds.queryWellLogsByStratigraphy(query,results,error)&&results.empty()&&cancellationChecks==4);query.cancelled={};query.curveNames.clear();
    query.includeAuxiliaryIntervals=false;
    CHECK(ds.verifySource(sourceId,error));ds.closeProject();CHECK(ds.openProjectReadOnly(temp.filePath("model").toUtf8().toStdString(),error));
    query.resampleStepMeters=0;query.normalizedSampleCount=0;
    CHECK(ds.queryWellLogsByStratigraphy(query,results,error)&&results.front().resolved&&results.front().trackId==ordinaryId);
    QFile file(source);CHECK(file.open(QIODevice::ReadOnly)&&file.readAll()==bytes);
}

// ---- 层序排序 / 时深归一化透明 / 物化道原地刷新（2026-12-02 缺陷修复契约）----
// 合成 3×3 网格：inline 100/102/104、crossline 200/202/204，间距 100 m。
static std::pair<double,double> cellXY(int il,int xl) { return {500000.0+(xl-200)*50.0,4000000.0+(il-100)*50.0}; }
static SeismicHorizon gridHorizon(const std::string& name,const std::function<double(int,int)>& z,
                                  const std::function<bool(int,int)>& has)
{
    SeismicHorizon h;h.horizonName=name;h.coordinateSystem="EPSG:32650";h.coordinateUnit="m";
    h.timeUnit="ms";h.timeType="TWT";h.timeReference="fixture";
    for(int il:{100,102,104})for(int xl:{200,202,204})if(has(il,xl)) {
        const auto [x,y]=cellXY(il,xl);h.points.push_back({il,xl,x,y,z(il,xl)});
    }
    return h;
}
static WellDataset gridWell(const std::string& name,const std::vector<TimeDepthPoint>& pairs)
{
    WellDataset well;well.wellInfo.wellName=name;well.wellInfo.wellheadX=500000;well.wellInfo.wellheadY=4000000;
    well.wellInfo.coordinateSystem="EPSG:32650";well.wellInfo.coordinateUnit="m";
    well.defaultDepthInfo.depthType="MD";well.defaultDepthInfo.depthUnit="m";well.defaultDepthInfo.mdReference="KB";
    TimeDepthTable td;td.relationName=name+"_td";td.depthInfo=well.defaultDepthInfo;td.timeUnit="ms";td.timeType="TWT";
    td.depthTimePairs=pairs;well.timeDepthRelations.push_back(std::move(td));
    return well;
}
static bool importFixture(DataService& ds,const QString& path,const QByteArray& bytes,ParsedFile& parsed,std::string& error)
{
    {QFile file(path);CHECK(file.open(QIODevice::WriteOnly));CHECK(file.write(bytes)==bytes.size());}
    long long sourceId=0;
    return ds.importPreparedFile(path.toUtf8().toStdString(),path.toUtf8().toStdString(),path.toUtf8().toStdString(),
        QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString(),parsed,sourceId,error);
}
static QJsonObject jsonObject(const QString& text) { return QJsonDocument::fromJson(text.toUtf8()).object(); }

// 层位先后由共同网格点上的深浅决定，平均时间只给无共同点的层位兜底：TB 在西列
// 浅（2860.3 ms）向东陡降到 4000 ms（均值 3620.1），TC 只在西列有值（2863.35）——
// 按均值 TC 会排到 TB 之上，但共同点上 TC 处处更深，层序是 TA、TB、TC。
// 同一夹具钉住时深归一化的透明性：Merge_TDR 式混排表（基准面以上为正、以下为负、
// 采样曲线里夹着时间更早的实测点）被剔除的点数进报告与标志层 payload，不再静默；
// TA/TB/TC 的 MD 与主仓 TimeDepthModel::normalizeCheckshots 测试用同一组数值。
static void horizonOrderAndTimeDepthTransparency()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"order",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 2833.28;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int xl){return xl==200?2860.3:4000.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TC",[](int,int){return 2863.35;},[](int,int xl){return xl==200;}));
    parsed.wells.push_back(gridWell("W1",{{0,29.35},{25,0.58},{30,-4.99},{35,-10.54},{4195,-2829.92},{4200,-2832.16},
        {4204,-2819.35},{4205,-2834.40},{4300,-2860.0},{4300.00005,-2860.6},{4301,-2863.35},{4305,-2865.0}}));
    CHECK(importFixture(ds,temp.filePath("grid.txt"),"horizon-order-fixture",parsed,error));if(error.size())return;
    SeismicStratigraphyBuildOptions options;SeismicStratigraphyBuildReport report;
    CHECK(ds.buildSeismicStratigraphicFramework(options,report,error));
    CHECK((report.orderedHorizonNames==std::vector<std::string>{"TA","TB","TC"}));
    // 12 点中剔除 4 点：基准面以上 2 点、回落点 1、并入同深 1。
    CHECK(report.tdPointsDropped==4);CHECK(report.wellsWithDroppedTdPoints==1);
    bool warned=false;for(const auto& w:report.warnings)warned|=w.find("W1")!=std::string::npos&&w.find("12")!=std::string::npos&&w.find("4")!=std::string::npos;
    CHECK(warned);
    std::vector<WellSummary> wells;CHECK(ds.listWells(wells,error)&&wells.size()==1);if(wells.empty())return;
    const auto wellId=wells.front().id;
    const auto connection="order_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(temp.filePath("model/data.sqlite"));CHECK(db.open());
        QSqlQuery q(db);
        CHECK(q.exec("SELECT payload FROM well_objects WHERE well_id="+QString::number(wellId)+" AND kind='markers' AND name='地震层位标志层'"));
        CHECK(q.next());const auto payload=jsonObject(q.value(0).toString());q.finish();
        std::map<std::string,double> md;for(const auto& v:payload["points"].toArray()){const auto o=v.toObject();md[o["name"].toString().toStdString()]=o["depth"].toDouble();}
        CHECK(md.size()==3);
        CHECK(near(md["TA"],4202.5)); // 2833.28 ms 落在 4200/4205 之间：回落点 4204 不参与插值
        CHECK(near(md["TB"],4300.0));  // 同深两点均值 2860.3 ms
        CHECK(near(md["TC"],4301.0));
        CHECK(payload["timeDepth"].isObject());
        CHECK(payload["timeDepth"]["points"].toInt()==12&&payload["timeDepth"]["timeDepthId"].toInt()>0&&payload["timeDepth"]["kept"].toInt()==8);
    }
    QSqlDatabase::removeDatabase(connection);
    WellPlotData plot;CHECK(ds.readWellPlotData(wellId,{},plot,error));
    int intervalTracks=0;for(const auto& group:plot.intervals) {
        if(group.value.trackName!="地震层位")continue;++intervalTracks;
        CHECK(group.value.intervals.size()==2);
        CHECK(group.value.intervals[0].intervalName=="TA-TB"&&near(group.value.intervals[0].topDepth,4202.5)&&near(group.value.intervals[0].bottomDepth,4300.0));
        CHECK(group.value.intervals[1].intervalName=="TB-TC"&&near(group.value.intervals[1].topDepth,4300.0)&&near(group.value.intervals[1].bottomDepth,4301.0));
    }
    CHECK(intervalTracks==1);
    // 矛盾与无共同点的层位对进报告：TX 在西列三个点上一个比 TB 浅、两个比 TB 深；
    // TY 只在远处一个格点上有值，与其余层位没有共同网格点。
    ParsedFile more;more.kind="test";more.status="parsed";
    auto txHorizon=gridHorizon("TX",[](int il,int xl){return xl==200?(il==102?2800.0:2900.0):4000.0;},[](int,int){return true;});
    txHorizon.timeUnit="s";for(auto& point:txHorizon.points)point.zTime/=1000.0; // 混合单位：排序前必须换成 ms
    more.horizons.push_back(std::move(txHorizon));
    // 同名第二层位资源与重复格点：必须合并，不得让重复记录增加排序票数。
    more.horizons.push_back(gridHorizon("TA",[](int,int){return 5000.0;},[](int il,int xl){return il==100&&xl==200;}));
    SeismicHorizon ty;ty.horizonName="TY";ty.coordinateSystem="EPSG:32650";ty.coordinateUnit="m";ty.timeUnit="ms";ty.timeType="TWT";ty.timeReference="fixture";
    const auto [tx,tyy]=cellXY(300,400);ty.points.push_back({300,400,tx,tyy,100.0});more.horizons.push_back(ty);
    CHECK(importFixture(ds,temp.filePath("more.txt"),"horizon-warning-fixture",more,error));
    SeismicStratigraphyBuildReport second;
    CHECK(ds.buildSeismicStratigraphicFramework(options,second,error));
    CHECK(second.horizonCount==5);
    CHECK((second.orderedHorizonNames==std::vector<std::string>{"TY","TA","TB","TC","TX"})); // 无共同点的 TY 只按平均时间就位
    bool contradictory=false,disjoint=false,duplicate=false;
    for(const auto& w:second.warnings) {
        contradictory|=(w.find("TB")!=std::string::npos&&w.find("TX")!=std::string::npos&&w.find("上下关系相反")!=std::string::npos);
        disjoint|=w.find("TY")!=std::string::npos&&w.find("没有共同网格点")!=std::string::npos;
        duplicate|=w.find("TA")!=std::string::npos&&w.find("重复网格点")!=std::string::npos;
    }
    CHECK(contradictory);CHECK(disjoint);CHECK(duplicate);
}

// 同深均值造成的回落必须在归一化阶段剔除，不能把非严格表交给插值。
static void normalizationDropsAveragedBacktrack()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"average-backtrack",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 150.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 300.0;},[](int,int){return true;}));
    parsed.wells.push_back(gridWell("WNorm",{{0,100},{1,200},{1.00005,0},{2,300}}));
    CHECK(importFixture(ds,temp.filePath("norm.txt"),"normalization-fixture",parsed,error));
    SeismicStratigraphyBuildReport report;CHECK(ds.buildSeismicStratigraphicFramework({},report,error));
    CHECK(report.matchedWellCount==1&&report.tdPointsDropped==2&&report.wellsWithDroppedTdPoints==1);
    std::vector<WellSummary> wells;CHECK(ds.listWells(wells,error)&&wells.size()==1);if(wells.empty())return;
    WellPlotData plot;CHECK(ds.readWellPlotData(wells.front().id,{},plot,error));
    double ta=Missing,tb=Missing;
    for(const auto& group:plot.markers)for(const auto& marker:group.value.markers) {
        if(marker.markerName=="TA")ta=marker.depthValue;
        if(marker.markerName=="TB")tb=marker.depthValue;
    }
    // 同深组 (1,200)/(1.00005,0) 被剔除，剩下 (0,100)、(2,300)，TA 150 ms 应在 0.5 m。
    CHECK(near(ta,0.5));CHECK(near(tb,2.0));
}

// 原始时间持平不是可丢弃的噪声：保留证据并拒用该表，不能删点伪造可逆校准。
static void normalizationRejectsOriginalRepeatedTime()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"repeated-time",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 150.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 300.0;},[](int,int){return true;}));
    parsed.wells.push_back(gridWell("WPlateau",{{0,100},{1,100},{2,300}}));
    CHECK(importFixture(ds,temp.filePath("plateau.txt"),"plateau-fixture",parsed,error));
    SeismicStratigraphyBuildReport report;CHECK(ds.buildSeismicStratigraphicFramework({},report,error));
    CHECK(report.matchedWellCount==0&&report.skippedWellCount==1);
    CHECK(report.tdPointsDropped==0&&report.wellsWithDroppedTdPoints==0);
    bool warned=false;for(const auto& w:report.warnings)
        warned|=w.find("WPlateau")!=std::string::npos&&w.find("时间持平")!=std::string::npos;
    CHECK(warned);
}

// 归一化后不足两点的井也要留下剔除诊断，而不是只增加 skippedWellCount。
static void unusableTimeDepthStillReportsDroppedPoints()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"unusable-td",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 150.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 300.0;},[](int,int){return true;}));
    parsed.wells.push_back(gridWell("WBad",{{0,100},{100,50},{200,25}}));
    CHECK(importFixture(ds,temp.filePath("bad.txt"),"unusable-td-fixture",parsed,error));
    SeismicStratigraphyBuildReport report;CHECK(ds.buildSeismicStratigraphicFramework({},report,error));
    CHECK(report.matchedWellCount==0&&report.skippedWellCount==1);
    CHECK(report.tdPointsDropped==2&&report.wellsWithDroppedTdPoints==1);
    bool warned=false;for(const auto& w:report.warnings)warned|=w.find("WBad")!=std::string::npos&&w.find("不足两个")!=std::string::npos;
    CHECK(warned);
}

// 已确认的 negated 不能在 readTimeDepth 之后再次按多数负值自动取反。
static void confirmedNegatedIsNotAutoDetectedAgain()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"confirmed-sign",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 25.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 100.0;},[](int,int){return true;}));
    auto well=gridWell("WSign",{{0,25},{100,50},{200,100}});
    well.timeDepthRelations.front().timeSign="negated";parsed.wells.push_back(well);
    CHECK(importFixture(ds,temp.filePath("sign.txt"),"confirmed-sign-fixture",parsed,error));
    SeismicStratigraphyBuildReport report;CHECK(ds.buildSeismicStratigraphicFramework({},report,error));
    // readTimeDepth 交付 {-25,-50,-100}；再次自动取反会错误地把井匹配上。
    CHECK(report.matchedWellCount==0&&report.skippedWellCount==1);
}

// 同名资源的单位各自独立：ms 的 TA 与 s 的同名 TA 不能套同一个单位因子。
static void sameNameMixedUnitsUsePerResourceConversion()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"mixed-horizon-units",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 1000.0;},[](int,int){return true;}));
    auto seconds=gridHorizon("TA",[](int,int){return 4.0;},[](int,int){return true;});seconds.timeUnit="s";
    parsed.horizons.push_back(std::move(seconds));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 2000.0;},[](int,int){return true;}));
    CHECK(importFixture(ds,temp.filePath("units.txt"),"mixed-units-fixture",parsed,error));
    SeismicStratigraphyBuildReport report;CHECK(ds.buildSeismicStratigraphicFramework({},report,error));
    // TA 的两份资源正确换算后均值为 2500 ms，深于 TB=2000 ms；套主资源 ms 会得到 1002 ms。
    CHECK((report.orderedHorizonNames==std::vector<std::string>{"TB","TA"}));
}

// 显式优选失效时不得回退到另一张时深表。
static void preferredTimeDepthDoesNotFallBack()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"preferred-td",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 1000.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 1100.0;},[](int,int){return true;}));
    auto well=gridWell("W1",{{0,0},{2000,2000}});
    TimeDepthTable other=well.timeDepthRelations.front();other.relationName="other";
    other.depthTimePairs={{0,0},{1000,1000},{2000,4000}};well.timeDepthRelations.push_back(other);
    parsed.wells.push_back(well);
    CHECK(importFixture(ds,temp.filePath("preferred.txt"),"preferred-fixture",parsed,error));
    std::vector<WellSummary> wells;CHECK(ds.listWells(wells,error)&&wells.size()==1);if(wells.empty())return;
    const auto wellId=wells.front().id;std::vector<DataEntry> tables;CHECK(ds.listData("time_depth",wellId,tables,error)&&tables.size()==2);
    const auto preferred=std::find_if(tables.begin(),tables.end(),[](const auto& e){return e.name=="W1_td";});
    CHECK(preferred!=tables.end());if(preferred==tables.end())return;
    CHECK(ds.saveCorrelationTimeDepthPreferences({{wellId,preferred->id,"{\"source\":\"test\"}"}},error));
    SeismicStratigraphyBuildOptions options;options.refreshMaterializedTracks=true;SeismicStratigraphyBuildReport first;
    CHECK(ds.buildSeismicStratigraphicFramework(options,first,error));CHECK(first.matchedWellCount==1);
    WellPlotData plot;CHECK(ds.readWellPlotData(wellId,{},plot,error));
    bool correct=false;for(const auto& group:plot.markers)for(const auto& marker:group.value.markers)
        correct|=marker.markerName=="TA"&&near(marker.depthValue,1000.0);
    CHECK(correct); // 点数更多的 other 若顶替会得 500 m
    // 优选存储损坏必须让构建失败，不能静默退回“有效点最多”的另一张表。
    const auto preferenceConnection="preferred_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",preferenceConnection);db.setDatabaseName(temp.filePath("model/data.sqlite"));CHECK(db.open());
        QSqlQuery q(db);CHECK(q.exec("SELECT value FROM ds_meta WHERE key='correlation_time_depth_preferences_v1'"));CHECK(q.next());
        const auto stored=q.value(0);q.finish();
        CHECK(q.exec("UPDATE ds_meta SET value='{}' WHERE key='correlation_time_depth_preferences_v1'"));
        SeismicStratigraphyBuildReport malformed;
        CHECK(!ds.buildSeismicStratigraphicFramework(options,malformed,error));
        CHECK(error.find("时深优选")!=std::string::npos);
        QSqlQuery restore(db);restore.prepare("UPDATE ds_meta SET value=? WHERE key='correlation_time_depth_preferences_v1'");
        restore.addBindValue(stored);CHECK(restore.exec());restore.finish();
    }
    QSqlDatabase::removeDatabase(preferenceConnection);
    CHECK(ds.deleteData("time_depth",preferred->id,error));
    SeismicStratigraphyBuildReport second;CHECK(ds.buildSeismicStratigraphicFramework(options,second,error));
    CHECK(second.matchedWellCount==0&&second.skippedWellCount==1);
    std::vector<DataEntry> markers;CHECK(ds.listData("markers",wellId,markers,error));CHECK(markers.empty());
}

// refreshMaterializedTracks：同井同方案上一版生成道未被修改时原地刷新（道与标志层
// 对象 id 不变，sheet 指向新修订），不再随每次重建积累重复道；被修改过的旧道保留
// 并进报告；默认（false）仍是既有的"旧修订物化道一律保留"。
static void refreshKeepsUnmodifiedGeneratedIds()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"refresh",error));
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    parsed.horizons.push_back(gridHorizon("TA",[](int,int){return 1000.0;},[](int,int){return true;}));
    parsed.horizons.push_back(gridHorizon("TB",[](int,int){return 1100.0;},[](int,int){return true;}));
    parsed.wells.push_back(gridWell("W1",{{0,0},{2000,2000}})); // 1 m/ms → TA 1000 m、TB 1100 m
    CHECK(importFixture(ds,temp.filePath("grid.txt"),"refresh-fixture",parsed,error));
    std::vector<WellSummary> wells;CHECK(ds.listWells(wells,error)&&wells.size()==1);if(wells.empty())return;
    const auto wellId=wells.front().id;
    const auto connection="refresh_"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
    auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(temp.filePath("model/data.sqlite"));CHECK(db.open());
    const auto exec=[&](const QString& sql){QSqlQuery q(db);return q.exec(sql);};
    const auto scalar=[&](const QString& sql)->QVariant{QSqlQuery q(db);CHECK(q.exec(sql));return q.next()?q.value(0):QVariant();};
    const auto generatedTracks=[&]{std::vector<std::pair<long long,QString>> out;QSqlQuery q(db);
        CHECK(q.exec("SELECT id,name FROM tracks WHERE well_id="+QString::number(wellId)+" AND source_id IS NULL ORDER BY id"));
        while(q.next())out.emplace_back(q.value(0).toLongLong(),q.value(1).toString());return out;};
    const auto markerIds=[&]{std::vector<long long> out;QSqlQuery q(db);
        CHECK(q.exec("SELECT id FROM well_objects WHERE well_id="+QString::number(wellId)+" AND kind='markers' AND name='地震层位标志层' ORDER BY id"));
        while(q.next())out.push_back(q.value(0).toLongLong());return out;};
    const auto revisionOf=[&](long long id){return scalar("SELECT revision FROM object_revisions WHERE kind='intervals' AND object_id="+QString::number(id)).toLongLong();};
    const auto sheetOf=[&](long long id){return jsonObject(scalar("SELECT sheet FROM tracks WHERE id="+QString::number(id)).toString());};
    SeismicStratigraphyBuildOptions options;options.schemeId="S";SeismicStratigraphyBuildReport first;
    CHECK(ds.buildSeismicStratigraphicFramework(options,first,error));
    const auto tracks=generatedTracks();CHECK(tracks.size()==1);CHECK(tracks[0].second=="地震层位");
    const auto markers=markerIds();CHECK(markers.size()==1);
    const auto markerRevision=[&]{return jsonObject(scalar("SELECT payload FROM well_objects WHERE id="+QString::number(markers.front())).toString()).value("generated").toObject().value("schemeRevision").toString();};
    const auto horizonTrack=tracks[0].first;
    CHECK(sheetOf(horizonTrack).value("schemeRevision").toString().toStdString()==first.revision.value);

    options.refreshMaterializedTracks=true;SeismicStratigraphyBuildReport second;
    CHECK(ds.buildSeismicStratigraphicFramework(options,second,error));
    CHECK(second.revision!=first.revision);CHECK(second.refreshedTrackCount==1);
    CHECK(generatedTracks()==tracks);CHECK(markerIds()==markers);          // id 不变、不积累
    const auto horizonSheet=sheetOf(horizonTrack);
    CHECK(horizonSheet.value("schemeRevision").toString().toStdString()==second.revision.value);
    // 物化后的修订计数与行数写进 sheet：之后任何改动都会让二者对不上。
    CHECK(horizonSheet.value("intervalCount").toInt()==1&&horizonSheet.value("materializedRevision").toInt()==int(revisionOf(horizonTrack)));

    // 原地刷新在写 sheet 时失败：删除/重建行与 sheet 更新必须整体回滚，不能留半套新修订。
    {
        QSqlQuery fault(db);
        CHECK(fault.exec("CREATE TRIGGER reject_framework_refresh BEFORE UPDATE OF sheet ON tracks WHEN OLD.id="+QString::number(horizonTrack)+" BEGIN SELECT RAISE(ABORT,'injected refresh failure'); END"));
        SeismicStratigraphyBuildReport failed;
        CHECK(!ds.buildSeismicStratigraphicFramework(options,failed,error));CHECK(failed.schemeId.empty()&&failed.revision.empty());
        CHECK(sheetOf(horizonTrack).value("schemeRevision").toString().toStdString()==second.revision.value);
        CHECK(generatedTracks()==tracks);CHECK(markerIds()==markers);
        CHECK(scalar("SELECT COUNT(*) FROM intervals WHERE track_id="+QString::number(horizonTrack)).toInt()==1);
        CHECK(fault.exec("DROP TRIGGER reject_framework_refresh"));fault.finish();
    }

    // 用户改过的生成道不动：直接改一行（修订计数 +1）后重建，旧道原样保留并进报告。
    CHECK(exec("UPDATE intervals SET top=top+0.5 WHERE track_id="+QString::number(horizonTrack)));
    const auto editedTop=scalar("SELECT top FROM intervals WHERE track_id="+QString::number(horizonTrack)+" ORDER BY ordinal LIMIT 1").toDouble();
    SeismicStratigraphyBuildReport third;
    CHECK(ds.buildSeismicStratigraphicFramework(options,third,error));
    CHECK(generatedTracks()==tracks);CHECK(markerIds()==markers);
    CHECK(sheetOf(horizonTrack).value("schemeRevision").toString().toStdString()==second.revision.value);
    CHECK(markerRevision().toStdString()==second.revision.value);
    CHECK(scalar("SELECT top FROM intervals WHERE track_id="+QString::number(horizonTrack)+" ORDER BY ordinal LIMIT 1").toDouble()==editedTop);
    CHECK(third.refreshedTrackCount==0);
    bool kept=false;for(const auto& w:third.warnings)kept|=w.find("已被修改")!=std::string::npos;CHECK(kept);

    // 默认选项仍是既有口径：旧修订生成道一律保留（会积累）。
    options.refreshMaterializedTracks=false;SeismicStratigraphyBuildReport fourth;
    CHECK(ds.buildSeismicStratigraphicFramework(options,fourth,error));
    CHECK(generatedTracks().size()==2);CHECK(markerIds().size()==2);

    // 井不再能关联层位（时深表删除）：未修改的生成道移除，改过的道与标志层保留。
    std::vector<DataEntry> tables;CHECK(ds.listData("time_depth",wellId,tables,error)&&tables.size()==1);
    CHECK(ds.deleteData("time_depth",tables.front().id,error));
    options.refreshMaterializedTracks=true;SeismicStratigraphyBuildReport fifth;
    CHECK(ds.buildSeismicStratigraphicFramework(options,fifth,error));
    const auto remaining=generatedTracks();CHECK(remaining.size()==1&&remaining.front().first==horizonTrack);CHECK(markerIds().size()==1);
    kept=false;for(const auto& w:fifth.warnings)kept|=w.find("已被修改")!=std::string::npos;CHECK(kept);
    // 外部先删掉生成道、只剩标志层时，后续刷新也必须清掉孤儿标志层。
    CHECK(exec("DELETE FROM tracks WHERE well_id="+QString::number(wellId)+" AND source_id IS NULL"));
    SeismicStratigraphyBuildReport sixth;
    CHECK(ds.buildSeismicStratigraphicFramework(options,sixth,error));
    CHECK(markerIds().empty());
    }
    QSqlDatabase::removeDatabase(connection);
}

// 时深表内部时间回落进复核问题（解析器此前只看 MD 是否递增）。
static void timeDepthBacktracksBecomeReviewIssues()
{
    QTemporaryDir temp;CHECK(temp.isValid());std::string error;DataService ds;
    CHECK(ds.createProject(temp.filePath("model").toUtf8().toStdString(),"td-issues",error));
    const auto write=[&](const QString& name,const QByteArray& rows){QFile f(temp.filePath(name));CHECK(f.open(QIODevice::WriteOnly));CHECK(f.write(rows)==rows.size());f.close();return temp.filePath(name);};
    const QByteArray header="# Petrel checkshots format\n# Unit in depth: m\nVERSION 1\nBEGIN HEADER\nX\nY\nZ\nTWT picked\nMD\nWell\nEND HEADER\n";
    ImportReport report;
    // A：深度递增但 260 m 处时间回落（−80 晚于 210 m 的 −100）；B：单调。
    CHECK(ds.importFile(write("mixed",header+"1 2 -110 -50 110 A\n1 2 -160 -70 160 A\n1 2 -210 -100 210 A\n1 2 -260 -80 260 A\n"
        "1 2 -110 -50 110 B\n1 2 -210 -100 210 B\n").toUtf8().toStdString(),{},report,error));
    std::vector<IssueEntry> issues;CHECK(ds.listIssues(false,issues,error));
    int backtracks=0;for(const auto& i:issues)if(i.code=="TIME_DEPTH_ORDER_REVIEW"&&i.message.find("时间随深度回落")!=std::string::npos)++backtracks;
    CHECK(backtracks==1);
    bool counted=false;for(const auto& i:issues)if(i.code=="TIME_DEPTH_ORDER_REVIEW"&&i.message.find("时间随深度回落")!=std::string::npos&&i.message.find("1 处")!=std::string::npos)counted=true;
    CHECK(counted);
    CHECK(ds.importFile(write("clean",header+"1 2 -110 -50 110 C\n1 2 -210 -100 210 C\n1 2 -310 -150 310 C\n").toUtf8().toStdString(),{},report,error));
    issues.clear();CHECK(ds.listIssues(false,issues,error));
    int after=0;for(const auto& i:issues)if(i.code=="TIME_DEPTH_ORDER_REVIEW"&&i.message.find("时间随深度回落")!=std::string::npos)++after;
    CHECK(after==1); // 单调表不产生该问题
}
// Optional read-only regression for imported workspaces retaining historical tracks.
static void importedWorkspaceTracks(const QString& project) {
    if (project.isEmpty()) return;
    DataService service;std::string error;
    CHECK(service.openProjectReadOnly(QDir(project).filePath("artifacts/metadata/area-model").toUtf8().toStdString(),error));
    std::vector<DataEntry> entries;CHECK(service.listData("intervals",0,entries,error));
    long long well=0;
    for (const auto& entry : entries) {
        if (entry.name!="地震小层") continue;
        IntervalTrack track;
        CHECK(service.readIntervalTrackInfo(entry.id,track,error));
        if (track.generatedSeismicSubdivision) { well=entry.wellId;break; }
    }
    CHECK(well>0);if (!well) return;
    WellPlotOptions options;options.includeLogs=false;options.includeMarkers=false;options.includePhotos=false;
    WellPlotData plot;CHECK(service.readWellPlotData(well,options,plot,error));
    CHECK(std::none_of(plot.intervals.begin(),plot.intervals.end(),[](const auto& track){return track.value.generatedSeismicSubdivision;}));
    CHECK(std::any_of(plot.intervals.begin(),plot.intervals.end(),[](const auto& track){return track.value.trackType=="地震层位";}));
    std::vector<StratigraphicTrackDescriptor> tracks;CHECK(service.listAvailableStratigraphicTracks(tracks,error));
    CHECK(std::none_of(tracks.begin(),tracks.end(),[](const auto& t){return t.trackType=="seismic_subinterval";}));
    std::cout<<"Read-only HY overlay checked for model well "<<well<<"\n";
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    importedWorkspaceTracks(qEnvironmentVariable("PALEO_DEVIATED_SECTION_PROJECT"));
    pureModel(); seismicMask(); persistence(); legacyProjectWithoutFramework();
    consumerScopedInvalidation();
    seismicStratigraphyAndQueryApis();
    strictSelectionAndBudgets();
    horizonOrderAndTimeDepthTransparency();
    normalizationDropsAveragedBacktrack();
    normalizationRejectsOriginalRepeatedTime();
    unusableTimeDepthStillReportsDroppedPoints();
    preferredTimeDepthDoesNotFallBack();
    sameNameMixedUnitsUsePerResourceConversion();
    confirmedNegatedIsNotAutoDetectedAgain();
    refreshKeepsUnmodifiedGeneratedIds();
    timeDepthBacktracksBecomeReviewIssues();
    if (failures) { std::cerr << failures << " failures\n"; return 1; }
    std::cout << "stratigraphic_framework_tests passed\n";
    return 0;
}
