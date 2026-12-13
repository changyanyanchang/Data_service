#include "paleo_data/vdb_field_catalog.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

using namespace paleo::data;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Extracted independently from every A01 project row and A02 sheet row in
// scope. A changed unit, constraint, coordinate source, case or row binding
// fails the corresponding group even if aggregate counts still agree.
void checkWorkbookDefinitions() {
    constexpr std::array expected{
        0xf261c9df14b6b688ULL,0xb97477a450cf551eULL,0xa0f417503dcb5dc6ULL,0x8e50a29779b5564fULL,
        0xd88aac822c172433ULL,0xdfc318bdd7808b65ULL,0xae56d2d8657d3256ULL,0x9de71f5ed09475adULL,
        0xfb3fa8bb7039b02eULL,0x170179fbd48c912dULL,0xad99aee469851930ULL,0xf5c7dafa968e5326ULL,
        0x66eb282108ac76f4ULL,0xd13624356f19951fULL,0xb1b6c35277a8d85cULL,0x1dc6d9044f7cbf39ULL,
        0x15a789f56dc83420ULL,0xa3aefed3435b8ec0ULL,0x41505a67f6653c67ULL,0x88e4ac1276378847ULL,
        0x06f710c1000146d1ULL,0x72b6547a356f7c83ULL,0xc2d5c9b61f7543d8ULL,0xc4ddd0e10132bee7ULL,
        0x75bba5389404caceULL
    };
    std::size_t index = 0;
    for (const auto& group : vdbDatasets()) {
        std::uint64_t hash = 14695981039346656037ULL;
        auto feed = [&](std::string_view value) {
            for (unsigned char c : value) hash = (hash ^ c) * 1099511628211ULL;
            hash = (hash ^ 0xff) * 1099511628211ULL;
        };
        auto number = [&](int value) {feed(std::to_string(value));};
        feed(group.name); feed(group.typeCode); feed(group.objectType);
        number(group.firstProjectRow); number(group.lastProjectRow); number(group.standardCatalogueRow);
        for (auto format : group.formats) number(static_cast<int>(format));
        for (const auto& field : vdbFields(group)) {
            number(field.projectRow); feed(field.label); feed(field.modelMember); feed(field.projectCode);
            number(static_cast<int>(field.shape)); number(static_cast<int>(field.requirement));
            number(field.maxLength); number(field.decimals); feed(field.unit); feed(field.crsRule);
            feed(field.sceneTable); feed(field.sceneField);
        }
        for (const auto& field : vdbStandardFields(group)) {
            number(field.sheetRow); feed(field.code); feed(field.valueType); feed(field.unit);
            number(field.decimals); feed(field.constraint); number(field.projectRow);
        }
        if (hash != expected.at(index++))
            throw std::runtime_error("Workbook definition mismatch: " + std::string(group.name));
    }
}

void checkEveryProjectRow() {
    constexpr std::array groupEnds{21,23,35,48,56,67,76,80,90,97,102,108,112,118,126,133,134,141,142,148,154,161,166,173,181};
    std::array<int, 5> requirementCounts{};
    std::array<int, 6> directionCounts{};
    std::set<std::string_view> groupKeys, typeCodes;
    int row = 4, decisions = 0;
    require(vdbDatasets().size() == groupEnds.size(), "25 groups");
    for (const auto& group : vdbDatasets()) {
        require(group.lastProjectRow == groupEnds[groupKeys.size()], "A01 group row boundary");
        require(groupKeys.insert(group.key).second, "duplicate local dataset");
        require(vdbDatasetByKey(group.key) == &group, "local group identity");
        if (!group.typeCode.empty()) {
            require(typeCodes.insert(group.typeCode).second && vdbDatasetByCode(group.typeCode) == &group,
                    "dataset code scope");
            require(group.standardCatalogueRow > 1, "catalogue reference");
        }
        std::set<std::string_view> localKeys, standardKeys;
        for (const auto& standard : vdbStandardFields(group)) {
            require(standard.sheetRow >= 3 && standardKeys.insert(standard.code).second, "A02 key or row");
            require(vdbStandardFieldByCode(group, standard.code) == &standard, "A02 lookup");
            if (standard.projectRow)
                require(vdbDatasetForProjectRow(standard.projectRow) == &group &&
                        vdbFieldByWireCode(group, standard.code) == vdbFieldByProjectRow(standard.projectRow),
                        "A02 references another project group");
        }
        for (const auto& field : vdbFields(group)) {
            require(field.projectRow == row && vdbFieldByProjectRow(row) == &field &&
                    vdbDatasetForProjectRow(row) == &group, "row source identity");
            require(!field.localKey.empty() && localKeys.insert(field.localKey).second, "local key");
            ++requirementCounts.at(static_cast<std::size_t>(field.requirement));
            for (auto direction : {VdbDirection::Download,VdbDirection::ScenePush,VdbDirection::Upload}) {
                const auto decision = vdbFieldDirection(row, direction);
                require(decision.status != VdbMappingStatus::InvalidInput, "direction missing");
                ++directionCounts.at(static_cast<std::size_t>(decision.declaredFormat));
                ++decisions;
            }
            ++row;
        }
    }
    require(row == 182 && typeCodes.size() == 22 && decisions == 534, "A01 coverage");
    require(requirementCounts == std::array{46,71,32,14,15}, "A01 column U");
    require(directionCounts == std::array{33,462,14,12,7,6}, "A01 H/I/J expanded merged ranges");
}

