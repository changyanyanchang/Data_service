#pragma once
#include "paleo_data/vdb_project.h"
#include <optional>

namespace paleo::data {
struct VdbFrozenMember {
    std::string name, sha256, storedPath, fileId;
    long long bytes = 0;
};
struct VdbSendOptions {
    std::string bindingId, localResourceId, name, bo, bot, crs, relatedSoftwareId;
    std::vector<std::string> receivers;
    struct Metadata { std::string code, name, type, valueJson; bool required = false; };
    std::vector<Metadata> metadata;
    // When an incoming member had no platform filename, confirm its outgoing
    // basename explicitly. If supplied, entries follow manifest order.
    std::vector<std::string> memberNames;
};
enum class VdbJobStage { Ready, Uploading, Submitting, WaitingConversion, Converted,
                         ReadBack, SubmissionUnknown, Failed };
struct VdbJob {
    long long id=0, revision=0, generation=0;
    std::string commandId, owner, logId, evidence, error;
    VdbSendOptions target;
    VdbJobStage stage=VdbJobStage::Ready;
    std::vector<VdbFrozenMember> files;
};
class VdbJobs {
public:
    explicit VdbJobs(DataService& db):service_(db){}
    bool confirm(const std::string& command,long long expectedRevision,const VdbSendOptions& target,
                 VdbJob& job,std::string& error,const CancelCheck& cancel={});
    bool get(long long id,VdbJob& job,std::string& error)const;
    bool list(long long afterId,int limit,std::vector<VdbJob>& jobs,std::string& error)const;
    bool claim(long long id,const std::string& owner,int ttlSeconds,VdbJob& job,std::string& error);
    bool recordFile(const VdbJob& claim,int index,const std::string& fileId,std::string& error);
    bool beginSubmission(const VdbJob& claim,std::string& error);
    bool recordSubmission(const VdbJob& claim,const std::string& logId,std::string& error);
    bool uncertain(const VdbJob& claim,std::string& error);
    bool recordConversion(const VdbJob& claim,bool success,const std::string& detail,std::string& error);
    bool reconcile(long long id,const std::string& logId,const std::string& evidence,std::string& error);
    bool readBack(long long id,const std::string& evidence,std::string& error);
    // Resume one restored binding after independently checking its destination and remote history.
    // Pre-snapshot jobs of unknown outcome still need individual evidence.
    bool reviewRestoredBinding(const std::string& bindingId,const std::string& evidence,std::string& error);
    bool releaseRestoredUnsubmitted(long long jobId,const std::string& remoteEvidence,std::string& error);
private:
    DataService& service_;
};
}
