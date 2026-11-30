#pragma once

#include "paleo_data/vdb_codec.h"
#include "paleo_data/wellbore_identity.h"
#include <cstdint>

namespace paleo::data {

class DataService;
namespace vdb { class WorkstationSync; }

// Site-specific registration, supplied by the host. Download and upload model
// layouts may differ. Changing a registration creates a new immutable binding.
struct VdbBinding {
    std::string id, environment, software, softwareVersion, projectId, workArea;
    std::string typeId, registrationReference, memberManifestReference;
    VdbCodecProfile downloadModel, uploadModel;
    bool downloadEnabled = false, uploadEnabled = false;
};

struct VdbFileInput {
    std::string member, fileId, logId, path, expectedSha256;
    VdbFileFormat format = VdbFileFormat::Unspecified;
    std::vector<WellboreRef> owners; // In parsed well order, resolved by the host.
    bool generatedMemberName = false; // Platform omitted an original filename.
};
struct VdbResourceInput {
    std::string bindingId, resourceId, resourceName, bo, bot, crs;
    std::string packageId, sceneBatchId, remoteVersion;
    std::vector<VdbFileInput> files;
    // Optional persisted receive job. The worker's generation is fenced in the
    // same transaction that publishes the objects.
    long long inboxId = 0, inboxGeneration = 0;
    std::string inboxOwner;
    bool verifyConvertedCrs=false; // Target was selected for this conversion, check file declarations.
};
struct VdbPublication {
    long long objectId = 0, revisionId = 0, currentRevisionId = 0;
    bool duplicate = false, conflict = false;
};
struct VdbRevisionMember {
    std::string member, originalFileId, logId, sha256, storedPath;
    long long bytes = 0, sourceId = 0, recordCount = 0;
    VdbFileFormat format = VdbFileFormat::Unspecified;
    std::vector<WellboreRef> owners;
    bool generatedMemberName = false;
};
struct VdbRevision {
    long long objectId = 0, revisionId = 0, currentRevisionId = 0;
    std::string bindingId, resourceId, resourceName, bo, bot, crs, origin;
    std::string packageId, sceneBatchId, remoteVersion;
    std::vector<VdbRevisionMember> members;
};

// One object may contain several ordered files. Page offsets refer to records
// within one immutable member, starting at zero; field identity includes wireCode.
struct VdbFieldEdit {
    int memberIndex = 0;
    long long recordIndex = 0;
    std::string wireCode, valueJson;
};
struct VdbAssetCollection {
    long long examined=0, eligible=0, removed=0, bytesRemoved=0;
};

class VdbProject {
public:
    explicit VdbProject(DataService& service) : service_(service) {}
    bool bind(const VdbBinding& registration, std::string& error);
    bool binding(const std::string& id, VdbBinding& result, std::string& error) const;
    bool receive(const VdbResourceInput& resource, VdbPublication& result, std::string& error,
                 const CancelCheck& cancelled = {});
    bool revision(long long id, VdbRevision& result, std::string& error) const;
    bool records(long long revisionId, int memberIndex, long long first, int count,
                 std::vector<VdbRecord>& result, std::string& error) const;
    bool edit(long long expectedCurrent, const std::vector<VdbFieldEdit>& changes,
              VdbPublication& result, std::string& error, const CancelCheck& cancelled = {});
    // Resolve missing VDB_4 positions after a compatible, owner-bound VDB_1
    // header arrives. Produces a new local revision only when an axis is filled.
    bool resolveSurveyCoordinates(long long expectedCurrent, VdbPublication& result, std::string& error,
                                  const CancelCheck& cancelled = {});
    // Publish a previously received competing version, only against the observed head.
    bool adopt(long long expectedCurrent, long long incoming, std::string& error);
    bool keepLocal(long long expectedCurrent, long long incoming, const std::string& evidence,
                   std::string& error);
    // Inspect or explicitly remove service-created unreferenced assets older
    // than the retention interval. Live handles and all record types are honored.
    bool collectUnusedAssets(int retentionSeconds,int limit,bool remove,VdbAssetCollection& result,
                             std::string& error);

private:
    friend class vdb::WorkstationSync;
    bool receiveWithLease(const VdbResourceInput& resource,VdbPublication& result,std::string& error,
                          const CancelCheck& poll,const std::uint64_t* verifiedRenewals);
    DataService& service_;
};
} // namespace paleo::data
