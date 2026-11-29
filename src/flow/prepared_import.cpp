#include "prepared_source_publication.h"
#include "file_digest.h"
#include <QFileInfo>
#include <QSqlError>
#include <algorithm>

namespace paleo::data::detail {
bool publishPreparedSourceInTransaction(ProjectStore& store, const std::string& identityPath,
    const std::string& storedReference, const std::string& sha256, long long byteCount,
    const ParsedFile& model, const std::vector<WellboreRef>* owners, long long& sourceId,
    std::string& error, const CancelCheck& cancelled, bool inputNullsResolved) {
    sourceId = 0;
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
    if (!store.journalTransaction || store.readOnly || identityPath.empty() || storedReference.empty()
        || byteCount < 0 || sha256.size() != 64 || !std::all_of(sha256.begin(), sha256.end(), hex)
        || (model.status != "parsed" && model.status != "review" && model.status != "registered")
        || (owners && owners->size() != model.wells.size())) {
        error = "invalid prepared source, target or transaction";
        return false;
    }
    if (cancelled && cancelled()) { error = "cancelled"; return false; }
    QSqlQuery source;
    const auto options = owners ? R"({"host_prepared":1,"bound_wells":1})" : R"({"host_prepared":1})";
    if (!store.exec("INSERT INTO sources(original_path,stored_path,hash,options,kind,status,message,bytes,document) "
                    "VALUES(?,?,?,?,?,?,?,?,?)", {q(identityPath),q(storedReference),q(sha256).toLower(),
                    QString::fromLatin1(options),q(model.kind),q(model.status),q(model.message),byteCount,
                    q(model.documentText)},error,&source)) return false;
    const auto id = source.lastInsertId().toLongLong();
    if (!store.saveParsed(id, model, {}, error, cancelled, inputNullsResolved, owners)) return false;
    QSqlQuery issues;
    if (!store.exec("SELECT code,message,blocking FROM issues WHERE source_id=? AND resolved=0 ORDER BY id",
                    {id},error,&issues)) return false;
    bool needsReview = false;
    while (issues.next()) {
        if (issues.value(2).toBool()) {
            error = "prepared import blocked by " + s(issues.value(0).toString()) + ": " + s(issues.value(1).toString());
            return false;
        }
        needsReview = true;
    }
    if (issues.lastError().isValid()) { error = s(issues.lastError().text()); return false; }
    issues.finish();
    if (needsReview && !store.exec("UPDATE sources SET status='review' WHERE id=?", {id}, error)) return false;
    sourceId = id;
    return true;
}
}

namespace paleo::data {
using namespace detail;
namespace {
bool importValidated(ProjectStore& store, const std::string& readablePath,
    const std::string& identityPath, const std::string& storedReference, const std::string& expectedSha256,
    const ParsedFile& model, const std::vector<WellboreRef>* owners, long long& sourceId,
    std::string& error, const CancelCheck& cancelled) {
    sourceId = 0;
    error.clear();
    if (store.readOnly || !store.db.isOpen()) { error = "prepared import requires a writable data project"; return false; }
    if (cancelled && cancelled()) { error = "cancelled"; return false; }
    QString digest;
    if (!fullFileSha256(q(readablePath), digest, error, cancelled)) return false;
    if (digest.compare(q(expectedSha256), Qt::CaseInsensitive) != 0) { error = "prepared model does not match source SHA-256"; return false; }
    Transaction transaction(store, error);
    if (!transaction.active) return false;
    long long id = 0;
    if (!publishPreparedSourceInTransaction(store,identityPath,storedReference,s(digest),
            QFileInfo(q(readablePath)).size(),model,owners,id,error,cancelled)) return false;
    if (!fullFileSha256(q(readablePath), digest, error, cancelled)) return false;
    if (digest.compare(q(expectedSha256), Qt::CaseInsensitive) != 0) { error = "source changed while storing the prepared model"; return false; }
    if (cancelled && cancelled()) { error = "cancelled"; return false; }
    if (!store.updateProjectCoordinateSystem(error) || !transaction.commit(error)) return false;
    sourceId = id;
    return true;
}
}
bool DataService::importPreparedFile(const std::string& readablePath, const std::string& identityPath,
    const std::string& storedReference, const std::string& expectedSha256, const ParsedFile& model,
    long long& sourceId, std::string& error, const CancelCheck& cancelled) {
    return importValidated(impl_->store, readablePath, identityPath, storedReference, expectedSha256,
                           model, nullptr, sourceId, error, cancelled);
}
bool DataService::importBoundPreparedFile(const std::string& readablePath, const std::string& identityPath,
    const std::string& storedReference, const std::string& expectedSha256, const ParsedFile& model,
    const std::vector<WellboreRef>& owners, long long& sourceId, std::string& error, const CancelCheck& cancelled) {
    return importValidated(impl_->store, readablePath, identityPath, storedReference, expectedSha256,
                           model, &owners, sourceId, error, cancelled);
}
}
