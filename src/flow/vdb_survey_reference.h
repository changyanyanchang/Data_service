#pragma once
#include "store/vdb_project_store.h"

namespace paleo::data::detail {
bool resolveVdbSurveyCoordinates(ProjectStore& store,const VdbResourceInput& input,const VdbFileInput& member,
                                 VdbDecodedFile& file,long long revision,int memberIndex,
                                 bool& derived,std::string& error,const CancelCheck& cancelled);
void rebuildVdbSurveyProjection(VdbDecodedFile& file,const CancelCheck& cancelled);
}
