#pragma once

#include <array>
#include <span>
#include <string_view>

namespace paleo::data {

// Version of the offline mapping. A site registration and a verified codec are
// additional requirements for exchanging data; neither is part of this table.
inline constexpr std::string_view VdbFieldCatalogVersion = "A01-V2.247rows+A02-V2.3/2";

enum class VdbDirection { Download, ScenePush, Upload };
enum class VdbFileFormat { Unspecified, Json, Las, SegY, OriginalLas, OriginalSegY, ZmapGrid, OriginalZmapGrid };
enum class VdbRequirement { Unspecified, Required, Conditional, Optional, Pending };
enum class VdbValueShape {
    Text, Number, Integer, Date, Enumeration, Structure, Geometry, File,
    NumberArray, FloatArray, TextArray, Extension, IdOrText, TextOrInteger,
    IntegerArray
};

struct VdbDatasetDefinition {
    std::string_view key;          // Stable SDK identity, including local-only groups.
    std::string_view name;
    std::string_view typeCode;     // A02 catalogue code. Never a site-specific typeId.
    std::string_view objectType;   // A01 column E.
    int firstProjectRow;
    int lastProjectRow;
    int standardCatalogueRow;      // A02 数据编目V2.0, zero if absent.
    std::array<VdbFileFormat, 3> formats; // A01 H/I/J in VdbDirection order.
};

struct VdbFieldDefinition {
    int projectRow;                // A01 Data_service（数据底座）.
    std::string_view localKey;     // Stable within the dataset, independent of wire spelling.
    std::string_view label;
    std::string_view modelMember;  // A01 K, may be empty or a proposed local member.
    std::string_view projectCode;  // A01 L as declared, may contain alternatives or prose.
    VdbValueShape shape;
    VdbRequirement requirement;   // A01 U. Missing is distinct from optional.
    int maxLength;                // A01 Q, -1 means unspecified.
    int decimals;                 // A01 R, -1 means unspecified.
    std::string_view unit;        // A01 S. Alternatives are not an instruction to convert.
    std::string_view crsRule;     // A01 V, may describe an example, not a default.
    std::string_view sceneTable;  // A01 M.
    std::string_view sceneField;  // A01 O.
};

// A02 dataset sheet, column C at sheetRow. Other columns vary by sheet.
// A project row can distinguish multiple wire values, e.g. Rock_Density and
// Grain_Density. Keep the wire key in the value identity. An unmapped standard
// requirement has projectRow=0 and cannot be silently dropped on export.
struct VdbStandardField {
    int sheetRow;
    std::string_view code;
    std::string_view valueType;
    std::string_view unit;
    int decimals;
    std::string_view constraint;
    int projectRow;
};

// Effective offline checks for a single catalogue field. A registered profile
// may also require a field or specify a date format. Conditional requirements
// remain conditional until that profile supplies the applicable requirement.
enum class VdbRuleSource { Unspecified, Standard, Project };
struct VdbWireFieldRule {
    std::string_view valueType;
    VdbRuleSource typeSource;
    int decimals; // -1 if precision is not specified
    VdbRuleSource decimalsSource;
    bool requiredByStandard;
    VdbRequirement projectRequirement;
    bool required() const { return requiredByStandard || projectRequirement == VdbRequirement::Required; }
};
VdbWireFieldRule vdbWireFieldRule(const VdbStandardField& field);

enum class VdbMappingStatus {
    ModelDefined, OriginalFileMember, FormatPending, MissingDatasetCode,
    LocalExchangeMetadata, FieldPending, ValueRuleRequired, InvalidInput
};

struct VdbDirectionDecision {
    VdbFileFormat declaredFormat;
    VdbMappingStatus status;
};

// Views point to immutable static storage. Matching is case-sensitive and
// scoped to the dataset. A blank typeCode never resolves to a local group.
std::span<const VdbDatasetDefinition> vdbDatasets();
const VdbDatasetDefinition* vdbDatasetByCode(std::string_view typeCode);
const VdbDatasetDefinition* vdbDatasetByKey(std::string_view key);
const VdbDatasetDefinition* vdbDatasetForProjectRow(int projectRow);
std::span<const VdbFieldDefinition> vdbFields(const VdbDatasetDefinition& dataset);
const VdbFieldDefinition* vdbFieldByProjectRow(int projectRow);
// Includes A02 fields outside this project's 247 rows, for required-field checks.
std::span<const VdbStandardField> vdbStandardFields(const VdbDatasetDefinition& dataset);
const VdbStandardField* vdbStandardFieldByCode(const VdbDatasetDefinition& dataset,
                                               std::string_view code);
// Recognizes an A02 wire key or an explicit input alias (VDB_3 Top_MD -> MD).
// Returns nullptr for absent, ambiguous, other-software or pseudo field names.
const VdbFieldDefinition* vdbFieldByWireCode(const VdbDatasetDefinition& dataset,
                                             std::string_view code);
VdbDirectionDecision vdbDatasetDirection(const VdbDatasetDefinition& dataset,
                                         VdbDirection direction);
VdbDirectionDecision vdbFieldDirection(int projectRow, VdbDirection direction);

} // namespace paleo::data
