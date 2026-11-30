#pragma once
#include "paleo_data/stratigraphic_framework.h"
#include "store/result_dependencies.h"

namespace paleo::data::detail {
bool commitSchemeWithInputs(ProjectStore& store, StratigraphicScheme scheme,
                            const std::string& expected, StratigraphicScheme& saved,
                            std::vector<FrameworkIssue>& issues, std::string& error,
                            std::vector<ResultVersionRef> inputs);
}
