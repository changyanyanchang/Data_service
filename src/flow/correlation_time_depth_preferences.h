#pragma once
#include "paleo_data/interpretation.h"
#include <string>
#include <vector>

namespace paleo::data::detail {
class ProjectStore;
// These helpers run inside the caller's transaction. They never begin/commit one.
bool replaceCorrelationTimeDepthPreferences(ProjectStore &store,
    const std::vector<CorrelationTimeDepthPreference> &values, std::string &error);
bool mergeCorrelationTimeDepthPreferences(ProjectStore &store,
    const std::vector<CorrelationTimeDepthPreference> &changes, std::string &error);
}
