#pragma once
#include "project_store.h"

namespace paleo::data::detail {
bool identifiedWellSchema(const ProjectStore&, bool& present, std::string& error);
bool enableIdentifiedWells(ProjectStore&, std::string& error);
bool findConfirmedUwi(const ProjectStore&, const std::string& uwi, std::optional<long long>& id, std::string& error);
bool confirmUwiInTransaction(ProjectStore&, long long id, const std::string& uwi, std::string& error);
bool insertWellRow(ProjectStore&, const WellInfo&, long long& id, std::string& error);
}
