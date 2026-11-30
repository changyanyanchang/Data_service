#pragma once

#include "paleo_data/vdb_jobs.h"
#include "paleo_data/vdb_transport.h"

namespace paleo::data::vdb {

// The workstation worker owns this object, the transport and the DataService on
// one thread. Each step records progress before another network operation.
struct ReceiveScope {
    std::string bindingId, packageId, bot, startTime, endTime;
    std::vector<std::string> bos;
    int pageSize = 100;
    std::string targetCrs; // Optional §4.9 destination WKT, fixed for this scan.
};
struct ReceiveTask {
    long long id=0, revision=0;
    std::string bindingId, resourceId, resourceName, typeId, bo, bot, crs, format;
    std::string packageId, logId, fileId, stage, diagnostic;
    // Present once the original is sealed, including for records held for review.
    std::string storedPath, sha256;
    std::string targetCrs; // crs is the source catalog declaration, before conversion.
};
class WorkstationSync {
public:
    WorkstationSync(DataService& service, Transport& transport, const TransportSettings& session);
    // Registers one page durably before saving the next page. A scan ID denotes
    // one immutable scope/window, repeated calls resume that scope's scan.
    bool discover(const std::string& scanId,const ReceiveScope& scope,bool& finished,std::string& error);
    bool inbox(long long afterId,int limit,std::vector<ReceiveTask>& tasks,std::string& error)const;
    static bool listInbox(DataService& service,long long afterId,int limit,
                          std::vector<ReceiveTask>& tasks,std::string& error);
    bool receiveStep(long long taskId,const std::vector<WellboreRef>& owners,std::string& error);
    // An operator can reconcile a lost conversion log by checking its remote
    // identity, or retry the same sealed bytes. This cannot change a binding.
    bool resumeReceive(long long taskId,const std::string& expectedDiagnostic,
                       const std::string& evidenceReference,const std::string& conversionLogId,
                       std::string& error);
    // A batch shares destination environment, software and receivers; each job
    // keeps its own dataset, wire resource ID and frozen files.
    bool sendStep(const std::vector<long long>& jobIds,const std::string& workerId,std::string& error);
private:
    DataService& service_;
    Transport& transport_;
    TransportSettings session_;
};
}
