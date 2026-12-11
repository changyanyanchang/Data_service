#pragma once
#include "paleo_data/vdb_codec.h"

namespace paleo::data::detail {
// Fills the native representation using the A02 wire units. Records are kept
// independently for compound fields and values the native model cannot express.
void projectVdbRecords(const VdbDatasetDefinition& dataset, VdbDecodedFile& file,
                       const CancelCheck& cancelled);
// Origin and displacement are metre tokens in the same verified E/N frame.
// Distinguish a verified supplied position from a newly derived coordinate.
enum class SurveyAxisResult { NoOffset, Verified, Derived };
SurveyAxisResult applyVdbSurveyAxis(VdbRecord& record, std::string_view offsetCode, std::string_view coordinateCode,
                                    std::string_view origin);
}
