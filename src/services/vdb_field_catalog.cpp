#include "paleo_data/vdb_field_catalog.h"

#include <iterator>

namespace paleo::data {
namespace {

using Format = VdbFileFormat;
using Shape = VdbValueShape;
using Requirement = VdbRequirement;
using Status = VdbMappingStatus;

constexpr VdbDatasetDefinition kDatasets[] = {
    {"wellHead", "井头信息", "VDB_1", "井筒", 4, 21, 2,
     {Format::Json, Format::Json, Format::Json}},
    {"drillingBasics", "钻井基础", "", "井筒", 22, 23, 0,
     {Format::Json, Format::Json, Format::Json}},
    {"wellStratigraphy", "井分层", "VDB_3", "井筒", 24, 35, 4,
     {Format::Json, Format::Json, Format::Json}},
    {"wellTrajectory", "井斜数据", "VDB_4", "井筒", 36, 48, 3,
     {Format::Json, Format::Json, Format::Json}},
    {"coring", "取心信息", "VDB_7", "井筒", 49, 56, 20,
     {Format::Json, Format::Json, Format::Json}},
    {"coreProperties", "岩心物性分析", "VDB_11", "井筒", 57, 67, 22,
     {Format::Json, Format::Json, Format::Json}},
    {"mercuryInjection", "压汞法毛管压力实验基础表", "VDB_2034", "井筒", 68, 76, 175,
     {Format::Json, Format::Json, Format::Json}},
    {"sidewallCore", "井壁取心", "VDB_6", "井筒", 77, 80, 21,
     {Format::Json, Format::Json, Format::Json}},
    {"timeDepth", "时深关系", "VDB_16", "井筒", 81, 90, 8,
     {Format::Json, Format::Json, Format::Json}},
    {"wellLogs", "测井曲线", "VDB_5", "井筒", 91, 97, 45,
     {Format::Las, Format::Las, Format::OriginalLas}},
    {"logInterpretation", "测井解释", "VDB_8", "井筒", 98, 102, 10,
     {Format::Json, Format::Json, Format::Json}},
    {"mudLogInterpretation", "录井解释", "VDB_10", "井筒", 103, 108, 11,
     {Format::Json, Format::Json, Format::Json}},
    {"cuttingsLog", "岩屑录井", "VDB_18", "井筒", 109, 112, 15,
     {Format::Json, Format::Json, Format::Json}},
    {"lithologyProfile", "岩性剖面", "VDB_15", "井筒", 113, 118, 7,
     {Format::Json, Format::Json, Format::Json}},
    {"timeFault3D", "断层_时间域_3D", "VDB_301", "地震工区", 119, 126, 64,
     {Format::Json, Format::Json, Format::Json}},
    {"timeFault2D", "断层_时间域_2D", "VDB_303", "地震工区", 127, 133, 66,
     {Format::Json, Format::Json, Format::Json}},
    {"faultPolygon", "断层多边形", "VDB_308", "地震工区", 134, 134, 68,
     {Format::Json, Format::Unspecified, Format::Unspecified}},
    {"timeHorizon3D", "解释层位_时间域_3D", "VDB_313", "地震工区", 135, 141, 73,
     {Format::Json, Format::Json, Format::Json}},
    {"depthHorizon3D", "解释层位_深度域_3D", "VDB_314", "地震工区", 142, 142, 74,
     {Format::Json, Format::Unspecified, Format::Unspecified}},
    {"timeHorizon2D", "解释层位_时间域_2D", "VDB_315", "地震工区", 143, 148, 71,
     {Format::Json, Format::Json, Format::Json}},
    {"depthHorizon2D", "解释层位_深度域_2D", "VDB_316", "地震工区", 149, 159, 72,
     {Format::Json, Format::Json, Format::Json}},
    {"depthFault3D", "断层_深度域_3D", "VDB_302", "地震工区", 160, 169, 65,
     {Format::Json, Format::Json, Format::Json}},
    {"depthFault2D", "断层_深度域_2D", "VDB_304", "地震工区", 170, 181, 67,
     {Format::Json, Format::Json, Format::Json}},
    {"seismicWavelet", "地震子波", "VDB_2268", "地震工区", 182, 199, 84,
     {Format::Json, Format::Json, Format::Json}},
    {"seismicVolume3D", "地震数据体_3D", "VDB_2067", "地震工区", 200, 205, 85,
     {Format::SegY, Format::SegY, Format::OriginalSegY}},
    {"wellFacies", "单井相", "VDB_17", "井筒", 206, 212, 9,
     {Format::Json, Format::Unspecified, Format::Json}},
    {"sedimentaryFacies", "沉积相", "VDB_504", "地震工区", 213, 217, 63,
     {Format::Unspecified, Format::Unspecified, Format::Unspecified}},
    {"faciesEvidence", "单井相证据表", "", "井筒", 218, 224, 0,
     {Format::Json, Format::Unspecified, Format::Json}},
    {"horizonGridTime", "层位网格_时间域", "VDB_305", "地震工区", 225, 233, 69,
     {Format::ZmapGrid, Format::ZmapGrid, Format::OriginalZmapGrid}},
    {"horizonGridDepth", "层位网格_深度域", "VDB_306", "地震工区", 234, 242, 70,
     {Format::ZmapGrid, Format::ZmapGrid, Format::OriginalZmapGrid}},
    {"exchangeMetadata", "交换对象与资源绑定", "", "接口元数据", 243, 250, 0,
     {Format::Json, Format::Json, Format::Json}},
};

constexpr VdbFieldDefinition kFields[] = {
    // 井头信息  (A01 4–21)
    {4, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "钻井基础数据表", ""},
    {5, "wellboreName", "井筒名称", "WellboreData.wellboreName", "Wellbore_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {6, "uwi", "井唯一标识", "", "UWI", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {7, "wellPathType", "井型", "WellInfo.wellType", "Well_Path_Type", Shape::Text, Requirement::Optional, -1, -1, "", "", "", "dev_com_well_basic_data_well_path_type_code"},
    {8, "wellType", "井别", "", "Well_type", Shape::Text, Requirement::Pending, -1, -1, "", "", "", ""},
    {9, "drilledDepth", "完钻井深", "WellInfo.totalDrilledDepth", "Drilled_MD", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "", "", ""},
    {10, "surfaceElevation", "地面海拔", "", "Surface_Elevation", Shape::Number, Requirement::Unspecified, -1, 2, "m", "", "", ""},
    {11, "kellyBushingElevation", "补心海拔", "", "KB", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "", "", ""},
    {12, "longitude", "井口经度", "WellInfo.wellheadX", "Longitude", Shape::Number, Requirement::Conditional, -1, -1, "°", "EPSG:4326（示例）", "", ""},
    {13, "latitude", "井口纬度", "WellInfo.wellheadY", "Latitude", Shape::Number, Requirement::Conditional, -1, -1, "°", "EPSG:4326（示例）", "", ""},
    {14, "projectedX", "井口投影 X", "WellInfo.wellheadX", "X", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "项目已确认 EPSG / WKT", "", ""},
    {15, "projectedY", "井口投影 Y", "WellInfo.wellheadY", "Y", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "项目已确认 EPSG / WKT", "", ""},
    {16, "horizontalCrs", "水平坐标系", "WellInfo.coordinateSystem", "Horizontal_coordinate_system", Shape::Text, Requirement::Conditional, -1, -1, "", "EPSG / WKT", "", ""},
    {17, "coordinateUnit", "坐标单位", "WellInfo.coordinateUnit", "Coord_Units", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {18, "oilfieldName", "油田名称", "WellInfo.fieldName", "Oilfield_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {19, "spudDate", "开钻日期", "", "Spud_Date", Shape::Date, Requirement::Optional, -1, -1, "", "", "", ""},
    {20, "drilledDate", "完钻日期", "", "Drilled_Date", Shape::Date, Requirement::Optional, -1, -1, "", "", "", ""},
    {21, "wellSymbol", "井口符号", "", "Symbol", Shape::Text, Requirement::Pending, -1, -1, "", "", "", ""},
    // 钻井基础  (A01 22–23)
    {22, "wellName", "井名", "", "well_name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {23, "plannedVerticalDepth", "设计井深（垂）", "", "budgeted_tvd", Shape::Number, Requirement::Unspecified, -1, 2, "m", "", "", ""},
    // 井分层  (A01 24–35)
    {24, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "地质分层数据表", ""},
    {25, "wellboreName", "井筒名称", "WellboreData.wellboreName", "Wellbore_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {26, "strataName", "地层／层位名称", "GeologicalInterval.intervalName / Marker.markerName", "Strata_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", "dev_com_formation_div_strata_name"},
    {27, "topMeasuredDepth", "层顶测深", "GeologicalInterval.topDepth / Marker.depthValue", "Top_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", "dev_com_formation_div_strata_top_md"},
    {28, "bottomMeasuredDepth", "层底测深", "GeologicalInterval.bottomDepth", "Bottom_MD", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "", "", "dev_com_formation_div_strata_bottom_md"},
    {29, "topVerticalDepth", "顶界垂深", "GeologicalInterval.topTvd", "TOP_TVD", Shape::Number, Requirement::Optional, -1, -1, "m / ft", "", "", "dev_com_formation_div_strata_top_tvd"},
    {30, "bottomVerticalDepth", "底界垂深", "GeologicalInterval.bottomTvd", "Bottom_TVD", Shape::Number, Requirement::Optional, -1, -1, "m / ft", "", "", "dev_com_formation_div_strata_bottom_tvd"},
    {31, "strataLevel", "层位级别", "IntervalTrack.trackName（辅助信息）", "STRATA_LEVEL", Shape::Text, Requirement::Pending, -1, -1, "", "", "", ""},
    {32, "strataContact", "地层接触关系", "GeologicalInterval.topUnconformity / bottomUnconformity", "Strata_Contact", Shape::Enumeration, Requirement::Optional, -1, -1, "", "", "", ""},
    {33, "measuredThickness", "斜厚", "GeologicalInterval.bottomDepth − topDepth", "Measure_Thickness", Shape::Number, Requirement::Optional, -1, -1, "m / ft", "", "", ""},
    {34, "verticalThickness", "垂厚", "GeologicalInterval.bottomTvd − topTvd", "Vertical_Thickness", Shape::Number, Requirement::Optional, -1, -1, "m / ft", "", "", ""},
    {35, "bottomNotPenetrated", "底部未钻穿", "GeologicalInterval.bottomNotPenetrated", "待确认", Shape::Enumeration, Requirement::Conditional, -1, -1, "", "", "", ""},
    // 井斜数据  (A01 36–48)
    {36, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "测斜数据", ""},
    {37, "wellboreName", "井筒名称", "WellboreData.wellboreName", "Wellbore_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {38, "measuredDepth", "测量深度", "SurveyPoint.measuredDepth", "MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", "rsv_deviational_survey_measure_point_md"},
    {39, "inclination", "井斜角", "SurveyPoint.inclinationDegrees", "INCL", Shape::Number, Requirement::Required, -1, -1, "°", "", "", "rsv_deviational_survey_sinc"},
    {40, "azimuth", "方位角", "SurveyPoint.azimuthDegrees", "AZIM", Shape::Number, Requirement::Required, -1, -1, "°", "", "", "rsv_deviational_survey_azimuth"},
    {41, "azimuthReference", "方位角基准", "TrajectorySurvey.azimuthReference", "待确认", Shape::Enumeration, Requirement::Conditional, -1, -1, "", "", "", ""},
    {42, "verticalDepth", "测点垂深", "", "TVD", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "", "", "rsv_deviational_survey_measure_point_tvd"},
    {43, "eastOffset", "东西向增量", "", "DX", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "", "", "rsv_deviational_survey_displacement_ew"},
    {44, "northOffset", "南北向增量", "", "DY", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "", "", "rsv_deviational_survey_displacement_ns"},
    {45, "projectedX", "测点 X", "", "Coord_X", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "项目已确认 EPSG / WKT", "", ""},
    {46, "projectedY", "测点 Y", "", "Coord_Y", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "项目已确认 EPSG / WKT", "", ""},
    {47, "elevation", "测点海拔", "", "Z", Shape::Number, Requirement::Pending, -1, -1, "m / ft", "", "", ""},
    {48, "horizontalBranch", "水平井分支", "", "Hor_Branch_Num", Shape::Text, Requirement::Pending, -1, -1, "", "", "", ""},
    // 取心信息  (A01 49–56)
    {49, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {50, "coringRun", "取芯回次 / 回次号", "", "Coring_Times", Shape::Integer, Requirement::Required, -1, -1, "", "", "", ""},
    {51, "topMeasuredDepth", "取芯顶深 / 分层顶深", "", "Top_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {52, "bottomMeasuredDepth", "取芯底深 / 分层底深", "", "Bottom_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {53, "footage", "取芯进尺", "", "Footage", Shape::Number, Requirement::Unspecified, -1, 2, "m", "", "", ""},
    {54, "yieldPercent", "收获率", "", "Yield", Shape::Number, Requirement::Unspecified, -1, 2, "%", "", "", ""},
    {55, "strataName", "地层组段", "", "Strata_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {56, "description", "岩心描述（岩性、沉积结构、沉积构造、颜色、胶结类型、含油性、化石、结核、黄铁矿及石膏等特殊矿物）", "", "Description", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 岩心物性分析  (A01 57–67)
    {57, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {58, "sampleNumber", "样品号", "", "Sample_No", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {59, "coreRun", "回次号", "", "Core_SN", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {60, "lithology", "岩性", "", "Lithology", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {61, "porosity", "孔隙度", "", "Porosity", Shape::Number, Requirement::Unspecified, -1, 2, "%", "", "", ""},
    {62, "horizontalPermeability", "渗透率（水平）", "", "Permeability", Shape::Number, Requirement::Unspecified, -1, 4, "mD", "", "", ""},
    {63, "verticalPermeability", "渗透率（垂直）", "", "Permeability_V", Shape::Number, Requirement::Unspecified, -1, 4, "mD", "", "", ""},
    {64, "oilSaturation", "含油饱和度", "", "So", Shape::Number, Requirement::Unspecified, -1, 2, "%", "", "", ""},
    {65, "waterSaturation", "含水饱和度", "", "Sw", Shape::Number, Requirement::Unspecified, -1, 2, "%", "", "", ""},
    {66, "density", "密度", "", "Rock_Density / Grain_Density", Shape::Number, Requirement::Unspecified, -1, 2, "g/cm3", "", "", ""},
    {67, "carbonateContent", "碳酸盐岩含量", "", "Carbonate", Shape::Number, Requirement::Unspecified, -1, 2, "%", "", "", ""},
    // 压汞法毛管压力实验基础表  (A01 68–76)
    {68, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {69, "sampleNumber", "样品号", "", "Sample_No", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {70, "sampleLength", "样品长度", "", "Model_Length", Shape::Number, Requirement::Unspecified, -1, 3, "cm", "", "", ""},
    {71, "sampleDiameter", "取样直径", "", "Model_Diameter", Shape::Number, Requirement::Unspecified, -1, 3, "cm", "", "", ""},
    {72, "irreducibleWaterSaturation", "束缚水饱和度", "", "Irreducible_Water_Saturation", Shape::Number, Requirement::Unspecified, -1, 4, "%", "", "", ""},
    {73, "displacementPressure", "排驱压力", "", "Displacement_Pressure", Shape::Number, Requirement::Unspecified, -1, 4, "MPa", "", "", ""},
    {74, "poreThroatRadius", "孔喉半径（压汞）", "", "Mean_Pore_Throat_Radius / Median_Pore_Throat_Radius", Shape::Number, Requirement::Unspecified, -1, 4, "μm", "", "", ""},
    {75, "analysisUnit", "测试单位", "", "Analysis_Unit", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {76, "analysisDate", "测试日期", "", "Analysis_Date", Shape::Date, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 井壁取心  (A01 77–80)
    {77, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {78, "measuredDepth", "实测深度", "", "MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {79, "lithology", "岩性定名", "", "Lithology", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {80, "description", "壁芯描述（颜色、粒度、成分、结构、构造、胶结物、含油性……）", "", "Core_Description", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 时深关系  (A01 81–90)
    {81, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "时深关系表", ""},
    {82, "name", "时深表名称", "TimeDepthTable.relationName", "TD_NAME", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {83, "measuredDepth", "测量深度", "TimeDepthPoint.depthValue", "MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", "exp_t2d_table_Depth"},
    {84, "twoWayTime", "双程时间", "TimeDepthPoint.timeValue", "TWT", Shape::Number, Requirement::Required, -1, -1, "ms / s", "", "", "exp_t2d_table_TWT"},
    {85, "subseaVerticalDepth", "海拔垂深", "TimeDepthPoint.z + TimeDepthTable.positionDepthInfo", "TVDSS", Shape::Number, Requirement::Conditional, -1, -1, "m / ft", "", "", ""},
    {86, "depthConvention", "深度类型／单位／起算面", "TimeDepthTable.depthInfo", "待确认", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {87, "timeUnit", "时间单位", "TimeDepthTable.timeUnit", "待确认", Shape::Enumeration, Requirement::Required, -1, -1, "", "", "", ""},
    {88, "timeType", "时间类型", "TimeDepthTable.timeType", "待确认", Shape::Enumeration, Requirement::Required, -1, -1, "", "", "", ""},
    {89, "timeReference", "时间零点", "TimeDepthTable.timeReference", "待确认", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {90, "timeSign", "原始时间符号约定", "TimeDepthTable.timeSign", "待确认", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    // 测井曲线  (A01 91–97)
    {91, "originalFile", "测井曲线原文件", "LogSet.sourceFile / 来源文件", "—（文件）", Shape::File, Requirement::Required, -1, -1, "", "", "测井曲线预处理成果数据体", ""},
    {92, "logSetName", "曲线组名 / 测井曲线名称", "LogSet.logSetName", "—（LAS 内部）", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {93, "mnemonic", "曲线助记码", "LogCurve.curveName", "—（LAS 内部）", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {94, "curveUnit", "曲线单位 / 测井曲线单位", "LogCurve.curveUnit", "—（LAS 内部）", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {95, "depthAxis", "采样深度", "SamplingAxis.depthValues", "—（LAS 内部）", Shape::NumberArray, Requirement::Required, -1, -1, "m / ft", "", "", ""},
    {96, "rawSamples", "原始样点与空值 / 测井曲线空值", "LogCurve.sampleValues", "—（LAS 内部）", Shape::NumberArray, Requirement::Required, -1, -1, "随曲线", "", "", ""},
    {97, "processedSamples", "处理后曲线", "readLogSet(processed=true) / readCurveWindow", "待确认", Shape::NumberArray, Requirement::Pending, -1, -1, "随曲线", "", "", ""},
    // 测井解释  (A01 98–102)
    {98, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "可研单井测井解释成果表", ""},
    {99, "layerName", "解释层名", "GeologicalInterval.intervalName", "Strata_Name / Layer_Name", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {100, "topMeasuredDepth", "顶深", "GeologicalInterval.topDepth", "Top_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", ""},
    {101, "bottomMeasuredDepth", "底深", "GeologicalInterval.bottomDepth", "Bottom_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", ""},
    {102, "conclusion", "解释结论", "GeologicalInterval.properties", "Conclusion", Shape::Extension, Requirement::Conditional, -1, -1, "", "", "", ""},
    // 录井解释  (A01 103–108)
    {103, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {104, "topMeasuredDepth", "顶深", "", "Top_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {105, "bottomMeasuredDepth", "底深", "", "Bottom_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {106, "strataName", "层位", "", "Strata_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {107, "lithology", "岩性", "", "Lithology", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {108, "description", "描述（岩性定名、颜色、粒度、成分、结构、构造、胶结物、分选、磨圆……）", "", "Lith_Desc", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 岩屑录井  (A01 109–112)
    {109, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {110, "topMeasuredDepth", "顶深", "", "Top_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {111, "bottomMeasuredDepth", "底深", "", "Bottom_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {112, "oilBearing", "含油性", "", "Oil_bearing", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 岩性剖面  (A01 113–118)
    {113, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "预探井岩性数据表", ""},
    {114, "lithology", "岩性名称", "GeologicalInterval.intervalName", "Lithology", Shape::Text, Requirement::Required, -1, -1, "", "", "", "exp_explor_well_litho_datatbl_LITH_Name"},
    {115, "topMeasuredDepth", "顶深", "GeologicalInterval.topDepth", "Top_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", "exp_explor_well_litho_datatbl_Top_Depth"},
    {116, "bottomMeasuredDepth", "底深", "GeologicalInterval.bottomDepth", "Bottom_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", "exp_explor_well_litho_datatbl_Bottom_Depth"},
    {117, "bedding", "层理构造", "GeologicalInterval.properties", "Bedding", Shape::Extension, Requirement::Optional, -1, -1, "", "", "", ""},
    {118, "color", "颜色", "GeologicalInterval.properties", "Color", Shape::Extension, Requirement::Optional, -1, -1, "", "", "", ""},
    // 断层_时间域_3D  (A01 119–126)
    {119, "surveyName", "测网名称", "", "Survey_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {120, "faultName", "断层名", "", "Fault_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {121, "stickIndex", "断层棒标记", "", "Index", Shape::Number, Requirement::Required, -1, -1, "", "", "", ""},
    {122, "inlineNumber", "inline", "", "Inline", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {123, "crosslineNumber", "Xline", "", "Crossline", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {124, "x", "X坐标", "", "X", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {125, "y", "Y坐标", "", "Y", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {126, "twoWayTime", "双程旅行时TWT", "", "Z", Shape::Number, Requirement::Required, -1, 2, "ms", "", "", ""},
    // 断层_时间域_2D  (A01 127–133)
    {127, "lineName", "测线名", "", "Line_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {128, "faultName", "断层名", "", "Fault_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {129, "stickIndex", "断层棒标记", "", "Index", Shape::Integer, Requirement::Required, -1, -1, "", "", "", ""},
    {130, "cdp", "cdp号", "", "Trace", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {131, "x", "X坐标", "", "X", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {132, "y", "Y坐标", "", "Y", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {133, "twoWayTime", "双程旅行时TWT", "", "Z", Shape::Number, Requirement::Required, -1, 2, "ms", "", "", ""},
    // 断层多边形  (A01 134–134)
    {134, "boundary", "断层多边形", "", "按启用数据集确认", Shape::Geometry, Requirement::Pending, -1, -1, "", "", "", ""},
    // 解释层位_时间域_3D  (A01 135–141)
    {135, "strataName", "层位名称", "SeismicHorizon.horizonName", "Strata_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "油气田_解释层位_时间域_3D", "YQT_SJYSWDZCWJS_Strata_Name"},
    {136, "surveyName", "测网名称 / 所属地震体（调查名称）", "SeismicHorizon.parentVolumeId", "Survey_Name", Shape::IdOrText, Requirement::Required, -1, -1, "", "", "", "YQT_SJYSWDZCWJS_Survey_Name"},
    {137, "inlineNumber", "主测线", "SeismicHorizonPoint.inlineNumber", "Inline", Shape::Integer, Requirement::Required, -1, -1, "", "", "", "YQT_SJYSWDZCWJS_Inline"},
    {138, "crosslineNumber", "联络测线", "SeismicHorizonPoint.crosslineNumber", "Crossline", Shape::Integer, Requirement::Required, -1, -1, "", "", "", "YQT_SJYSWDZCWJS_Crossline"},
    {139, "horizontalX", "平面 X／经度", "SeismicHorizonPoint.x", "X / Longitude", Shape::Number, Requirement::Conditional, -1, -1, "m / ft / °", "已确认 EPSG / WKT", "", ""},
    {140, "horizontalY", "平面 Y／纬度", "SeismicHorizonPoint.y", "Y / Latitude", Shape::Number, Requirement::Conditional, -1, -1, "m / ft / °", "已确认 EPSG / WKT", "", ""},
    {141, "time", "Z 时间值", "SeismicHorizonPoint.zTime", "Z", Shape::Number, Requirement::Required, -1, 2, "ms / s", "", "", "YQT_SJYSWDZCWJS_Z_value"},
    // 解释层位_深度域_3D  (A01 142–142)
    {142, "depth", "深度域层位的 Z", "", "Z", Shape::Number, Requirement::Required, -1, 2, "m", "", "待确认", ""},
    // 解释层位_时间域_2D  (A01 143–148)
    {143, "lineName", "测线名", "", "Line_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {144, "cdp", "CDP号", "", "Trace", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {145, "strataName", "层位名称", "", "Strata_Name", Shape::Text, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {146, "twoWayTime", "双程旅行时TWT", "", "Z", Shape::Number, Requirement::Required, -1, 2, "ms", "", "", ""},
    {147, "x", "X坐标", "", "X", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    {148, "y", "Y坐标", "", "Y", Shape::Number, Requirement::Unspecified, -1, -1, "", "", "", ""},
    // 解释层位_深度域_2D  (V2 149–159)
    {149, "strataName", "层位名称", "SeismicHorizon.horizonName", "Strata_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {150, "longitude", "经度", "SeismicHorizonPoint.longitude", "Longitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {151, "latitude", "纬度", "SeismicHorizonPoint.latitude", "Latitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {152, "depth", "深度域Z值", "SeismicHorizonPoint.zDepth", "Z", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {153, "lineId", "线号", "SeismicHorizon2D.lineId", "Line", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {154, "traceNumber", "CDP号", "SeismicHorizonPoint.traceNumber", "Trace", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {155, "lineName", "测线名", "SeismicHorizon2D.lineName", "Line_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {156, "crosslineNumber", "联络测线", "SeismicHorizonPoint.crosslineNumber", "Xline", Shape::Number, Requirement::Optional, -1, -1, "", "", "", ""},
    {157, "inlineNumber", "主测线", "SeismicHorizonPoint.inlineNumber", "Inline", Shape::Number, Requirement::Optional, -1, -1, "", "", "", ""},
    {158, "y", "Y坐标", "SeismicHorizonPoint.y", "Y", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    {159, "x", "X坐标", "SeismicHorizonPoint.x", "X", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    // 断层_深度域_3D  (V2 160–169)
    {160, "faultName", "断层名", "SeismicFault.faultName", "Fault_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {161, "stickIndex", "断层棒标记", "SeismicFault.faultIndex", "Index", Shape::Integer, Requirement::Required, -1, -1, "", "", "", ""},
    {162, "longitude", "经度", "SeismicFaultPoint.longitude", "Longitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {163, "latitude", "纬度", "SeismicFaultPoint.latitude", "Latitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {164, "depth", "深度域Z值", "SeismicFaultPoint.zDepth", "Z", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {165, "inlineNumber", "主测线", "SeismicFaultPoint.inlineNumber", "Inline", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {166, "crosslineNumber", "联络测线", "SeismicFaultPoint.crosslineNumber", "Crossline", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {167, "surveyName", "测网名称", "SeismicFault.surveyName", "Survey_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {168, "x", "X坐标", "SeismicFaultPoint.x", "X", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    {169, "y", "Y坐标", "SeismicFaultPoint.y", "Y", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    // 断层_深度域_2D  (V2 170–181)
    {170, "longitude", "经度", "SeismicFaultPoint.longitude", "Longitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {171, "latitude", "纬度", "SeismicFaultPoint.latitude", "Latitude", Shape::Number, Requirement::Required, -1, 6, "°", "已确认 EPSG / WKT", "", ""},
    {172, "depth", "深度域Z值", "SeismicFaultPoint.zDepth", "Z", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {173, "lineId", "线号", "SeismicFault2D.lineId", "Line", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {174, "traceNumber", "CDP号", "SeismicFaultPoint.traceNumber", "Trace", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {175, "faultName", "断层名", "SeismicFault.faultName", "Fault_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {176, "stickIndex", "断层棒标记", "SeismicFault.faultIndex", "Index", Shape::Integer, Requirement::Required, -1, -1, "", "", "", ""},
    {177, "lineName", "测线名", "SeismicFault2D.lineName", "Line_Name", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {178, "inlineNumber", "主测线", "SeismicFaultPoint.inlineNumber", "Inline", Shape::Number, Requirement::Optional, -1, -1, "", "", "", ""},
    {179, "crosslineNumber", "联络测线", "SeismicFaultPoint.crosslineNumber", "Crossline", Shape::Number, Requirement::Optional, -1, -1, "", "", "", ""},
    {180, "x", "X坐标", "SeismicFaultPoint.x", "X", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    {181, "y", "Y坐标", "SeismicFaultPoint.y", "Y", Shape::Number, Requirement::Optional, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    // 地震子波  (V2 182–199)
    {182, "waveletName", "子波名称", "SeismicWavelet.waveletName", "Wavelet_Name", Shape::Text, Requirement::Required, 100, 0, "", "", "", ""},
    {183, "waveletType", "子波类型", "SeismicWavelet.waveletType", "Wavelet_Type", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    {184, "phaseType", "相位类型", "SeismicWavelet.phaseType", "Phase_Type", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    {185, "polarity", "极性", "SeismicWavelet.polarity", "Polarity", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    {186, "description", "子波描述", "SeismicWavelet.description", "Desc", Shape::Text, Requirement::Optional, 500, 0, "", "", "", ""},
    {187, "dataSource", "数据来源", "SeismicWavelet.dataSource", "Data_Source", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    {188, "mainFrequency", "主频", "SeismicWavelet.mainFrequency", "Main_Frequency", Shape::Number, Requirement::Optional, 8, 2, "Hz", "", "", ""},
    {189, "bandwidthLow", "频带下限", "SeismicWavelet.bandwidthLow", "Bandwidth_Low", Shape::Number, Requirement::Optional, 8, 2, "Hz", "", "", ""},
    {190, "bandwidthHigh", "频带上限", "SeismicWavelet.bandwidthHigh", "Bandwidth_High", Shape::Number, Requirement::Optional, 8, 2, "Hz", "", "", ""},
    {191, "phaseAngle", "常相位角", "SeismicWavelet.phaseAngle", "Phase_Angle", Shape::Number, Requirement::Optional, 8, 2, "°", "", "", ""},
    {192, "sampleRate", "采样率", "SeismicWavelet.sampleRate", "Sample_Rate", Shape::Integer, Requirement::Required, 2, 0, "ms", "", "", ""},
    {193, "waveletLength", "子波长度", "SeismicWavelet.waveletLength", "Wavelet_Length", Shape::Integer, Requirement::Required, 5, 0, "", "", "", ""},
    {194, "amplitudeValues", "波形数组", "SeismicWavelet.amplitudeValues", "Vec_Value", Shape::Text, Requirement::Required, 2000, 0, "", "", "", ""},
    {195, "surveyName", "地震工区", "SeismicWavelet.surveyName", "Survey_Name", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    {196, "inlineNumber", "主测线号", "SeismicWavelet.inlineNumber", "InLine_no", Shape::Integer, Requirement::Optional, 5, 0, "", "", "", ""},
    {197, "crosslineNumber", "联络测线号", "SeismicWavelet.crosslineNumber", "CrossLine_No", Shape::Integer, Requirement::Optional, 5, 0, "", "", "", ""},
    {198, "cdpNumber", "CDP 号", "SeismicWavelet.cdpNumber", "CDP_No", Shape::Integer, Requirement::Optional, 5, 0, "", "", "", ""},
    {199, "wellName", "井号", "SeismicWavelet.wellName", "Welborel_No", Shape::Text, Requirement::Optional, 50, 0, "", "", "", ""},
    // 地震数据体_3D  (V2 200–205)
    {200, "originalFile", "原始地震体文件", "SeismicVolume.dataFile", "—（文件）", Shape::File, Requirement::Required, -1, -1, "", "", "待确认", ""},
    {201, "volumeName", "地震体名称", "SeismicVolume.volumeName", "待确认", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {202, "geometry", "测线范围与道数", "SeismicGeometry", "—（SEG-Y 道头）", Shape::Structure, Requirement::Conditional, -1, -1, "", "", "", ""},
    {203, "sampling", "首样时间及采样间隔", "SeismicSampling.firstTime / sampleInterval", "—（SEG-Y 文件头／道头）", Shape::Number, Requirement::Conditional, -1, -1, "ms / s", "", "", ""},
    {204, "timeConvention", "时间类型与时间零点", "SeismicSampling.timeType / timeReference", "待确认", Shape::Structure, Requirement::Conditional, -1, -1, "", "", "", ""},
    {205, "amplitudes", "振幅数组", "readSeismicTrace / readSeismicLine / readSeismicTimeSlice", "—（SEG-Y 文件体）", Shape::FloatArray, Requirement::Conditional, -1, -1, "随文件", "", "", ""},
    // 单井相  (V2 206–212)
    {206, "wellName", "井名", "WellInfo.wellName", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "待确认", ""},
    {207, "topMeasuredDepth", "井段顶深", "GeologicalInterval.topDepth", "Top_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", ""},
    {208, "bottomMeasuredDepth", "井段底深", "GeologicalInterval.bottomDepth", "Bottom_MD", Shape::Number, Requirement::Required, -1, -1, "m / ft", "", "", ""},
    {209, "faciesName", "沉积相 / 相名称", "GeologicalInterval.faciesType", "Facies_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {210, "faciesCode", "相代码", "GeologicalInterval.properties（建议）", "Facies_Code", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {211, "description", "相描述", "GeologicalInterval.properties（建议）", "Description", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {212, "schemeRevision", "成果与地层方案绑定", "SubIntervalResultBinding.schemeRevision / assetRef", "待确认", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    // 沉积相  (V2 213–217)
    {213, "strataNames", "图件关联层位", "GeologicalMap.stratigraphicNames", "Strata_Name", Shape::TextArray, Requirement::Conditional, -1, -1, "", "", "油气田_沉积相", "YQT_CWCJXFXYJJL_Strata_Name"},
    {214, "faciesName", "相带相名称", "", "Facies_Name", Shape::Text, Requirement::Pending, -1, -1, "", "", "", "YQT_CWCJXFXYJJL_Facies_Name"},
    {215, "boundaryCoordinates", "相带边界坐标", "", "Longitude / Latitude", Shape::Geometry, Requirement::Pending, -1, -1, "", "已确认 EPSG / WKT", "", ""},
    {216, "boundaryGroup", "边界分组标记", "", "Index", Shape::TextOrInteger, Requirement::Pending, -1, -1, "", "", "", "YQT_CWCJXFXYJJL_Sign_NO"},
    {217, "mapAssets", "图件及配准文件", "GeologicalMap.imagePath / georeferenceFile", "待确认", Shape::File, Requirement::Optional, -1, -1, "", "配准文件声明", "", ""},
    // 单井相证据表  (V2 218–224)
    {218, "wellName", "井号", "", "Well_Name", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {219, "topMeasuredDepth", "顶深", "", "Top_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {220, "bottomMeasuredDepth", "底深", "", "Bottom_MD", Shape::Number, Requirement::Required, -1, 2, "m", "", "", ""},
    {221, "evidenceType", "证据类型（岩心 / 井壁取心、岩屑录井、测井相、气测、成像测井、地震）", "FaciesEvidence.evidenceType", "—（需扩展）", Shape::Enumeration, Requirement::Required, 64, -1, "", "", "", ""},
    {222, "evidenceCode", "证据编号（壁心编号、岩心回次号、成像测井段号、录井照片编号）", "FaciesEvidence.evidenceCode", "—（需扩展）", Shape::Text, Requirement::Conditional, 64, -1, "", "", "", ""},
    {223, "description", "证据描述（层理类型、粒序、冲刷构造、生物扰动、化石、结核、含油性、测井曲线形态（钟形、漏斗形、箱形、指状）", "FaciesEvidence.evidenceDescription", "—（需扩展）", Shape::Text, Requirement::Required, 1000, -1, "", "", "", ""},
    {224, "logFaciesTag", "测井相标识（GR 形态、RT 形态、齿化特征）", "FaciesEvidence.logFaciesTag", "—（需扩展）", Shape::Text, Requirement::Conditional, 128, -1, "", "", "", ""},
    // 层位网格_时间域  (V2 225–233, zmap+grid)
    {225, "sourceFile", "层位网格原文件（时间域）", "HorizonGrid.sourceFile", "—（zmap+grid 文件）", Shape::File, Requirement::Required, -1, -1, "", "", "", ""},
    {226, "comments", "注释信息", "HorizonGrid.comments", "—（zmap+grid 注释行）", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {227, "headerLine1", "文件头标识与每行节点数", "HorizonGrid.headerType / nodesPerLine", "—（zmap+grid 文件头第1行）", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {228, "headerLine2", "字段宽度与缺失值定义", "HorizonGrid.fieldWidth / nullValue / nullText / decimalPlaces / startColumn", "—（zmap+grid 文件头第2行）", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {229, "gridSize", "网格行列数", "HorizonGrid.rowCount / colCount", "—（zmap+grid 文件头第3行）", Shape::IntegerArray, Requirement::Required, -1, -1, "", "", "", ""},
    {230, "gridExtent", "网格平面范围（X/Y 最小最大值）", "HorizonGrid.xMin / xMax / yMin / yMax", "—（zmap+grid 文件头第3行）", Shape::NumberArray, Requirement::Required, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    {231, "gridSpacing", "旋转角度与网格增量", "HorizonGrid.rotationAngle / dx / dy", "—（zmap+grid 文件头第4行）", Shape::Structure, Requirement::Required, -1, -1, "° / m", "", "", ""},
    {232, "dataStartMarker", "数据体起始标记", "HorizonGrid.dataStartMarker", "—（zmap+grid 数据体第1行）", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {233, "zTimeValues", "网格节点时间值数组（TWT）", "HorizonGrid.zTimeValues", "—（zmap+grid 数据体）", Shape::NumberArray, Requirement::Required, -1, 2, "ms", "", "", ""},
    // 层位网格_深度域  (V2 234–242, zmap+grid)
    {234, "sourceFile", "层位网格原文件（深度域）", "HorizonGrid.sourceFile", "—（zmap+grid 文件）", Shape::File, Requirement::Required, -1, -1, "", "", "", ""},
    {235, "comments", "注释信息", "HorizonGrid.comments", "—（zmap+grid 注释行）", Shape::Text, Requirement::Optional, -1, -1, "", "", "", ""},
    {236, "headerLine1", "文件头标识与每行节点数", "HorizonGrid.headerType / nodesPerLine", "—（zmap+grid 文件头第1行）", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {237, "headerLine2", "字段宽度与缺失值定义", "HorizonGrid.fieldWidth / nullValue / nullText / decimalPlaces / startColumn", "—（zmap+grid 文件头第2行）", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {238, "gridSize", "网格行列数", "HorizonGrid.rowCount / colCount", "—（zmap+grid 文件头第3行）", Shape::IntegerArray, Requirement::Required, -1, -1, "", "", "", ""},
    {239, "gridExtent", "网格平面范围（X/Y 最小最大值）", "HorizonGrid.xMin / xMax / yMin / yMax", "—（zmap+grid 文件头第3行）", Shape::NumberArray, Requirement::Required, -1, -1, "m", "已确认 EPSG / WKT", "", ""},
    {240, "gridSpacing", "旋转角度与网格增量", "HorizonGrid.rotationAngle / dx / dy", "—（zmap+grid 文件头第4行）", Shape::Structure, Requirement::Required, -1, -1, "° / m", "", "", ""},
    {241, "dataStartMarker", "数据体起始标记", "HorizonGrid.dataStartMarker", "—（zmap+grid 数据体第1行）", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {242, "zDepthValues", "网格节点深度值数组（Depth）", "HorizonGrid.zDepthValues", "—（zmap+grid 数据体）", Shape::NumberArray, Requirement::Required, -1, 2, "m", "", "", ""},
    // 交换对象与资源绑定  (V2 243–250)
    {243, "standardObject", "标准对象与对象类型", "宿主绑定 ↔ 工区内对象 ID", "bo / bot", Shape::Structure, Requirement::Required, -1, -1, "", "", "", ""},
    {244, "datasetId", "运行时数据集 ID", "宿主数据集映射", "typeId", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {245, "resourceId", "远端资源身份", "宿主交换记录 ↔ sourceId", "resourceId", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {246, "fileAndLogIds", "文件与状态日志", "宿主交换记录", "fileId / logId", Shape::Text, Requirement::Required, -1, -1, "", "", "", ""},
    {247, "batchIds", "上传包／推送批次", "宿主交换记录", "packageId / pushDataBachId", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {248, "sourceFingerprint", "原件指纹和来源 ID", "SourceIndexEntry.sha256 / id", "—（本地）", Shape::Text, Requirement::Conditional, -1, -1, "", "", "", ""},
    {249, "importStatus", "本地导入状态", "ParsedFile.status / ParseIssue", "—（本地）", Shape::Enumeration, Requirement::Required, -1, -1, "", "", "", ""},
    {250, "resultVersion", "平台及本地成果版本", "CatalogVersion / SubIntervalResultBinding", "待确认", Shape::Structure, Requirement::Conditional, -1, -1, "", "", "", ""},
};

// A02 井头信息; field names are in column C.
constexpr VdbStandardField kWellHeadStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 4},
    {4, "Wellbore_Name", "string", "", -1, "", 5},
    {5, "UWI", "string", "", -1, "", 6},
    {6, "Longitude", "double", "°", 6, "必填", 12},
    {7, "Latitude", "double", "°", 6, "必填", 13},
    {8, "Well_type", "string", "", -1, "", 8},
    {9, "Well_Path_Type", "string", "", -1, "", 7},
    {10, "Well_Status", "string", "", -1, "", 0},
    {11, "Symbol", "string", "", -1, "", 21},
    {12, "Water_Depth", "double", "m", 2, "", 0},
    {13, "KB", "double", "m", 2, "", 11},
    {14, "Surface_Elevation", "double", "m", 2, "", 10},
    {15, "Elevation", "double", "m", 2, "", 0},
    {16, "Elevation_datum", "string", "", -1, "", 0},
    {17, "Elevation_Units", "string", "", -1, "", 0},
    {18, "Drilled_MD", "double", "m", 2, "", 9},
    {19, "Spud_Date", "date", "", -1, "", 19},
    {20, "Drilled_Date", "date", "", -1, "", 20},
    {21, "Completion_Date", "date", "", -1, "", 0},
    {22, "X", "double", "m", 4, "", 14},
    {23, "Y", "double", "m", 4, "", 15},
    {24, "Bottom_X", "double", "m", 2, "", 0},
    {25, "Bottom_Y", "double", "m", 2, "", 0},
    {26, "Coord_Units", "string", "", -1, "", 17},
    {27, "Basin_Name", "string", "", -1, "", 0},
    {28, "Structure_Name", "string", "", -1, "", 0},
    {29, "Oilfield_Name", "string", "", -1, "", 18},
    {30, "Geographical_Location", "string", "", -1, "", 0},
    {31, "SITE_name", "string", "", -1, "", 0},
    {32, "Cost", "double", "yuan", 4, "", 0},
    {33, "Magnetic_Declination", "double", "°", 2, "", 0},
    {34, "Depth_Datum", "string", "", -1, "", 0},
    {35, "Operator_Company", "string", "", -1, "", 0},
    {36, "Horizontal_coordinate_system", "string", "", -1, "", 16},
    {37, "Layer_name", "string", "", -1, "", 0},
};

// A02 钻井基础; field names are in column C.
constexpr VdbStandardField kDrillingBasicsStandard[] = {
    {3, "well_name", "string", "", -1, "必填", 22},
    {4, "well_class", "string", "", -1, "", 0},
    {5, "coord_y", "double", "m", 4, "", 0},
    {6, "coord_x", "double", "m", 4, "", 0},
    {7, "kb", "double", "m", 2, "", 0},
    {8, "ground_elevation", "double", "m", 2, "", 0},
    {9, "water_depth", "double", "m", 1, "", 0},
    {10, "budgeted_tvd", "double", "m", 2, "", 23},
    {11, "total_depth", "double", "m", 2, "", 0},
    {12, "completion_formation", "string", "", -1, "", 0},
    {13, "drill_date", "date", "", -1, "", 0},
    {14, "finh_drill_date", "date", "", -1, "", 0},
    {15, "completion_date", "date", "", -1, "", 0},
    {16, "tech_casing_inner_diam", "double", "mm", 2, "", 0},
    {17, "casing_program", "string", "", -1, "", 0},
    {18, "tech_casing_depth", "double", "m", 2, "", 0},
    {19, "pbtd", "double", "m", 3, "", 0},
    {20, "cement_top", "double", "m", 3, "", 0},
    {21, "max_incline_azimuth", "double", "°", 2, "", 0},
    {22, "cement_quality", "string", "", -1, "", 0},
    {23, "max_incline_depth", "double", "m", 2, "", 0},
    {24, "max_hole_devi_inclination", "double", "°", 2, "", 0},
    {25, "total_horizon_displacement", "double", "m", 2, "", 0},
    {26, "marine_riser_cement_top", "double", "m", 3, "", 0},
    {27, "total_inclination", "double", "°", 2, "", 0},
    {28, "casing_inner_cement_top", "double", "m", 3, "", 0},
    {29, "tech_casing_cement_top", "double", "m", 3, "", 0},
    {30, "footage", "double", "m", 2, "", 0},
    {31, "tail_piece_cement_top", "double", "m", 3, "", 0},
    {32, "core_recovery_ratio", "double", "%", 2, "", 0},
    {33, "tatol_sidewall_core", "string", "", -1, "", 0},
    {34, "oil_bearing_wellside_coring", "string", "", -1, "", 0},
};

// A02 井分层; field names are in column C.
constexpr VdbStandardField kWellStratigraphyStandard[] = {
    {4, "Well_Name", "string", "", -1, "必填", 24},
    {5, "Wellbore_Name", "string", "", -1, "", 25},
    {6, "Strata_Name", "string", "", -1, "必填", 26},
    {7, "STRATA_LEVEL", "string", "", -1, "必填", 31},
    {8, "MD", "double", "m", 2, "", 27},
    {9, "Bottom_MD", "double", "m", 2, "必填", 28},
    {10, "True_Vertical_Depth", "double", "m", 2, "", 0},
    {11, "TOP_TVD", "double", "m", 2, "", 29},
    {12, "Bottom_TVD", "double", "m", 2, "", 30},
    {13, "Measure_Thickness", "double", "m", 2, "", 33},
    {14, "Vertical_Thickness", "double", "m", 2, "", 34},
    {15, "Strata_Contact", "string", "", -1, "", 32},
    {16, "Reflex_Duration", "double", "ms", 2, "", 0},
    {17, "SEIS_Reflector", "string", "", -1, "", 0},
    {18, "data source", "string", "", -1, "", 0},
    {19, "ELEVATION_TOP", "double", "m", 2, "", 0},
    {20, "ELEVATION_BOTTOM", "double", "m", 2, "", 0},
    {21, "Longitude", "double", "°", 6, "必填", 0},
    {22, "Latitude", "double", "°", 6, "必填", 0},
    {23, "X", "double", "m", 4, "", 0},
    {24, "Y", "double", "m", 4, "", 0},
    {25, "TVDSS", "double", "m", 4, "", 0},
    {26, "Conclusion", "string", "", -1, "", 0},
    {27, "Permeability", "double", "", 4, "", 0},
    {28, "Porosity", "double", "", 2, "", 0},
    {29, "Shale_Content", "double", "", 2, "", 0},
    {30, "So", "double", "", 2, "", 0},
    {31, "Strata_Type", "string", "", -1, "", 0},
    {32, "Oilness", "string", "", -1, "", 0},
    {33, "Lith_probabilith", "string", "", -1, "", 0},
};

// A02 井斜数据; field names are in column C.
constexpr VdbStandardField kWellTrajectoryStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 36},
    {4, "Wellbore_Name", "string", "", -1, "", 37},
    {5, "MD", "double", "m", 2, "必填", 38},
    {6, "True_Vertical_Depth", "double", "m", 2, "", 0},
    {7, "INCL", "double", "°", 6, "必填", 39},
    {8, "AZIM", "double", "°", 6, "必填", 40},
    {9, "longitude", "double", "°", 6, "", 0},
    {10, "latitude", "double", "°", 6, "", 0},
    {11, "Z", "double", "m", 2, "", 47},
    {12, "TVD", "double", "m", 2, "", 42},
    {13, "DX", "double", "m", 2, "", 43},
    {14, "DY", "double", "m", 2, "", 44},
    {15, "Dogleg", "double", "°/30m", 2, "", 0},
    {16, "ClosePlace", "double", "°", 2, "", 0},
    {17, "Displace", "double", "m", 2, "", 0},
    {18, "Coord_X", "double", "m", 3, "", 45},
    {19, "Coord_Y", "double", "m", 3, "", 46},
    {20, "Sand_Name", "string", "", -1, "", 0},
    {21, "Hor_Branch_Num", "double", "", 0, "", 48},
};

// A02 取心信息; field names are in column C.
constexpr VdbStandardField kCoringStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 49},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Strata_Name", "string", "", -1, "", 55},
    {6, "Top_MD", "double", "m", 2, "必填", 51},
    {7, "Bottom_MD", "double", "m", 2, "必填", 52},
    {8, "Core_Length", "double", "m", 2, "", 0},
    {9, "Footage", "double", "m", 2, "", 53},
    {10, "Yield", "double", "%", 2, "", 54},
    {11, "Coring_Times", "int", "", -1, "必填", 50},
    {12, "Core_LEN_Oil_Saturated", "double", "m", 2, "", 0},
    {13, "Core_LEN_Full_Oiliness", "double", "m", 2, "", 0},
    {14, "Core_LEN_Oil_Immersion", "double", "m", 2, "", 0},
    {15, "Core_LEN_Oil_Stain", "double", "m", 2, "", 0},
    {16, "Core_LEN_Oil_Trace", "double", "m", 2, "", 0},
    {17, "Core_LEN_FLUO", "double", "m", 2, "", 0},
    {18, "Core_LEN_Gas_Bearing", "double", "m", 2, "", 0},
    {19, "Core_TAL_LENGTH", "double", "m", 2, "", 0},
    {20, "NO_Show_Reservoir_Core_LEN", "double", "m", 2, "", 0},
    {21, "NO_Show_Nonreservoir_Core_LEN", "double", "m", 2, "", 0},
    {22, "Description", "string", "", -1, "", 56},
};

// A02 岩心物性分析; field names are in column C.
constexpr VdbStandardField kCorePropertiesStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 57},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Strata_Name", "string", "", -1, "", 0},
    {6, "Sample", "string", "", -1, "", 0},
    {7, "Sample_No", "string", "", -1, "", 58},
    {8, "Sample_Type", "string", "", -1, "", 0},
    {9, "Core_SN", "string", "", -1, "", 59},
    {10, "Rock_Sample_ID", "string", "", -1, "", 0},
    {11, "Sample_Orientation", "string", "", -1, "", 0},
    {12, "MD", "double", "m", 2, "必填", 0},
    {13, "Lithology", "string", "", -1, "", 60},
    {14, "LITH_Color", "string", "", -1, "", 0},
    {15, "Oiliness_Grade", "string", "", -1, "", 0},
    {16, "Grain_Density", "double", "", 2, "", 66},
    {17, "Rock_Density", "double", "g/cm3", 2, "", 66},
    {18, "Porosity", "double", "%", 2, "", 61},
    {19, "Permeability", "double", "mD", 4, "", 62},
    {20, "Permeability_V", "double", "mD", 4, "", 63},
    {21, "So", "double", "%", 2, "", 64},
    {22, "Sg", "double", "%", 2, "", 0},
    {23, "Sw", "double", "%", 2, "", 65},
    {24, "Carbonate", "double", "%", 2, "", 67},
    {25, "Overburden_Porosity", "double", "%", 3, "", 0},
    {26, "Overburden_Permeability", "double", "mD", 8, "", 0},
};

// A02 压汞法毛管压力实验基础表; field names are in column C.
constexpr VdbStandardField kMercuryInjectionStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 68},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Sample_Type", "string", "", -1, "", 0},
    {6, "Sample_Depth", "double", "m", 2, "必填", 0},
    {7, "Depth_Correction_Value", "double", "m", 2, "", 0},
    {8, "Log_Depth", "double", "m", 2, "", 0},
    {9, "Sample_No", "string", "", -1, "", 69},
    {10, "Model_Length", "double", "cm", 3, "", 70},
    {11, "Model_Diameter", "double", "cm", 3, "", 71},
    {12, "Feature_Structure_Coefficient", "double", "", 4, "", 0},
    {13, "Structure_Coefficient", "double", "", 4, "", 0},
    {14, "Sorting_Coefficient", "double", "", 4, "", 0},
    {15, "Skewness_Coefficient", "double", "", 4, "", 0},
    {16, "Variation_Coefficient", "double", "", 4, "", 0},
    {17, "Homogeneity_Coefficient", "double", "", 4, "", 0},
    {18, "Lithology_Coefficient", "double", "", 4, "", 0},
    {19, "Geometric_Factor", "double", "", 4, "", 0},
    {20, "Pc_at_Shg_50", "double", "MPa", 4, "", 0},
    {21, "Median_Pressure", "double", "MPa", 4, "", 0},
    {22, "Mercury_Withdrawal_Efficiency", "double", "%", 3, "", 0},
    {23, "Mean_Pore_Throat_Radius", "double", "μm", 4, "", 74},
    {24, "Permeability", "double", "mD", 8, "", 0},
    {25, "Porosity", "double", "%", 3, "必填", 0},
    {26, "Displacement_Pressure", "double", "MPa", 4, "", 73},
    {27, "Threshold_Pressure", "double", "MPa", 4, "", 0},
    {28, "R_at_Shg_50", "double", "μm", 4, "", 0},
    {29, "Median_Pore_Throat_Radius", "double", "μm", 4, "", 74},
    {30, "Max_Mercury_Saturation", "double", "%", 4, "", 0},
    {31, "Max_Pore_Throat_Radius", "double", "μm", 4, "", 0},
    {32, "Residual_Mercury_Saturation", "double", "%", 4, "", 0},
    {33, "Irreducible_Water_Saturation", "double", "%", 4, "", 72},
    {34, "Analysis_Date", "date", "", -1, "", 76},
    {35, "Analysis_Unit", "string", "", -1, "", 75},
    {36, "Applied_Standard", "string", "", -1, "", 0},
    {37, "Archives_Num", "String", "", -1, "", 0},
    {38, "Report_Num", "String", "", -1, "", 0},
    {39, "Remark", "String", "", -1, "", 0},
};

// A02 井壁取心; field names are in column C.
constexpr VdbStandardField kSidewallCoreStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 77},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "MD", "double", "m", 2, "必填", 78},
    {6, "Lithology_Color", "string", "", -1, "", 0},
    {7, "Oil_bearing", "string", "", -1, "", 0},
    {8, "Lithology", "string", "", -1, "", 79},
    {9, "Fluorescence_Color", "string", "", -1, "", 0},
    {10, "Coring_double", "int", "", -1, "", 0},
    {11, "LITH_Name", "string", "", -1, "", 0},
    {12, "FLUO_Area", "double", "%", 2, "", 0},
    {13, "Core_Description", "string", "", -1, "", 80},
    {14, "Remark", "string", "", -1, "", 0},
};

// A02 时深关系; field names are in column C.
constexpr VdbStandardField kTimeDepthStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 81},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "MD", "double", "m", 2, "", 83},
    {6, "TVDSS", "double", "m", 2, "必填", 85},
    {7, "TWT", "double", "ms", 4, "必填", 84},
    {8, "TVD", "double", "m", 2, "", 0},
    {9, "Original_Seismic_Data", "string", "", -1, "", 0},
    {10, "Porosity", "double", "%", 1, "", 0},
    {11, "P_wave_corr", "double", "m/s", 2, "", 0},
    {12, "LOG_DT", "double", "μs/m", 2, "", 0},
    {13, "LOG_GR", "double", "API", 2, "", 0},
    {14, "LOG_Density", "double", "g/cm³", 2, "", 0},
    {15, "X_Offset", "double", "m", 2, "", 0},
    {16, "Y_Offset", "double", "m", 2, "", 0},
    {17, "Inline", "double", "", -1, "", 0},
    {18, "Crossline", "double", "", -1, "", 0},
    {19, "TD_NAME", "string", "", -1, "", 82},
};

// A02 测井曲线; field names are in column C.
constexpr VdbStandardField kWellLogsStandard[] = {
    {3, "bot_name", "", "", -1, "", 0},
    {4, "Object_Type", "", "", -1, "", 0},
    {5, "file_name", "", "", -1, "", 0},
    {6, "file_type", "", "", -1, "", 0},
    {7, "data_source", "", "", -1, "", 0},
};

// A02 测井解释; field names are in column C.
constexpr VdbStandardField kLogInterpretationStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 98},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Layer_Name", "string", "", -1, "", 99},
    {6, "Top_MD", "double", "m", 2, "必填", 100},
    {7, "Bottom_MD", "double", "m", 2, "必填", 101},
    {8, "Conclusion", "string", "", -1, "", 102},
    {9, "Thickness_MD", "decimal", "m", 1, "", 0},
    {10, "Top_TVD", "decimal", "m", 2, "", 0},
    {11, "Bottom_TVD", "decimal", "m", 2, "", 0},
    {12, "Thickness_TVD", "decimal", "m", 1, "", 0},
    {13, "HORL_Length", "decimal", "m", 1, "", 0},
    {14, "HORL_VT", "decimal", "m", 1, "", 0},
    {15, "EFFE_MT", "decimal", "m", 1, "", 0},
    {16, "EFFE_VT", "decimal", "m", 1, "", 0},
    {17, "DT", "decimal", "μs/m", 2, "", 0},
    {18, "Mud_Content", "decimal", "%", 2, "", 0},
    {19, "Porosity", "decimal", "%", 1, "", 0},
    {20, "permeability", "decimal", "mD", 2, "", 0},
    {21, "Oil_Saturate_Content", "decimal", "%", 1, "", 0},
    {22, "Gas_Saturate_Content", "decimal", "%", 1, "", 0},
    {23, "Water_Cut_Saturate", "decimal", "%", 1, "", 0},
    {24, "data source", "string", "", -1, "", 0},
    {25, "Interpretation_SN", "string", "", -1, "", 0},
    {26, "Resistivity", "double", "Ω·m", 2, "", 0},
    {27, "Strata_Contact", "string", "", -1, "", 0},
    {28, "Reflex_Duration", "double", "ms", 2, "", 0},
    {29, "SEIS_Reflector", "string", "", -1, "", 0},
    {30, "Remark", "string", "", -1, "", 0},
    {31, "Code", "string", "", -1, "", 0},
    {32, "TOP_TVT", "decimal", "m", 2, "", 0},
    {33, "BOTTOM_TVT", "decimal", "m", 2, "", 0},
    {34, "THICKNESS_TVT", "decimal", "m", 2, "", 0},
    {35, "GR", "decimal", "API", 4, "", 0},
    {36, "CAL", "decimal", "in", 4, "", 0},
    {37, "DEN", "decimal", "g/cm3", 4, "", 0},
    {38, "CNC", "decimal", "%", 4, "", 0},
    {39, "RT", "decimal", "Ω·m", 4, "", 0},
    {40, "RXO", "decimal", "Ω·m", 4, "", 0},
    {41, "EFFE_POROSITY", "decimal", "%", 4, "", 0},
    {42, "SXO", "decimal", "%", 4, "", 0},
    {43, "EFFE_PERM", "decimal", "mD", 4, "", 0},
    {44, "HC_THICKNESS_EQUIV_HC", "decimal", "m", 2, "", 0},
    {45, "LITH", "string", "", -1, "", 0},
    {46, "INTERPRETER", "string", "", -1, "", 0},
    {47, "AUDITOR", "string", "", -1, "", 0},
    {48, "INTERP_DATE", "date", "", -1, "", 0},
};

// A02 录井解释; field names are in column C.
constexpr VdbStandardField kMudLogInterpretationStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 103},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Strata_Name", "string", "", -1, "", 106},
    {6, "Top_MD", "double", "m", 2, "必填", 104},
    {7, "Bottom_MD", "double", "m", 2, "必填", 105},
    {8, "Conclusion", "string", "", -1, "", 0},
    {9, "Lith_Desc", "string", "", -1, "", 108},
    {10, "Color", "string", "", -1, "", 0},
    {11, "Lithology", "string", "", -1, "", 107},
};

// A02 岩屑录井; field names are in column C.
constexpr VdbStandardField kCuttingsLogStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 109},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Top_MD", "double", "m", 2, "必填", 110},
    {6, "Bottom_MD", "double", "m", 2, "必填", 111},
    {7, "Oil_bearing", "string", "", -1, "", 112},
    {8, "Color", "string", "", -1, "", 0},
    {9, "Color_Code", "string", "", -1, "", 0},
    {10, "Lithology", "string", "", -1, "", 0},
    {11, "Ditch_Show", "string", "", -1, "", 0},
};

// A02 岩性剖面; field names are in column C.
constexpr VdbStandardField kLithologyProfileStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 113},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Top_MD", "double", "m", 2, "必填", 115},
    {6, "Bottom_MD", "double", "m", 2, "必填", 116},
    {7, "Oil-bearing", "string", "", -1, "", 0},
    {8, "Color", "string", "", -1, "", 118},
    {9, "Color_Code", "string", "", -1, "", 0},
    {10, "Lithology", "string", "", -1, "", 114},
    {11, "Lith_Code", "string", "", -1, "", 0},
    {12, "Content", "string", "", -1, "", 0},
    {13, "Bedding", "string", "", -1, "", 117},
    {14, "Oil_Content_Grade", "string", "", -1, "", 0},
    {15, "Grain_Size", "double", "", -1, "", 0},
    {16, "Remark", "string", "", -1, "", 0},
    {17, "Lith_Desc", "string", "", -1, "", 0},
};

// A02 断层_时间域_3D; field names are in column C.
constexpr VdbStandardField kTimeFault3DStandard[] = {
    {3, "Fault_Name", "string", "", -1, "", 120},
    {4, "Index", "double", "", -1, "必填", 121},
    {5, "Longitude", "double", "°", 6, "必填", 0},
    {6, "Latitude", "double", "°", 6, "必填", 0},
    {7, "X", "double", "", -1, "", 124},
    {8, "Y", "double", "", -1, "", 125},
    {9, "Z", "double", "ms", 2, "必填", 126},
    {10, "Inline", "string", "", -1, "", 122},
    {11, "Crossline", "string", "", -1, "", 123},
    {12, "Survey_Name", "string", "", -1, "", 119},
};

// A02 断层_时间域_2D; field names are in column C.
constexpr VdbStandardField kTimeFault2DStandard[] = {
    {3, "Longitude", "double", "°", 6, "必填", 0},
    {4, "Latitude", "double", "°", 6, "必填", 0},
    {5, "Z", "double", "ms", 2, "必填", 133},
    {6, "Line", "string", "", -1, "", 0},
    {7, "Trace", "string", "", -1, "", 130},
    {8, "Fault_Name", "string", "", -1, "", 128},
    {9, "Index", "int", "", -1, "必填", 129},
    {10, "Line_Name", "string", "", -1, "", 127},
    {11, "Inline", "double", "", -1, "", 0},
    {12, "Crossline", "double", "", -1, "", 0},
    {13, "X", "double", "", -1, "", 131},
    {14, "Y", "double", "", -1, "", 132},
};

// A02 断层多边形; field names are in column C.
constexpr VdbStandardField kFaultPolygonStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 0},
    {4, "Longitude", "double", "°", 6, "必填", 0},
    {5, "Latitude", "double", "°", 6, "必填", 0},
    {6, "Fault_Property", "string", "", -1, "", 0},
    {7, "Fault_Name", "string", "", -1, "", 0},
    {8, "Index", "int", "", -1, "必填", 0},
    {9, "X", "double", "", -1, "", 0},
    {10, "Y", "double", "", -1, "", 0},
    {11, "Z", "double", "", -1, "", 0},
};

// A02 解释层位_时间域_3D; field names are in column C.
constexpr VdbStandardField kTimeHorizon3DStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 135},
    {4, "Longitude", "double", "°", 6, "必填", 139},
    {5, "Latitude", "double", "°", 6, "必填", 140},
    {6, "Z", "double", "ms", 2, "必填", 141},
    {7, "Inline", "string", "", -1, "", 137},
    {8, "Crossline", "string", "", -1, "", 138},
    {9, "Survey_Name", "string", "", -1, "", 136},
    {10, "X", "double", "", -1, "", 139},
    {11, "Y", "double", "", -1, "", 140},
};

// A02 解释层位_深度域_3D; V2 补全版明确 Z 单位为 m（2 位小数）。
constexpr VdbStandardField kDepthHorizon3DStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 0},
    {4, "Longitude", "double", "°", 6, "必填", 0},
    {5, "Latitude", "double", "°", 6, "必填", 0},
    {6, "Z", "double", "m", 2, "必填", 142},
    {7, "Inline", "string", "", -1, "", 0},
    {8, "Crossline", "string", "", -1, "", 0},
    {9, "Survey_Name", "string", "", -1, "", 0},
    {10, "X", "double", "", -1, "", 0},
    {11, "Y", "double", "", -1, "", 0},
};

// A02 解释层位_时间域_2D; field names are in column C.
constexpr VdbStandardField kTimeHorizon2DStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 145},
    {4, "Longitude", "double", "°", 6, "必填", 0},
    {5, "Latitude", "double", "°", 6, "必填", 0},
    {6, "Z", "double", "ms", 2, "必填", 146},
    {7, "Line", "string", "", -1, "", 0},
    {8, "Trace", "string", "", -1, "", 144},
    {9, "Line_Name", "string", "", -1, "", 143},
    {10, "Xline", "double", "", -1, "", 0},
    {11, "Inline", "double", "", -1, "", 0},
    {12, "X", "double", "", -1, "", 147},
    {13, "Y", "double", "", -1, "", 148},
};

// V2 解释层位_深度域_2D (VDB_316) — 注意字段名为 Xline（非 Crossline）。
constexpr VdbStandardField kDepthHorizon2DStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 149},
    {4, "Longitude", "double", "°", 6, "必填", 150},
    {5, "Latitude", "double", "°", 6, "必填", 151},
    {6, "Z", "double", "m", 2, "必填", 152},
    {7, "Line", "string", "", -1, "", 153},
    {8, "Trace", "string", "", -1, "", 154},
    {9, "Line_Name", "string", "", -1, "", 155},
    {10, "Xline", "double", "", -1, "", 156},
    {11, "Inline", "double", "", -1, "", 157},
    {12, "Y", "double", "m", -1, "", 158},
    {13, "X", "double", "m", -1, "", 159},
};

// V2 断层_深度域_3D (VDB_302) — Index 为正整数。
constexpr VdbStandardField kDepthFault3DStandard[] = {
    {3, "Fault_Name", "string", "", -1, "", 160},
    {4, "Index", "int", "", -1, "必填", 161},
    {5, "Longitude", "double", "°", 6, "必填", 162},
    {6, "Latitude", "double", "°", 6, "必填", 163},
    {7, "Z", "double", "m", 2, "必填", 164},
    {8, "Inline", "string", "", -1, "", 165},
    {9, "Crossline", "string", "", -1, "", 166},
    {10, "Survey_Name", "string", "", -1, "", 167},
    {11, "X", "double", "m", -1, "", 168},
    {12, "Y", "double", "m", -1, "", 169},
};

// V2 断层_深度域_2D (VDB_304) — Index 为正整数。
constexpr VdbStandardField kDepthFault2DStandard[] = {
    {3, "Longitude", "double", "°", 6, "必填", 170},
    {4, "Latitude", "double", "°", 6, "必填", 171},
    {5, "Z", "double", "m", 2, "必填", 172},
    {6, "Line", "string", "", -1, "", 173},
    {7, "Trace", "string", "", -1, "", 174},
    {8, "Fault_Name", "string", "", -1, "", 175},
    {9, "Index", "int", "", -1, "必填", 176},
    {10, "Line_Name", "string", "", -1, "", 177},
    {11, "Inline", "double", "", -1, "", 178},
    {12, "Crossline", "double", "", -1, "", 179},
    {13, "X", "double", "m", -1, "", 180},
    {14, "Y", "double", "m", -1, "", 181},
};

// V2 地震子波 (VDB_2268) — 严格保留 VDB 标准表原文拼写 Welborel_No。
constexpr VdbStandardField kSeismicWaveletStandard[] = {
    {3, "Wavelet_Name", "string", "", -1, "必填", 182},
    {4, "Wavelet_Type", "string", "", -1, "", 183},
    {5, "Phase_Type", "string", "", -1, "", 184},
    {6, "Polarity", "string", "", -1, "", 185},
    {7, "Desc", "string", "", -1, "", 186},
    {8, "Data_Source", "string", "", -1, "", 187},
    {9, "Main_Frequency", "double", "Hz", 2, "", 188},
    {10, "Bandwidth_Low", "double", "Hz", 2, "", 189},
    {11, "Bandwidth_High", "double", "Hz", 2, "", 190},
    {12, "Phase_Angle", "double", "°", 2, "", 191},
    {13, "Sample_Rate", "int", "ms", 0, "必填", 192},
    {14, "Wavelet_Length", "int", "", 0, "必填", 193},
    {15, "Vec_Value", "string", "", 0, "必填", 194},
    {16, "Survey_Name", "string", "", -1, "", 195},
    {17, "InLine_no", "int", "", 0, "", 196},
    {18, "CrossLine_No", "int", "", 0, "", 197},
    {19, "CDP_No", "int", "", 0, "", 198},
    {20, "Welborel_No", "string", "", -1, "", 199},
};

// A02 单井相; field names are in column C.
constexpr VdbStandardField kWellFaciesStandard[] = {
    {3, "Well_Name", "string", "", -1, "必填", 206},
    {4, "Wellbore_Name", "string", "", -1, "", 0},
    {5, "Top_MD", "double", "m", 2, "必填", 207},
    {6, "Bottom_MD", "double", "m", 2, "必填", 208},
    {7, "Facies_Name", "string", "", -1, "必填", 209},
    {8, "Facies_Code", "", "", -1, "", 210},
    {9, "Description", "", "", -1, "", 211},
};

// A02 沉积相; field names are in column C.
constexpr VdbStandardField kSedimentaryFaciesStandard[] = {
    {3, "Strata_Name", "string", "", -1, "", 213},
    {4, "Longitude", "double", "°", 6, "必填", 215},
    {5, "Latitude", "double", "°", 6, "必填", 215},
    {6, "Facies_Name", "string", "", -1, "", 214},
    {7, "Index", "int", "", -1, "必填", 216},
};
constexpr std::span<const VdbStandardField> kStandardByDataset[] = {
    kWellHeadStandard,
    kDrillingBasicsStandard,
    kWellStratigraphyStandard,
    kWellTrajectoryStandard,
    kCoringStandard,
    kCorePropertiesStandard,
    kMercuryInjectionStandard,
    kSidewallCoreStandard,
    kTimeDepthStandard,
    kWellLogsStandard,
    kLogInterpretationStandard,
    kMudLogInterpretationStandard,
    kCuttingsLogStandard,
    kLithologyProfileStandard,
    kTimeFault3DStandard,
    kTimeFault2DStandard,
    kFaultPolygonStandard,
    kTimeHorizon3DStandard,
    kDepthHorizon3DStandard,
    kTimeHorizon2DStandard,
    kDepthHorizon2DStandard,
    kDepthFault3DStandard,
    kDepthFault2DStandard,
    kSeismicWaveletStandard,
    {}, // 地震数据体_3D
    kWellFaciesStandard,
    kSedimentaryFaciesStandard,
    {}, // 单井相证据表
    {}, // 层位网格_时间域 (zmap+grid)
    {}, // 层位网格_深度域 (zmap+grid)
    {}, // 交换对象与资源绑定
};

constexpr bool validCatalogRows() {
    int nextRow = 4;
    for (const auto& dataset : kDatasets) {
        if (dataset.firstProjectRow != nextRow || dataset.lastProjectRow < nextRow)
            return false;
        for (int row = nextRow; row <= dataset.lastProjectRow; ++row) {
            const auto& field = kFields[row - 4];
            if (field.projectRow != row || field.localKey.empty() || field.label.empty())
                return false;
        }
        nextRow = dataset.lastProjectRow + 1;
    }
    return nextRow == 251;
}
static_assert(std::size(kFields) == 247 && std::size(kDatasets) == 31);
static_assert(std::size(kStandardByDataset) == std::size(kDatasets));
static_assert(validCatalogRows());

} // namespace

std::span<const VdbDatasetDefinition> vdbDatasets() { return kDatasets; }

const VdbDatasetDefinition* vdbDatasetByCode(std::string_view typeCode) {
    if (!typeCode.empty())
        for (const auto& dataset : kDatasets)
            if (dataset.typeCode == typeCode) return &dataset;
    return nullptr;
}

const VdbDatasetDefinition* vdbDatasetByKey(std::string_view key) {
    for (const auto& dataset : kDatasets)
        if (dataset.key == key) return &dataset;
    return nullptr;
}

const VdbDatasetDefinition* vdbDatasetForProjectRow(int projectRow) {
    for (const auto& dataset : kDatasets)
        if (projectRow >= dataset.firstProjectRow && projectRow <= dataset.lastProjectRow)
            return &dataset;
    return nullptr;
}

const VdbFieldDefinition* vdbFieldByProjectRow(int projectRow) {
    if (projectRow < kFields[0].projectRow || projectRow > kFields[std::size(kFields) - 1].projectRow)
        return nullptr;
    return &kFields[projectRow - kFields[0].projectRow];
}

VdbWireFieldRule vdbWireFieldRule(const VdbStandardField& field) {
    const auto* project = vdbFieldByProjectRow(field.projectRow);
    VdbWireFieldRule rule{
        field.valueType, field.valueType.empty() ? VdbRuleSource::Unspecified : VdbRuleSource::Standard,
        field.decimals, field.decimals >= 0 ? VdbRuleSource::Standard : VdbRuleSource::Unspecified,
        field.constraint == "必填", project ? project->requirement : VdbRequirement::Unspecified
    };
    if (project && rule.valueType.empty() && project->shape == VdbValueShape::Text) {
        rule.valueType = "string";
        rule.typeSource = VdbRuleSource::Project;
    }
    if (project && rule.decimals < 0 && project->decimals >= 0) {
        rule.decimals = project->decimals;
        rule.decimalsSource = VdbRuleSource::Project;
    }
    return rule;
}

std::span<const VdbFieldDefinition> vdbFields(const VdbDatasetDefinition& dataset) {
    const auto* group = vdbDatasetByKey(dataset.key);
    if (!group) return {};
    return {vdbFieldByProjectRow(group->firstProjectRow),
            static_cast<std::size_t>(group->lastProjectRow - group->firstProjectRow + 1)};
}

std::span<const VdbStandardField> vdbStandardFields(const VdbDatasetDefinition& dataset) {
    const auto* group = vdbDatasetByKey(dataset.key);
    return group ? kStandardByDataset[group - kDatasets] : std::span<const VdbStandardField>{};
}

const VdbStandardField* vdbStandardFieldByCode(const VdbDatasetDefinition& dataset,
                                               std::string_view code) {
    for (const auto& field : vdbStandardFields(dataset))
        if (field.code == code) return &field;
    return nullptr;
}

const VdbFieldDefinition* vdbFieldByWireCode(const VdbDatasetDefinition& dataset,
                                             std::string_view code) {
    const auto* group = vdbDatasetByKey(dataset.key);
    if (!group) return nullptr;
    // A01 L27 and A02 井分层!C8 refer to the same top MD.
    if (group->typeCode == "VDB_3" && code == "Top_MD") code = "MD";
    const auto* field = vdbStandardFieldByCode(*group, code);
    return field ? vdbFieldByProjectRow(field->projectRow) : nullptr;
}

VdbDirectionDecision vdbDatasetDirection(const VdbDatasetDefinition& dataset, VdbDirection direction) {
    const auto* group = vdbDatasetByKey(dataset.key);
    const auto index = static_cast<std::size_t>(direction);
    if (!group || index >= group->formats.size()) return {Format::Unspecified, Status::InvalidInput};
    const auto format = group->formats[index];
    if (group->key == "exchangeMetadata") return {format, Status::LocalExchangeMetadata};
    if (group->typeCode.empty()) return {format, Status::MissingDatasetCode};
    if (format == Format::Unspecified) return {format, Status::FormatPending};
    return {format, Status::ModelDefined};
}

VdbDirectionDecision vdbFieldDirection(int projectRow, VdbDirection direction) {
    const auto* group = vdbDatasetForProjectRow(projectRow);
    if (!group) return {Format::Unspecified, Status::InvalidInput};
    auto decision = vdbDatasetDirection(*group, direction);
    if (decision.status != Status::ModelDefined) return decision;

    const auto& field = *vdbFieldByProjectRow(projectRow);
    if (field.projectCode == "待确认" || field.projectCode == "按启用数据集确认")
        return {decision.declaredFormat, Status::FieldPending};
    if (decision.declaredFormat != Format::Json)
        return {decision.declaredFormat, Status::OriginalFileMember};

    for (const auto& standard : vdbStandardFields(*group)) {
        if (standard.projectRow != projectRow) continue;
        // The incoming A02 value is retained using its actual type. A host must
        // resolve these A01/A02 disagreements before coercing it to its model.
        if ((field.shape == Shape::Integer && standard.valueType == "string") ||
            (field.shape == Shape::Text && standard.valueType == "double"))
            return {decision.declaredFormat, Status::ValueRuleRequired};
        return decision;
    }
    return {decision.declaredFormat, Status::FieldPending};
}

} // namespace paleo::data
