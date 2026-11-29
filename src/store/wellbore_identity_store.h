#pragma once
#include "paleo_data/wellbore_identity.h"
#include "paleo_data/model.h"
#include <QSqlQuery>

namespace paleo::data::detail {
class ProjectStore;
bool readBoundDepth(const ProjectStore&,const WellboreRef&,DepthInfo&,double& drilledDepth,std::string&);
bool querySourceWellIds(const ProjectStore&, long long sourceId, QSqlQuery& rows, std::string& error);
struct SourceWellboreConfirmation {
    const std::string& storeId;
    const std::string& generation;
    const std::string& fingerprint;
    bool matchesModel(const ProjectStore&, std::string& error) const;
};
bool registerBore(ProjectStore&, const WellboreDeclaration&, std::string&, const SourceWellboreConfirmation* expected = nullptr);
bool listBores(const ProjectStore&, long long, const std::string&, int, WellborePage&, std::string&);
bool findBore(const ProjectStore&, const ExternalWellboreKey&, std::optional<WellboreRef>&, std::string&);
bool findBore(const ProjectStore&, const SourceWellboreKey&, std::optional<WellboreRef>&, std::string&);
bool prepareBoundBore(ProjectStore&, const WellboreRef&, std::string&);
bool clearBoundMembers(ProjectStore&,long long sourceId,std::string&);
bool saveBoundObject(ProjectStore&, const WellboreRef&, WellboreObjectKind, long long, std::string&);
bool readBoundObjects(const ProjectStore&, const WellboreRef&, WellboreObjectKind, long long, int,
                      std::vector<WellboreObjectRef>&, std::string&);
}
