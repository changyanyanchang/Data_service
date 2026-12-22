#pragma once
#include "model.h"
#include <string>
#include <vector>

namespace paleo::data {
struct SectionHorizonColumn {
    int inlineNumber=0, crosslineNumber=0;
    bool present=true; // false for a missing seismic trace; never bridge it.
};
struct SectionHorizonQuery {
    long long volumeId=0;
    std::vector<SectionHorizonColumn> columns; // exact displayed order, duplicates retained
    std::string schemeId="default", revision;
    // Explicit display convention for sources without declarations. Empty = skip.
    std::string undeclaredTimeUnit, undeclaredTimeType;
    int interpolationRadius=64; // bounded line-number neighbourhood; 0 = exact only
    bool includeSecondary=false; // false = 一级层位；true = 一并叠加二级地震层位
};
struct SectionHorizonCurve {
    std::string id, name, intervalId;
    long long horizonId=0;
    int level=1; // 1 = 一级，2 = 二级
    std::string parentTop, parentBottom;
    int internalEdge=0; // 0 for a sampled interpreted horizon; other values belong to historical output.
    bool provisional=false;
    std::vector<double> timesMs; // one value per displayed column; NaN breaks the curve
};
struct SectionHorizonBand {
    std::string id, name, topCurveId, bottomCurveId;
    int subdivision=0; // 0 for a whole interpreted interval; other values belong to historical output.
};
struct SectionHorizonResult {
    std::string schemeId, revision;
    std::vector<SectionHorizonCurve> curves;
    std::vector<SectionHorizonBand> bands; // explicit scheme topology; never inferred by screen ordering
    std::vector<std::string> warnings;
};
}
