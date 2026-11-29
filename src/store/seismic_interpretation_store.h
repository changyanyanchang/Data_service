#pragma once
#include "project_store.h"
namespace paleo::data::detail {
bool hasSeismicInterpretations(const ProjectStore&, bool& present, std::string& error);
}
