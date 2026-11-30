#pragma once
#include "project_store.h"
#include "paleo_data/vdb_project.h"
#include <memory>

namespace paleo::data::detail {
struct VdbAsset {
    QString relativePath, absolutePath, sha256;
    long long bytes = 0;
    // On Windows a read handle denies both writes and replacement during publication.
    std::shared_ptr<void> readLease;
};
bool openVdbAsset(const ProjectStore& store, const QString& relativePath, const QString& sha256,
                  long long bytes, VdbAsset& result, std::string& error, const CancelCheck& cancel={});
bool sameLeasedVdbAsset(const ProjectStore& store,const VdbAsset& held,const QString& relative,
                        const QString& sha256,long long size);
bool vdbProjectionChanged(const ProjectStore& store,long long revision,bool& changed,std::string& error);
bool finalizeVdbProjection(ProjectStore& store,long long revision,bool clean,std::uint64_t leaseRenewals,std::string& error);
QString vdbMaintenanceLockPath(const QString& root);
bool sealVdbAsset(const ProjectStore& store, const QString& input, VdbFileFormat format,
                  const std::string& expectedSha256, VdbAsset& asset,
                  std::string& error, const CancelCheck& cancelled);
bool ensureVdbSchema(ProjectStore& store, std::string& error);
bool checkVdbSchema(const ProjectStore& store, std::string& error);
bool sameVdbDeclaredCrs(const std::string& first,const std::string& second);
QString vdbModelJson(const VdbCodecProfile& model);
bool loadVdbBinding(const ProjectStore& store, const std::string& id, VdbBinding& out,
                    std::string& error);
QString vdbOwnersJson(const std::vector<WellboreRef>& owners);
bool vdbReadOwners(const QString& encoded, std::vector<WellboreRef>& out);
}
