#include "parsers/vdb_projection.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace paleo::data::detail {
namespace {

// Preserve each canonical wire key independently, including e.g. both density
// columns for the same A01 row. Native double fields are only populated from
// validated numeric values. The persisted VdbRecord keeps the exact token.
class SourceRecord {
public:
    explicit SourceRecord(const VdbRecord& record) {
        for (const auto& property : record.properties) {
            QByteArray json("[");
            json.append(QByteArray::fromStdString(property.valueJson)).append(']');
            values_.emplace(property.wireCode, QJsonDocument::fromJson(json).array().at(0));
        }
    }
    std::string text(std::string_view key) const {
        const auto found = values_.find(key);
        return found != values_.end() ? found->second.toString().toUtf8().toStdString() : "";
    }
    static bool isVdbNullSentinel(double v) {
        return v == -99999.0 || v == -9999.0 || v == -999.25 || v == -999.0;
    }
    double number(std::string_view key) const {
        const auto found = values_.find(key);
        if (found == values_.end()) return Missing;
        double parsed = Missing;
        if (found->second.isDouble()) {
            parsed = found->second.toDouble(Missing);
        } else if (found->second.isString()) {
            const auto trimmed = found->second.toString().trimmed();
            if (trimmed.isEmpty()) return Missing;
            bool ok = false;
            parsed = trimmed.toDouble(&ok);
            if (!ok) return Missing;
        } else {
            return Missing;
        }
        return (!std::isfinite(parsed) || isVdbNullSentinel(parsed)) ? Missing : parsed;
    }
    std::string label(const VdbRecord& record, std::string_view key) const {
        for (const auto& property : record.properties)
            if (property.wireCode == key && property.valueJson != "null")
                return property.valueJson.starts_with('"') ? text(key) : property.valueJson;
        return {};
    }
private:
    std::map<std::string_view,QJsonValue> values_;
};

std::string fieldUnit(const VdbDatasetDefinition& group, std::string_view key) {
    const auto* field = vdbStandardFieldByCode(group,key);
    if (!field) return {};
    if (!field->unit.empty()) return std::string(field->unit);
    const auto* project = vdbFieldByProjectRow(field->projectRow);
    if (!project || project->unit.find(" / ") != std::string_view::npos ||
        project->unit == "随曲线" || project->unit == "随文件") return {};
    return std::string(project->unit);
}

Measurement measurement(const VdbProperty& property, const SourceRecord& source,
                        const VdbDatasetDefinition& group) {
    Measurement value;
    value.measurementName = property.wireCode;
    value.measurementUnit = fieldUnit(group,property.wireCode);
    value.numericValue = source.number(property.wireCode);
    value.originalText = source.text(property.wireCode);
    if (value.originalText.empty()) value.originalText = property.valueJson;
    return value;
}

void fillHeader(WellDataset& well, const SourceRecord& source, const VdbDatasetDefinition& group) {
    auto& info = well.wellInfo;
    info.uwi = source.text("UWI");
    info.wellType = source.text("Well_Path_Type");
    info.fieldName = source.text("Oilfield_Name");
    info.totalDrilledDepth = source.number("Drilled_MD");
    if (std::isfinite(info.totalDrilledDepth)) well.defaultDepthInfo.depthUnit = fieldUnit(group,"Drilled_MD");
    auto& details = info.headerDetails.emplace();
    details.longitude = source.number("Longitude");
    details.latitude = source.number("Latitude");
    details.geographicUnit = fieldUnit(group,"Longitude");
    details.projectedX = source.number("X");
    details.projectedY = source.number("Y");
    // Keep the declared CRS unassigned to either pair until its role is established.
    details.declaredCrs = source.text("Horizontal_coordinate_system");
    details.declaredCoordinateUnit = source.text("Coord_Units");
    if (std::isfinite(details.projectedX) || std::isfinite(details.projectedY))
        details.projectedUnit = fieldUnit(group,"X");
    details.surfaceElevation = source.number("Surface_Elevation");
    details.kellyBushingElevation = source.number("KB");
    details.verticalReference = source.text("Elevation_datum");
    if (std::isfinite(details.surfaceElevation)) details.surfaceElevationUnit = fieldUnit(group,"Surface_Elevation");
    if (std::isfinite(details.kellyBushingElevation)) details.kellyBushingUnit = fieldUnit(group,"KB");
    details.wellCategory = source.text("Well_type");
    details.spudDate = source.text("Spud_Date");
    details.drilledDate = source.text("Drilled_Date");
    details.symbol = source.text("Symbol");
}

void addTrajectory(WellDataset& well, const SourceRecord& source, const VdbDatasetDefinition& group) {
    auto& surveys = well.wellbore.trajectories;
    if (surveys.empty()) surveys.emplace_back().surveyName = std::string(group.name);
    well.defaultDepthInfo.depthType = "MD";
    well.defaultDepthInfo.depthUnit = fieldUnit(group,"MD");
    auto& point = surveys.front().surveyPoints.emplace_back();
    point.measuredDepth = source.number("MD");
    point.inclinationDegrees = source.number("INCL");
    point.azimuthDegrees = source.number("AZIM");
    point.verticalDepth = source.number("TVD");
    point.eastOffset = source.number("DX");
    point.northOffset = source.number("DY");
    point.projectedX = source.number("Coord_X");
    point.projectedY = source.number("Coord_Y");
    point.elevation = source.number("Z");
    // A01 and A02 disagree on Hor_Branch_Num's type. Its numbered wire value
    // is kept verbatim by the exchange record instead of narrowing it to text.
}

bool exactGridNumber(const std::string& text, int& number) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(),end,number);
    return result.ec == std::errc{} && result.ptr == end && std::to_string(number) == text;
}

} // namespace

