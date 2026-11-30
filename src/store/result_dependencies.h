#pragma once
#include "paleo_data/result_impact.h"
#include <cstddef>
#include <limits>

namespace paleo::data::detail {
class ProjectStore;
// Called within the transaction that publishes the consumer revision.
bool persistResultDependencies(ProjectStore&,const ResultVersionRef& result,
                               const std::vector<ResultVersionRef>& inputs,std::string& error,
                               std::size_t distinctInputLimit=std::numeric_limits<std::size_t>::max());
}
