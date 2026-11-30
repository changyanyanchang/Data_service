#pragma once
#include "model_changes.h"
#include <compare>
#include <string>
#include <vector>

namespace paleo::data {
// Keys and versions are UTF-8 and scoped to the current work area and object kind.
// An empty input version means the producer did not record an exact version.
struct ResultVersionRef {
    std::string kind, key, version;
    auto operator<=>(const ResultVersionRef&) const = default;
};
struct ResultImpact {
    ResultVersionRef result;
    int distance=0;
};
struct ResultImpactReport {
    std::vector<ResultImpact> affected;
    bool requiresFullReview=false;
    std::string reason;
    bool hasUnversionedInputs=false;
    ModelChangeHead examinedThrough;
};
}
