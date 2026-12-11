#include "paleo_data/vdb_codec.h"

namespace paleo::data {

bool vdbStandardCodecProfile(std::string_view typeCode, VdbCodecProfile& profile) {
    const auto* group = vdbDatasetByCode(typeCode);
    if (!group) return false;
    const auto decision = vdbDatasetDirection(*group, VdbDirection::Download);
    if (decision.status != VdbMappingStatus::ModelDefined || decision.declaredFormat != VdbFileFormat::Json)
        return false;
    profile = VdbCodecProfile{};
    profile.typeCode = std::string(typeCode);
    profile.layout = VdbJsonLayout::RecordArray;
    // Controlled definition: a V2.7 software-side exchange file is one bare JSON array of
    // records per resource, and dates are ISO calendar days.
    profile.layoutEvidence = "VDB V2.7 standard exchange JSON (A03 2; A01 H/J)";
    profile.datePattern = "yyyy-MM-dd";
    return true;
}

} // namespace paleo::data
