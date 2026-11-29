#include "store/project_store.h"
#include "store/wellbore_identity_store.h"
#include "store/well_identity_store.h"

namespace paleo::data {
bool confirmSourceWellbore(const std::string& directory, const std::string& storeId,
                          const std::string& generation, const std::string& sourceFingerprint,
                          const WellboreDeclaration& declaration, std::string& error) {
    if (!declaration.source || directory.empty() || storeId.empty() || generation.empty() || sourceFingerprint.empty()) {
        error = "Missing source wellbore confirmation context";
        return false;
    }
    auto lease = tryAcquireModelWriteLease(directory, 0, error);
    if (!lease) return false;
    detail::ProjectStore store;
    if (!store.open(detail::q(directory), false, {}, error, true)) return false;
    const detail::SourceWellboreConfirmation expected{storeId, generation, sourceFingerprint};
    if (!expected.matchesModel(store, error)) return false;
    // Keep the directory lease across reopening and the transaction. This
    // metadata command needs no well-wide coordinate scan or payload parsing.
    if (!store.open(detail::q(directory), false, {}, error)) return false;
    return detail::registerBore(store, declaration, error, &expected);
}
bool DataService::registerWellbore(const WellboreDeclaration& declaration, std::string& error) {
    return detail::registerBore(impl_->store, declaration, error);
}
bool DataService::listWellbores(long long wellId, const std::string& afterKey, int limit,
                              WellborePage& result, std::string& error) const {
    return detail::listBores(impl_->store, wellId, afterKey, limit, result, error);
}
bool DataService::findWellbore(const ExternalWellboreKey& key, std::optional<WellboreRef>& result, std::string& error) const {
    return detail::findBore(impl_->store, key, result, error);
}
bool DataService::findWellbore(const SourceWellboreKey& key, std::optional<WellboreRef>& result, std::string& error) const {
    return detail::findBore(impl_->store, key, result, error);
}
bool DataService::readWellboreDepthInfo(const WellboreRef& bore,DepthInfo& result,double& drilledDepth,std::string& error) const {
    return detail::readBoundDepth(impl_->store,bore,result,drilledDepth,error);
}
bool DataService::listWellboreObjects(const WellboreRef& bore, WellboreObjectKind kind, long long afterId,
                                     int limit, std::vector<WellboreObjectRef>& result, std::string& error) const {
    return detail::readBoundObjects(impl_->store, bore, kind, afterId, limit, result, error);
}
bool DataService::findWellByUwi(const std::string& uwi, std::optional<long long>& id, std::string& error) const {
    error.clear();
    return detail::findConfirmedUwi(impl_->store,uwi,id,error);
}
bool DataService::confirmWellUwi(long long id, const std::string& uwi, std::string& error) {
    using namespace detail;
    error.clear();
    auto& store=impl_->store;
    std::optional<long long> existing;
    if (!findConfirmedUwi(store,uwi,existing,error)) return false;
    QSqlQuery well;
    if (!store.exec("SELECT 1 FROM wells WHERE id=?",{id},error,&well)) return false;
    if (!well.next()) { error="Unknown parent well"; return false; }
    well.finish();
    if (!enableIdentifiedWells(store,error)) return false;
    Transaction tx(store,error);
    return tx.active && confirmUwiInTransaction(store,id,uwi,error) && tx.commit(error);
}
bool DataService::declareIdentifiedWell(const WellInfo& well, const std::string& uwi, long long& id, std::string& error) {
    using namespace detail;
    error.clear();
    id=0;
    if (well.wellName.empty() || (!well.uwi.empty() && well.uwi!=uwi)) { error="Invalid well identity"; return false; }
    auto& store=impl_->store;
    std::optional<long long> existing;
    if (!findConfirmedUwi(store,uwi,existing,error) || !enableIdentifiedWells(store,error)) return false;
    Transaction tx(store,error);
    if (!tx.active || !findConfirmedUwi(store,uwi,existing,error)) return false;
    long long selected=0;
    if (existing) {
        selected=*existing;
        QSqlQuery row;
        if (!store.exec("SELECT name FROM wells WHERE id=?",{selected},error,&row) || !row.next()) return false;
        if (s(row.value(0).toString())!=well.wellName) { error="UWI conflicts with the current well name"; return false; }
    } else if (!insertWellRow(store,well,selected,error) || !confirmUwiInTransaction(store,selected,uwi,error)) {
        return false;
    }
    if (!tx.commit(error)) return false;
    id=selected;
    return true;
}
}