void projectVdbRecords(const VdbDatasetDefinition& group, VdbDecodedFile& file,
                       const CancelCheck& cancelled) {
    auto& model = file.model;
    std::map<std::tuple<std::string,std::string,std::string>,std::size_t> wells;
    std::map<std::pair<std::string,std::string>,std::size_t> surfaces;
    std::map<std::tuple<std::string,std::string,std::string>,std::size_t> interpretations;
    std::map<std::pair<std::size_t,std::string>,std::size_t> tracks, relations;
    std::set<std::size_t> headers;
    bool deferredSurface = false;
    for (std::size_t index = 0; index < file.records.size(); ++index) {
        if (cancelled && cancelled()) throw std::runtime_error("VdbCancelled");
        const auto& record = file.records[index];
        SourceRecord source(record);
        const int sourceRow = static_cast<int>(index + 1);
        const auto wellName = source.text("Well_Name");
        if (group.typeCode == "VDB_301" || group.typeCode == "VDB_302" || group.typeCode == "VDB_303" ||
            group.typeCode == "VDB_304" || group.typeCode == "VDB_308" || group.typeCode == "VDB_313" ||
            group.typeCode == "VDB_314" || group.typeCode == "VDB_315" || group.typeCode == "VDB_316") {
            const bool fault = group.typeCode == "VDB_301" || group.typeCode == "VDB_302" ||
                               group.typeCode == "VDB_303" || group.typeCode == "VDB_304";
            const bool boundary = group.typeCode == "VDB_308";
            const bool line2D = group.typeCode == "VDB_303" || group.typeCode == "VDB_304" ||
                                group.typeCode == "VDB_315" || group.typeCode == "VDB_316";
            const bool depthDomain = group.typeCode == "VDB_302" || group.typeCode == "VDB_304" ||
                                     group.typeCode == "VDB_314" || group.typeCode == "VDB_316";
            auto name = source.text(fault || boundary ? "Fault_Name" : "Strata_Name");
            auto survey = source.text("Survey_Name");
            auto line = source.text("Line_Name");
            auto [it,added] = interpretations.try_emplace({survey,name,line},model.seismicInterpretations.size());
            if (added) {
                auto& item = model.seismicInterpretations.emplace_back();
                item.kind = fault ? SeismicInterpretationKind::Fault : boundary ?
                    SeismicInterpretationKind::FaultBoundary : SeismicInterpretationKind::Horizon;
                item.dimension = boundary ? SeismicDimension::Unknown : line2D ?
                    SeismicDimension::Line2D : SeismicDimension::Survey3D;
                item.domain = boundary ? SeismicVerticalDomain::Unknown : depthDomain ?
                    SeismicVerticalDomain::Depth : SeismicVerticalDomain::Time;
                item.name = name;
                item.surveyName = survey;
                item.coordinateUnit = fieldUnit(group,"X");
                item.verticalUnit = fieldUnit(group,"Z");
            }
            auto& point = model.seismicInterpretations[it->second].points.emplace_back();
            if (line2D) {
                point.lineName = line;
                point.cdp = source.label(record,"Trace");
                point.inlineLabel = source.label(record,"Inline");
                point.crosslineLabel = source.label(record,
                    group.typeCode == "VDB_315" || group.typeCode == "VDB_316" ? "Xline" : "Crossline");
            } else if (!boundary) {
                point.inlineLabel = source.label(record,"Inline");
                point.crosslineLabel = source.label(record,"Crossline");
            }
            point.stickLabel = source.label(record,"Index");
            point.x = source.number("X");
            point.y = source.number("Y");
            point.longitude = source.number("Longitude");
            point.latitude = source.number("Latitude");
            if (!boundary) {
                if (depthDomain) point.zDepth = source.number("Z");
                else point.zTime = source.number("Z");
            }
        }
        if (group.typeCode == "VDB_313") {
            int in = 0, cross = 0;
            if (!exactGridNumber(source.text("Inline"),in) || !exactGridNumber(source.text("Crossline"),cross)) {
                // A numeric host index cannot carry the distinct source label "001".
                deferredSurface = true;
                continue;
            }
            const auto name = source.text("Strata_Name");
            auto [it,inserted] = surfaces.try_emplace({source.text("Survey_Name"),name},model.horizons.size());
            if (inserted) {
                auto& horizon = model.horizons.emplace_back();
                horizon.horizonName = name;
                horizon.timeUnit = fieldUnit(group,"Z");
                horizon.sourceFile = model.path;
            }
            auto& point = model.horizons[it->second].points.emplace_back();
            point.inlineNumber = in;
            point.crosslineNumber = cross;
            point.x = source.number("X");
            point.y = source.number("Y");
            point.zTime = source.number("Z");
            continue;
        }
        if (wellName.empty()) continue;
        const auto boreName = source.text("Wellbore_Name");
        auto [owner,inserted] = wells.try_emplace({wellName,boreName,source.text("UWI")},model.wells.size());
        if (inserted) {
            auto& well = model.wells.emplace_back();
            well.wellInfo.wellName = wellName;
            well.wellbore.wellboreName = boreName; // No "main bore" default for an absent source identity.
            well.sourceFiles.push_back(model.path);
        }
        auto& well = model.wells[owner->second];
        if (group.typeCode == "VDB_1") {
            if (!headers.insert(owner->second).second) throw std::runtime_error("VdbDuplicateWellHeader");
            fillHeader(well,source,group);
        } else if (group.typeCode == "VDB_4") {
            addTrajectory(well,source,group);
        } else if (group.typeCode == "VDB_16") {
            const auto name = source.text("TD_NAME");
            auto [it,added] = relations.try_emplace({owner->second,name},well.timeDepthRelations.size());
            if (added) {
                auto& table = well.timeDepthRelations.emplace_back();
                table.relationName = name;
                table.depthInfo.depthType = "MD";
                table.depthInfo.depthUnit = fieldUnit(group,"MD");
                table.timeType = "TWT";
                table.timeUnit = fieldUnit(group,"TWT");
                table.positionDepthInfo.depthType = "TVDSS";
                table.positionDepthInfo.depthUnit = fieldUnit(group,"TVDSS");
                table.sourceFile = model.path;
            }
            auto& point = well.timeDepthRelations[it->second].depthTimePairs.emplace_back();
            point.depthValue = source.number("MD");
            point.timeValue = source.number("TWT");
            point.z = source.number("TVDSS");
            point.verticalDepth = source.number("TVD");
        } else if (group.typeCode == "VDB_3" || group.typeCode == "VDB_8" || group.typeCode == "VDB_10" ||
                   group.typeCode == "VDB_15" || group.typeCode == "VDB_17") {
            const bool strata = group.typeCode == "VDB_3";
            const auto name = strata ? source.text("STRATA_LEVEL") : std::string(group.name);
            auto& allTracks = well.wellbore.intervalTracks;
            auto [it,added] = tracks.try_emplace({owner->second,name},allTracks.size());
            if (added) {
                auto& track = allTracks.emplace_back();
                track.trackName = name;
                track.trackType = std::string(group.name);
                track.sourceFile = model.path;
                track.depthInfo.depthType = "MD";
                track.depthInfo.depthUnit = fieldUnit(group,strata ? "MD" : "Top_MD");
            }
            auto& interval = allTracks[it->second].intervals.emplace_back();
            interval.sourceRow = sourceRow;
            interval.faciesType = source.text("Facies_Name");
            interval.intervalName = source.text("Strata_Name");
            if (group.typeCode == "VDB_8") interval.intervalName = source.text("Layer_Name");
            if (group.typeCode == "VDB_15") interval.intervalName = source.text("Lithology");
            if (group.typeCode == "VDB_17") interval.intervalName = interval.faciesType;
            interval.topDepth = source.number(strata ? "MD" : "Top_MD");
            interval.bottomDepth = source.number("Bottom_MD");
            interval.topTvd = source.number(strata ? "TOP_TVD" : "Top_TVD");
            interval.bottomTvd = source.number("Bottom_TVD");
            for (const auto& property : record.properties) {
                if (!property.projectRow || property.wireCode == "Well_Name" || property.wireCode == "Wellbore_Name") continue;
                interval.properties.push_back(measurement(property,source,group));
            }
        } else if (group.typeCode == "VDB_7" || group.typeCode == "VDB_11" || group.typeCode == "VDB_2034" ||
                   group.typeCode == "VDB_6" || group.typeCode == "VDB_18") {
            auto& tables = well.wellbore.sampleTables;
            if (tables.empty()) {
                auto& table = tables.emplace_back();
                table.tableName = std::string(group.name);
                table.sourceFile = model.path;
            }
            auto& sample = tables.front().samples.emplace_back();
            sample.sampleType = std::string(group.name);
            sample.sampleNumber = source.text("Sample_No");
            sample.sourceRange = std::to_string(sourceRow);
            sample.topDepth = source.number("Top_MD");
            sample.bottomDepth = source.number("Bottom_MD");
            std::string depthField = "Top_MD";
            if (group.typeCode == "VDB_2034" && !std::isfinite(sample.topDepth) && !std::isfinite(sample.bottomDepth)) {
                const double sampleDepth = source.number("Sample_Depth");
                if (std::isfinite(sampleDepth)) {
                    sample.topDepth = sample.bottomDepth = sampleDepth;
                    depthField = "Sample_Depth";
                }
            }
            const bool pointSample = !std::isfinite(sample.topDepth) && !std::isfinite(sample.bottomDepth)
                                     && std::isfinite(source.number("MD"));
            if (pointSample) {
                sample.topDepth = sample.bottomDepth = source.number("MD");
                depthField = "MD";
            }
            if (std::isfinite(sample.topDepth) || std::isfinite(sample.bottomDepth)) {
                well.defaultDepthInfo.depthType = "MD";
                well.defaultDepthInfo.depthUnit = fieldUnit(group,depthField);
            }
            for (const auto& property : record.properties) {
                if (property.wireCode == "Well_Name") continue;
                if (!property.projectRow && !(group.typeCode == "VDB_2034" && property.wireCode == "Sample_Depth")) continue;
                sample.measurements.push_back(measurement(property,source,group));
            }
        }
    }
    if (deferredSurface)
        model.issues.push_back({"VDB_GRID_LABEL_PRESERVED","测线编号在转为整数时会丢失来源表达，保留原始记录。","","",0,false});
    if (group.typeCode == "VDB_16")
        model.issues.push_back({"VDB_TIME_DEPTH_REFERENCE_UNKNOWN","MD、TVDSS 和双程时间分别保留；缺少已确认的深度起算面、时间零点或原始符号约定。","","",0,false});
    if (group.typeCode == "VDB_308")
        model.issues.push_back({"VDB_BOUNDARY_TOPOLOGY_UNKNOWN","保留原始点顺序及标记；多边形环、闭合规则和垂向域待确认。","","",0,false});
}

} // namespace paleo::data::detail
