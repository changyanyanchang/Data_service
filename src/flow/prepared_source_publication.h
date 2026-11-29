#pragma once
#include "store/project_store.h"

namespace paleo::data::detail {
// The caller owns an active write transaction and the verified immutable bytes.
// A non-null owners vector explicitly routes every ParsedFile::wells member.
bool publishPreparedSourceInTransaction(ProjectStore& store, const std::string& identityPath,
    const std::string& storedReference, const std::string& sha256, long long byteCount,
    const ParsedFile& model, const std::vector<WellboreRef>* owners, long long& sourceId,
    std::string& error, const CancelCheck& cancelled = {}, bool inputNullsResolved = true);
}
