#pragma once
#include "project_store.h"

namespace paleo::data::detail {
bool fitsDepthHundredths(double value);
bool wellHeaderColumn(const ProjectStore&, QString& expression, std::string& error);
bool protectManualWellChanges(ProjectStore&,long long wellId,const WellInfo&,std::string&);
bool mergeBoundWellFields(ProjectStore&,long long wellId,const WellInfo&,bool mainBore,long long sourceId,std::string&);
bool recordHeaderObservation(ProjectStore&,long long wellId,const QString& bore,const QString& field,long long sourceId,
                             const QJsonValue& previous,const QJsonValue& incoming,std::string&);
bool readWellHeader(const QVariant& payload, std::optional<WellHeaderDetails>& result, std::string& error);
bool storeWellHeader(ProjectStore&, long long wellId, const std::optional<WellHeaderDetails>&,
                     bool mergeObservations, std::string& error,long long sourceId=0);
}