void checkWireSemantics() {
    const auto* layers = vdbDatasetByCode("VDB_3");
    require(layers && vdbFieldByWireCode(*layers,"MD")->projectRow == 27, "standard top depth");
    require(vdbFieldByWireCode(*layers,"Top_MD") == vdbFieldByWireCode(*layers,"MD"), "documented input alias");
    require(!vdbFieldByWireCode(*layers,"top_md") && !vdbStandardFieldByCode(*layers,"Top_MD"),
            "case sensitive names; canonical export code is MD");
    const auto* grade = vdbStandardFieldByCode(*layers,"STRATA_LEVEL");
    require(grade && grade->sheetRow == 7 && grade->constraint == "必填" &&
            vdbFieldByProjectRow(31)->requirement == VdbRequirement::Pending, "two distinct requirements");
    const auto* rock = vdbDatasetByCode("VDB_11");
    require(vdbStandardFieldByCode(*rock,"Rock_Density")->projectRow == 66 &&
            vdbStandardFieldByCode(*rock,"Grain_Density")->projectRow == 66, "distinct density values");
    const auto* surface = vdbDatasetByCode("VDB_313");
    require(vdbFieldByProjectRow(137)->shape == VdbValueShape::Integer &&
            vdbStandardFieldByCode(*surface,"Inline")->valueType == "string" &&
            vdbFieldDirection(137,VdbDirection::Upload).status == VdbMappingStatus::ValueRuleRequired,
            "preserve textual inline numbers");
    require(vdbFieldDirection(97,VdbDirection::Upload).status == VdbMappingStatus::FieldPending &&
            vdbFieldDirection(96,VdbDirection::Upload).status == VdbMappingStatus::OriginalFileMember,
            "original LAS and derived values distinguished");
    require(vdbFieldDirection(155,VdbDirection::ScenePush).status == VdbMappingStatus::FormatPending &&
            vdbFieldDirection(155,VdbDirection::Upload).declaredFormat == VdbFileFormat::Json,
            "independent facies directions");
    require(vdbFieldDirection(22,VdbDirection::Download).status == VdbMappingStatus::MissingDatasetCode &&
            vdbFieldDirection(179,VdbDirection::Upload).status == VdbMappingStatus::LocalExchangeMetadata,
            "local-only rows cannot enable exchange");
    require(!vdbFieldByProjectRow(3) && !vdbFieldByProjectRow(182) && !vdbDatasetByCode("") &&
            !vdbDatasetByCode("vdb_1") &&
            vdbFieldDirection(4,static_cast<VdbDirection>(99)).status == VdbMappingStatus::InvalidInput,
            "invalid input must remain distinguishable");
}

void checkEffectiveWireRules() {
    std::array<int, 3> counts{};
    for (const auto& dataset : vdbDatasets()) {
        if (dataset.formats.front() != VdbFileFormat::Json ||
            dataset.typeCode.empty() || dataset.standardCatalogueRow == 0) continue;
        for (const auto& field : vdbStandardFields(dataset)) {
            const auto rule = vdbWireFieldRule(field);
            ++counts.at(static_cast<std::size_t>(rule.typeSource));
            if (rule.typeSource == VdbRuleSource::Standard)
                require(rule.valueType == field.valueType, "preserve the exact wire type");
            if (rule.typeSource == VdbRuleSource::Unspecified)
                require(rule.valueType.empty(), "unconfirmed type was inferred");
        }
    }
    require(counts == std::array{3,335,2}, "wire types across 19 authorized JSON download models");
    auto rule = [](std::string_view dataset, std::string_view code) {
        const auto* group = vdbDatasetByCode(dataset);
        const auto* field = group ? vdbStandardFieldByCode(*group, code) : nullptr;
        require(field != nullptr, "missing control field");
        return vdbWireFieldRule(*field);
    };
    const auto grade = rule("VDB_3", "STRATA_LEVEL");
    require(grade.required() && grade.requiredByStandard && grade.projectRequirement == VdbRequirement::Pending,
            "distinguish file and project requiredness");
    const auto symbol = rule("VDB_1", "UWI");
    require(symbol.projectRequirement == VdbRequirement::Conditional && !symbol.required(),
            "offline rules must not promote a conditional project field");
    require(rule("VDB_17", "Facies_Code").typeSource == VdbRuleSource::Project &&
            rule("VDB_314", "Inline").typeSource == VdbRuleSource::Unspecified,
            "another software's code cannot determine a missing type");
    const auto depth = rule("VDB_314", "Z");
    require(depth.decimals == 2 && depth.decimalsSource == VdbRuleSource::Standard,
            "use the written precision independently from the unresolved depth unit");
}
}

int main() {
    try {
        checkEveryProjectRow();
        checkWorkbookDefinitions();
        checkWireSemantics();
        checkEffectiveWireRules();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
