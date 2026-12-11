#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace paleo::data::vdb {

// Each instance belongs to one worker thread and one environment. Paths and strings are UTF-8.
enum class TrustMode { DevelopmentHttp, DevelopmentHttps, SiteHttps };
struct TransportSettings {
    std::string software, softwareVersion, expectedBaseUrl;
    TrustMode trust = TrustMode::SiteHttps;
    std::string trustAnchorFile, intermediateCaFile;
    int helperPort = 9876; // Loopback ticket helper (V2.7 4.1); 9876 is the installed default.
    int inactivityTimeoutMs = 30000;
    std::int64_t maxDownloadBytes = 64LL * 1024 * 1024 * 1024;
    std::int64_t maxControlBytes = 8LL * 1024 * 1024;
};

enum class TransportFailure {
    InvalidArgument, Authentication, Permission, Configuration, Contract, Network,
    RemoteFailure, LocalFile, Limit, SubmissionUnknown, Cancelled
};
class TransportError : public std::runtime_error {
public:
    TransportError(TransportFailure kind, const std::string& message, int httpStatus = 0);
    TransportFailure kind() const noexcept { return kind_; }
    int httpStatus() const noexcept { return status_; }
private:
    TransportFailure kind_;
    int status_;
};

// Polled between received blocks and while waiting for a response. Returning true aborts the
// request in flight with TransportFailure::Cancelled; a download never publishes partial bytes.
// The check runs on the transport's thread, inside the request's event loop: keep it cheap, and
// do not throw or call back into the Transport from it.
using CancelCheck = std::function<bool()>;

struct MetadataField {
    std::string code, name, type;
    // A JSON value, preserving the type expected by metadatas[].metaDataValue.
    // Empty means no value was supplied; an explicit JSON null remains distinguishable.
    std::string valueJson;
    bool required = false;
};
struct DatasetMetadata {
    std::string bot, platformTypeCode;
    std::vector<MetadataField> fields;
};
struct Dataset {
    std::string typeId, typeCode, typeName, typePath;
    bool structured = false;
    std::vector<DatasetMetadata> metadata;
    std::string botPtsJson;
};
struct SoftwareInfo { std::string id, name, code, version; };
struct Package { std::string id, name; };
struct ObjectChoice { std::string id, code, name; };
struct ProjectChoice { std::string id, name, creator; };
struct CrsChoice { std::string code, description, wkt; };
enum class CrsParameterLocation { Query, JsonBody }; // V2.7 §4.19 table and example respectively.
struct WorkstationUser { std::string software, softwareVersion, loginName; };
template<class T> struct Page {
    std::int64_t current = 0, total = 0;
    std::vector<T> records;
    int excludedRecords = 0; // Wire rows outside the explicitly selected dataset IDs.
};
struct ResourceQuery {
    std::string bot, projectId, packageId, startTime, endTime, source, creator, resourceName;
    std::vector<std::string> typeIds, bos;
    int current = 1, size = 100;
    bool omitOtherDatasets = false; // A shared list can also contain another producer's typeId.
};
struct Resource {
    std::string resourceId, typeId, typeCode, dataType, resourceName, bo, bot, crs;
};
struct DownloadItem { std::string resourceId, bo, bot, resourceName; };
struct DownloadLog { std::string resourceId, logId; };
enum class ExchangeState { Wait, Process, Success, Fail };
struct ExchangeStatus {
    std::string logId, resourceId, typeId, fileId, errorType, errorMessage;
    ExchangeState state = ExchangeState::Wait;
};
struct DownloadReceipt {
    std::int64_t bytes = 0;
    std::string sha256, contentDisposition;
};
struct UploadResource {
    std::string bo, bot, resourceId, resourceName, typeId;
    std::vector<std::string> fileIds;
    std::string workArea, epObject, epObjectType, crs, description;
    std::vector<MetadataField> metadata;
};

// Select only after a deployment's written clarification confirms the A03 §4.14 forms.
// Ordinary upload needs no clarification below both interpretations of the 4 GB boundary.
struct MultipartProfile {
    std::string contractReference;
    std::int64_t firstMultipartByte = 0;
    bool quoteSizesInInitJson = false;
};
struct PartStatus { int number = 0; bool uploaded = false; };
struct MultipartState {
    std::string fileId;
    bool merged = false;
    std::vector<PartStatus> parts;
};

class Transport {
public:
    explicit Transport(TransportSettings settings, std::optional<MultipartProfile> multipart = {});
    ~Transport();
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    void authenticate();
    const TransportSettings& settings() const noexcept;
    const std::optional<MultipartProfile>& multipartProfile() const noexcept;
    void clearSession();
    void setCancelCheck(CancelCheck cancelled);
    std::vector<SoftwareInfo> sources();
    Page<ObjectChoice> workAreas(int current,int size,const std::string& name={});
    Page<ObjectChoice> objects(const std::string& bot,int current,int size,const std::string& projectId={},
                               const std::string& name={});
    Page<ProjectChoice> projects(int current,int size,const std::string& name={},const std::string& userName={});
    std::vector<CrsChoice> crs(bool codeSearch,int current,int size,const std::string& keyword={},
                               CrsParameterLocation location=CrsParameterLocation::Query);
    WorkstationUser localUser();
    Page<Package> packages(int current, int size, const std::string& software = {},
                           const std::string& creator = {});
    std::vector<Dataset> datasets(bool upload, const std::string& packageId = {},
                                  const std::string& relatedSoftwareId = {});
    Page<Resource> resources(const ResourceQuery&);
    std::vector<DownloadLog> requestDownload(const std::string& bot, const std::string& typeId,
                                             const std::vector<DownloadItem>&, const std::string& crs = {});
    std::vector<ExchangeStatus> statuses(const std::vector<std::string>& logIds);
    // Destination must not exist. A failed or interrupted request never publishes partial bytes.
    DownloadReceipt download(const std::string& fileId, const std::string& newLocalPath);
    // Source files in these operations must be immutable for the duration of the exchange.
    std::string upload(const std::string& localPath, const std::string& fileName);
    MultipartState multipartState(const std::string& fileName, std::int64_t totalBytes,
                                 std::int64_t partBytes, const std::string& existingFileId = {});
    void uploadPart(const std::string& fileId, int partNumber, const std::string& localPath,
                    std::int64_t totalBytes, std::int64_t partBytes);
    void merge(const std::string& fileId);
    std::vector<SoftwareInfo> relatedSoftware();
    std::vector<std::string> receiverUsernames();
    void validateSubmission(const std::vector<UploadResource>&,
                            const std::vector<std::string>& receivers = {}, const std::string& relatedSoftwareId = {});
    // Throws SubmissionUnknown when the POST fails or is cancelled after it was sent: the platform may have accepted it.
    std::vector<std::string> submit(const std::vector<UploadResource>&,
                                    const std::vector<std::string>& receivers = {},
                                    const std::string& relatedSoftwareId = {});
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
    // Test and simulator fixtures override TransportSettings::helperPort.
    friend class TransportFixture;
    Transport(TransportSettings, std::optional<MultipartProfile>, unsigned short helperPort);
};
} // namespace paleo::data::vdb
