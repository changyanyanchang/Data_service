#pragma once
#include "paleo_data/vdb_codec.h"

namespace paleo::data::detail {
// Fills the native representation using the A02 wire units. Records are kept
// independently for compound fields and values the native model cannot express.
void projectVdbRecords(const VdbDatasetDefinition& dataset, VdbDecodedFile& file,
                       const CancelCheck& cancelled);
}
