#include "well_identity_store.h"
#include "well_header_store.h"
#include <QSqlError>

namespace paleo::data::detail {
namespace {
bool raw(ProjectStore& store, const QString& statement, std::string& error) {
    QSqlQuery query(store.db);
    if (query.exec(statement)) return true;
    error = s(query.lastError().text());
    return false;
}
bool migrate(ProjectStore& store, std::string& error) {
    Transaction transaction(store,error);
    if (!transaction.active) return false;
    bool present = false;
    if (!identifiedWellSchema(store,present,error)) return false;
    if (present) return transaction.commit(error);

    // Keep the primary keys, AUTOINCREMENT high-water mark and all user-defined
    // triggers/indexes. Foreign keys on other tables continue to point to wells.
    QStringList definitions;
    QSqlQuery rows;
    if (!store.exec("SELECT name,sql FROM sqlite_schema WHERE tbl_name='wells' AND type IN ('index','trigger') "
                    "AND sql IS NOT NULL ORDER BY type,name",{},error,&rows)) return false;
    while (rows.next()) {
        auto definition=rows.value(1).toString();
        if (rows.value(0).toString()=="pds_model_wells_u" || rows.value(0).toString()=="pds_model_member_well_u") {
            if (!definition.contains(" WHEN ",Qt::CaseInsensitive)) { error="Unexpected well journal trigger"; return false; }
            definition.replace(" WHEN "," WHEN OLD.uwi IS NOT NEW.uwi OR ",Qt::CaseInsensitive);
        }
        definitions.append(definition);
    }
    rows.finish();
    if (!store.exec("SELECT seq FROM sqlite_sequence WHERE name='wells'",{},error,&rows)) return false;
    const long long sequence=rows.next()?rows.value(0).toLongLong():0;
    rows.finish();
    // Refuse extensions we don't understand rather than silently drop columns.
    if (!store.exec("PRAGMA table_xinfo(wells)",{},error,&rows)) return false;
    QStringList columns;
    while (rows.next()) columns.append(rows.value(1).toString());
    if (columns!=QStringList{"id","name","field_name","well_type","x","y","crs","unit","total_depth","remark","depth_json"}) {
        error="Unsupported wells schema for identity migration";
        return false;
    }
    rows.finish();
    const auto names=columns.join(',');
    if (!raw(store,"CREATE TABLE pds_new_wells(id INTEGER PRIMARY KEY AUTOINCREMENT,name TEXT NOT NULL,"
                   "field_name TEXT,well_type TEXT,x REAL,y REAL,crs TEXT,unit TEXT,total_depth REAL,"
                   "remark TEXT,depth_json TEXT DEFAULT '{}',uwi TEXT UNIQUE)",error)
        || !raw(store,"INSERT INTO pds_new_wells("+names+") SELECT "+names+" FROM wells",error)
        || !raw(store,"DROP TABLE wells",error)
        || !raw(store,"ALTER TABLE pds_new_wells RENAME TO wells",error)
        || !raw(store,"CREATE INDEX pds_wells_display_name ON wells(name,id)",error)) return false;
    for (const auto& ddl:definitions) if (!raw(store,ddl,error)) return false;
    if (!store.exec("UPDATE sqlite_sequence SET seq=max(seq,?) WHERE name='wells'",{sequence},error)
        || !store.exec("PRAGMA foreign_key_check",{},error,&rows)) return false;
    if (rows.next()) { error="Foreign key violation during well identity migration"; return false; }
    rows.finish();
    // v2 rejects older writers at their existing transaction-level journal gate.
    return store.exec("INSERT INTO ds_meta VALUES('identified_well_schema','1')",{},error)
        && store.exec("UPDATE ds_meta SET value='2' WHERE key='model_change_schema'",{},error)
        && transaction.commit(error);
}
bool validUwi(const std::string& uwi, std::string& error) {
    const auto text=q(uwi);
    if (!uwi.empty() && uwi.size()<=512 && uwi.find('\0')==std::string::npos
        && text.trimmed()==text && s(text)==uwi) return true;
    error="Invalid confirmed UWI";
    return false;
}
}
bool identifiedWellSchema(const ProjectStore& store, bool& present, std::string& error) {
    QSqlQuery row;
    if (!store.exec("SELECT value FROM ds_meta WHERE key='identified_well_schema'",{},error,&row)) return false;
    present=row.next();
    if (present && row.value(0).toString()!="1") { error="Unsupported identified well schema"; return false; }
    return true;
}
bool enableIdentifiedWells(ProjectStore& store, std::string& error) {
    bool present=false;
    if (store.readOnly || !store.db.isOpen()) { error="Writable project required for well identity"; return false; }
    if (!identifiedWellSchema(store,present,error)) return false;
    if (present) return true;
    if (store.journalTransaction) { error="Enable well identities before starting the import transaction"; return false; }
    auto lease=tryAcquireModelWriteLease(s(store.root),5000,error);
    if (!lease) return false;
    if (!raw(store,"PRAGMA foreign_keys=OFF",error)) return false;
    bool ok=raw(store,"PRAGMA legacy_alter_table=ON",error) && migrate(store,error);
    std::string restoreError;
    if (!raw(store,"PRAGMA legacy_alter_table=OFF",restoreError) || !raw(store,"PRAGMA foreign_keys=ON",restoreError)) {
        store.close();
        error=restoreError;
        return false;
    }
    return ok;
}
bool findConfirmedUwi(const ProjectStore& store, const std::string& uwi, std::optional<long long>& id, std::string& error) {
    id.reset();
    bool present=false;
    if (!validUwi(uwi,error) || !identifiedWellSchema(store,present,error)) return false;
    if (!present) return true;
    QSqlQuery row;
    if (!store.exec("SELECT id FROM wells WHERE uwi=?",{q(uwi)},error,&row)) return false;
    if (row.next()) id=row.value(0).toLongLong();
    return true;
}
bool confirmUwiInTransaction(ProjectStore& store, long long id, const std::string& uwi, std::string& error) {
    if (!validUwi(uwi,error)) return false;
    std::optional<long long> existing;
    if (!findConfirmedUwi(store,uwi,existing,error)) return false;
    if (existing && *existing==id) return true;
    if (existing) { error="UWI already belongs to a different well"; return false; }
    QSqlQuery update;
    if (!store.exec("UPDATE wells SET uwi=? WHERE id=? AND uwi IS NULL",{q(uwi),id},error,&update)) return false;
    if (update.numRowsAffected()!=1) { error="Well missing or already has another UWI"; return false; }
    return true;
}
bool insertWellRow(ProjectStore& store, const WellInfo& w, long long& id, std::string& error) {
    QSqlQuery row;
    if (!store.exec("INSERT INTO wells(name,field_name,well_type,x,y,crs,unit,total_depth,remark) VALUES(?,?,?,?,?,?,?,?,?)",
        {q(w.wellName),q(w.fieldName),q(w.wellType),number(w.wellheadX),number(w.wellheadY),q(w.coordinateSystem),
         q(w.coordinateUnit),number(w.totalDrilledDepth),q(w.remark)},error,&row)) return false;
    id=row.lastInsertId().toLongLong();
    if(!storeWellHeader(store,id,w.headerDetails,false,error))return false;
    return true;
}
}
