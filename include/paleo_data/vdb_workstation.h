#pragma once
#include "vdb_sync.h"

namespace paleo::data::vdb {
struct AgentStatus {
    int protocolMajor = 0;
    std::int64_t processId = 0;
};
struct SimulatorAgentPorts {
    unsigned short helper=0, api=0;
    std::string trustAnchor;
};
struct ConnectionProbe {
    bool helperVerified = false, downloadCatalogRead = false, uploadCatalogRead = false;
    std::vector<std::string> downloadTypeCodes, uploadTypeCodes;
    std::string failedStep, reason;
    std::optional<TransportFailure> failure;
};
struct WorkspaceRef { std::string directory, storeId, generation; };
struct DatasetChoice {
    std::string typeId, typeCode, name, path;
    std::vector<DatasetMetadata> metadata;
    std::string botPtsJson;
};
struct AgentConnection {
    TransportSettings settings;
    std::optional<MultipartProfile> multipart;
};
struct ConfirmedOwner {
    std::string bo, bot;
    std::vector<WellboreRef> owners;
};
struct Subscription {
    WorkspaceRef project;
    AgentConnection connection;
    ReceiveScope scope;
    std::vector<ConfirmedOwner> confirmedOwners;
    std::string timeZoneId;
    int intervalSeconds=60, overlapSeconds=300;
    bool receiveEnabled=true, sendEnabled=false;
};
struct SubscriptionStatus { bool active=false; std::string phase, lastError, coveredThrough; };
struct RevisionSummary {
    long long revisionId=0, currentRevisionId=0;
    std::string bindingId,resourceId,resourceName,bo,bot,origin;
    std::vector<std::string> members;
};

// Synchronous commands. A desktop UI should call the client on a worker thread.
class WorkstationClient {
public:
    explicit WorkstationClient(std::string channel = {});
    // Empty executablePath starts the installed sibling agent of the current application.
    AgentStatus startAgent(const std::string& executablePath = {}) const;
    // A local simulator agent gets its two loopback ports and trust anchor in its
    // own process environment. Other agents and the host's CEC settings are unaffected.
    AgentStatus startAgent(const std::string& executablePath,const std::optional<SimulatorAgentPorts>& simulator) const;
    AgentStatus status() const;
    bool startsAtLogin() const;
    // Current Windows account only; requires an installed absolute executable when enabling.
    void setStartAtLogin(bool enabled,const std::string& executablePath={}) const;
    ConnectionProbe inspectConnection(const TransportSettings&) const;
    std::vector<DatasetChoice> availableDatasets(const TransportSettings&,bool upload,const std::string& packageId={},
                                                const std::string& relatedSoftwareId={}) const;
    std::vector<SoftwareInfo> availableSoftware(const TransportSettings&,bool related=false) const;
    Page<ObjectChoice> availableWorkAreas(const TransportSettings&,int current,int size,const std::string& name={}) const;
    Page<ObjectChoice> availableObjects(const TransportSettings&,const std::string& bot,int current,int size,
                                        const std::string& projectId={},const std::string& name={}) const;
    Page<ProjectChoice> availableProjects(const TransportSettings&,int current,int size,const std::string& name={},
                                          const std::string& userName={}) const;
    std::vector<CrsChoice> availableCrs(const TransportSettings&,bool codeSearch,int current,int size,
                                       const std::string& keyword={},CrsParameterLocation location=CrsParameterLocation::Query) const;
    WorkstationUser localUser(const TransportSettings&) const;
    Page<Package> availablePackages(const TransportSettings&,int page,int size,const std::string& source={}) const;
    std::vector<std::string> availableReceivers(const TransportSettings&) const;
    WorkspaceRef identifyProject(const std::string& directory) const;
    void bindProject(const WorkspaceRef&,const VdbBinding&) const;
    // Each call discovers one page or advances one persisted transfer step.
    bool discover(const WorkspaceRef&,const AgentConnection&,const std::string& scanId,const ReceiveScope&) const;
    std::vector<ReceiveTask> inbox(const WorkspaceRef&,long long afterId,int limit) const;
    void receiveStep(const WorkspaceRef&,const AgentConnection&,long long taskId,const std::vector<WellboreRef>&) const;
    void resumeReceive(const WorkspaceRef&,const AgentConnection&,long long taskId,const std::string& expectedDiagnostic,
        const std::string& evidence,const std::string& verifiedLogId={}) const;
    VdbJob confirmResult(const WorkspaceRef&,const std::string& commandId,long long expectedRevision,const VdbSendOptions&) const;
    std::vector<VdbJob> jobs(const WorkspaceRef&,long long afterId,int limit) const;
    RevisionSummary revision(const WorkspaceRef&,long long revisionId) const;
    std::vector<VdbRecord> records(const WorkspaceRef&,long long revisionId,int memberIndex,long long first,int limit) const;
    VdbPublication editResult(const WorkspaceRef&,long long expectedRevision,const std::vector<VdbFieldEdit>&) const;
    void sendStep(const WorkspaceRef&,const AgentConnection&,const std::vector<long long>& jobIds) const;
    void reconcileSubmission(const WorkspaceRef&,long long id,const std::string& logId,const std::string& evidence) const;
    void recordReadBack(const WorkspaceRef&,long long id,const std::string& evidence) const;
    void adoptIncoming(const WorkspaceRef&,long long expectedCurrent,long long incomingRevision) const;
    void keepLocal(const WorkspaceRef&,long long expectedCurrent,long long incomingRevision,const std::string& evidence) const;
    void reviewRestoredBinding(const WorkspaceRef&,const std::string& bindingId,const std::string& evidence) const;
    void releaseRestoredUnsubmitted(const WorkspaceRef&,long long jobId,const std::string& evidence) const;
    void startSync(const std::string& commandId,const Subscription&) const;
    void pauseSync(const WorkspaceRef&,const std::string& bindingId) const;
    SubscriptionStatus syncStatus(const WorkspaceRef&,const std::string& bindingId) const;
    void stopAgent() const;
private:
    std::string channel_;
};
}
