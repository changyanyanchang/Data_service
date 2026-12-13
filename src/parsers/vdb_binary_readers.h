#pragma once
#include "paleo_data/parser.h"

namespace paleo::data::detail {
ParsedFile parseVdbLas2(const std::string& path, const std::string& boundWellName, const CancelCheck& cancelled);
ParsedFile parseVdbSegy(const std::string& path, const CancelCheck& cancelled);
}
