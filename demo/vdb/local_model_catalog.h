#pragma once
#include "paleo_data/vdb_codec.h"
#include <QString>

struct LocalVdbModel {
    QString projectId;
    QString reference;
    paleo::data::VdbCodecProfile profile;
    bool download = false;
    bool upload = false;
};

LocalVdbModel readLocalVdbModel(const QString& path, const std::string& software,
                                const std::string& version, const QString& typeId, const QString& typeCode);
