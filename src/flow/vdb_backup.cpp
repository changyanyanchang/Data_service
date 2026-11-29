#include "file_digest.h"
#include "store/vdb_project_store.h"
#include "store/model_change_journal.h"
#include "paleo_data/vdb_jobs.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QJsonDocument>
#include <QMap>
#include <QSqlError>
#include <QTemporaryDir>

namespace paleo::data {
using namespace detail;
namespace {
constexpr auto Manifest="vdb-recovery.json";
constexpr qint64 MaxManifestBytes=64*1024*1024;
bool fail(std::string& error,const char* reason){error=reason;return false;}
bool cancelled(const CancelCheck& stop,std::string& error){
    if(!stop || !stop())return false;
    error="cancelled";return true;
}
bool redirected(const QFileInfo& info){
    return info.isSymLink() || info.isJunction();
}
bool destination(const std::string& name,QFileInfo& out,std::string& error){
    if(name.empty()) return fail(error,"VdbBackupNewDirectoryRequired");
    out=QFileInfo(q(name));
    if(out.exists() || redirected(out) || !out.absoluteDir().exists() || out.fileName().isEmpty())
        return fail(error,"VdbBackupNewDirectoryRequired");
    return true;
}
struct Asset { QString hash; qint64 bytes; };
using Assets=QMap<QString,Asset>;
bool safeAsset(const QString& path,const QString& hash){
    if(hash.size()!=64)return false;
    for(const auto c:hash)if(!(c>=u'0'&&c<=u'9')&&!(c>=u'a'&&c<=u'f'))return false;
    const auto stem=QStringLiteral("vdb-assets/")+hash;
    return path==stem+".json" || path==stem+".las" || path==stem+".segy";
}
bool referenceList(const ProjectStore& db,const QDir& source,Assets& assets,std::string& error){
    if(!checkVdbSchema(db,error))return false;
    QSqlQuery q;
    if(!db.exec("SELECT path,hash,bytes FROM vdb_geo_member UNION SELECT path,hash,bytes FROM vdb_exchange_send_file "
        "UNION SELECT stored_path,hash,bytes FROM sources WHERE stored_path LIKE 'vdb-assets/%'",{},error,&q))return false;
    while(q.next()){
        const auto path=q.value(0).toString(),hash=q.value(1).toString();const auto bytes=q.value(2).toLongLong();
        if(!safeAsset(path,hash)||bytes<=0)return fail(error,"VdbBackupInvalidAssetReference");
        const auto existing=assets.constFind(path);
        if(existing!=assets.cend() && (existing->hash!=hash||existing->bytes!=bytes))return fail(error,"VdbBackupContradictoryAssetReference");
        assets.insert(path,{hash,bytes});
        if(assets.size()>200000)return fail(error,"VdbBackupManifestBudgetExceeded");
    }
    if(q.lastError().isValid()){error=s(q.lastError().text());return false;}
    q.finish();
    // A download may have been sealed before a host chose the wellbore or before a
    // projection existed. Its persisted checksum is authoritative at that point.
    if(!db.exec("SELECT DISTINCT local_path,sha FROM vdb_exchange_inbox WHERE local_path IS NOT NULL OR sha IS NOT NULL",{},error,&q))return false;
    while(q.next()){
        const auto path=q.value(0).toString(),hash=q.value(1).toString();
        if(!safeAsset(path,hash))return fail(error,"VdbBackupInvalidInboxAsset");
        const auto bytes=QFileInfo(source.filePath(path)).size();
        if(bytes<=0 || (assets.contains(path)&&assets.value(path).bytes!=bytes))return fail(error,"VdbBackupMissingOrChangedFile");
        assets.insert(path,{hash,bytes});
        if(assets.size()>200000)return fail(error,"VdbBackupManifestBudgetExceeded");
    }
    if(q.lastError().isValid()){error=s(q.lastError().text());return false;}
    return true;
}
QJsonArray entries(const Assets& assets){
    QJsonArray result;
    for(auto i=assets.cbegin();i!=assets.cend();++i)
        result.append(QJsonObject{{"path",i.key()},{"sha256",i->hash},{"bytes",QString::number(i->bytes)}});
    return result;
}
bool copyVerified(const QString& from,const QString& to,const QString& hash,qint64 expected,
                  bool readOnly,const CancelCheck& stop,std::string& error){
    const QFileInfo info(from);
    if(redirected(info)||!info.isFile()||info.size()!=expected)return fail(error,"VdbBackupMissingOrChangedFile");
    QFile in(from),out(to);
    if(!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly|QIODevice::NewOnly))return fail(error,"VdbBackupCopyUnavailable");
    QCryptographicHash digest(QCryptographicHash::Sha256);
    QByteArray buf(1024*1024,Qt::Uninitialized);qint64 total=0;
    while(true){
        if(cancelled(stop,error))return false;
        const auto n=in.read(buf.data(),buf.size());if(n<0)return fail(error,"VdbBackupReadFailed");if(!n)break;
        if(n>expected-total || out.write(buf.constData(),n)!=n)return fail(error,"VdbBackupWriteOrLengthFailure");
        digest.addData(QByteArrayView(buf.constData(),n));total+=n;
    }
    if(total!=expected || QString::fromLatin1(digest.result().toHex())!=hash || !out.flush())return fail(error,"VdbBackupDigestMismatch");
    out.close();
    if(out.error()!=QFileDevice::NoError)return fail(error,"VdbBackupCloseFailed");
    QString onDisk;
    if(!fullFileSha256(to,onDisk,error,stop))return false;
    if(onDisk!=hash)return fail(error,"VdbBackupDigestMismatch");
    if(readOnly && !QFile::setPermissions(to,QFileDevice::ReadOwner|QFileDevice::ReadGroup))return fail(error,"VdbBackupSealFailed");
    return true;
}
bool copyAssets(const QDir& from,const QDir& to,const Assets& assets,const CancelCheck& stop,std::string& error){
    if(redirected(QFileInfo(from.filePath("vdb-assets"))) || !to.mkpath("vdb-assets"))return fail(error,"VdbBackupInvalidAssetDirectory");
    for(auto i=assets.cbegin();i!=assets.cend();++i)
        if(!copyVerified(from.filePath(i.key()),to.filePath(i.key()),i->hash,i->bytes,true,stop,error))return false;
    return true;
}
bool publish(QTemporaryDir& stage,const QFileInfo& target,std::string& error){
    if(!QDir().rename(stage.path(),target.absoluteFilePath()))return fail(error,"VdbBackupPublishFailed");
    stage.setAutoRemove(false);return true;
}
bool describe(ProjectStore& db,const QDir& source,Assets& assets,QJsonObject& descriptor,std::string& error){
    QSqlQuery check;
    if(!db.exec("PRAGMA quick_check(1)",{},error,&check))return false;
    if(!check.next() || check.value(0).toString()!="ok")return fail(error,"VdbBackupDatabaseIntegrityFailure");
    check.finish();
    if(!db.exec("PRAGMA foreign_key_check",{},error,&check))return false;
    if(check.next())return fail(error,"VdbBackupForeignKeyViolation");
    check.finish();
    if(!referenceList(db,source,assets,error))return false;
    ModelChangeHead head;
    if(!readJournalHead(db,head,error)||!head.available)return fail(error,"VdbBackupModelIdentityUnavailable");
    descriptor={{"format","paleo-vdb-backup/1"},{"store",q(head.storeId)},{"generation",q(head.generation)},
        {"sequence",QString::number(head.sequence)},{"assets",entries(assets)}};
    return true;
}
bool quarantine(ProjectStore& db,std::string& error){
    Transaction tx(db,error);if(!tx.active)return false;
    if(!db.exec("CREATE TABLE IF NOT EXISTS vdb_exchange_restore_binding(binding TEXT PRIMARY KEY REFERENCES vdb_exchange_binding(id),"
        "reviewed INTEGER NOT NULL DEFAULT 0,evidence TEXT)",{},error)
        ||!db.exec("CREATE TABLE IF NOT EXISTS vdb_exchange_restore_job(job INTEGER PRIMARY KEY REFERENCES vdb_exchange_job(id),decision TEXT)",{},error)
        ||!db.exec("INSERT INTO vdb_exchange_restore_binding(binding,reviewed,evidence) SELECT id,0,NULL FROM vdb_exchange_binding WHERE 1 "
                    "ON CONFLICT(binding) DO UPDATE SET reviewed=0,evidence=NULL",{},error)
        ||!db.exec("INSERT INTO vdb_exchange_restore_job(job) SELECT id FROM vdb_exchange_job WHERE stage IN (?,?,?) "
            "ON CONFLICT(job) DO UPDATE SET decision=NULL",{int(VdbJobStage::Ready),int(VdbJobStage::Uploading),int(VdbJobStage::Submitting)},error)
        ||!db.exec("UPDATE vdb_exchange_job SET owner=NULL,lease_end=0,generation=generation+1,stage=CASE WHEN stage IN (?,?,?) THEN ? ELSE stage END",
            {int(VdbJobStage::Ready),int(VdbJobStage::Uploading),int(VdbJobStage::Submitting),int(VdbJobStage::SubmissionUnknown)},error)
        ||!db.exec("UPDATE vdb_exchange_inbox SET owner=NULL,lease_end=0,generation=generation+1",{},error))return false;
    return tx.commit(error);
}
}
bool DataService::backupVdbProject(const std::string& output,std::string& error,const CancelCheck& stop)const{
    error.clear();QFileInfo target;
    if(cancelled(stop,error)||!destination(output,target,error))return false;
    QLockFile maintenance(vdbMaintenanceLockPath(impl_->store.root));
    maintenance.setStaleLockTime(0);
    if(!maintenance.tryLock())return fail(error,"VdbAssetMaintenanceBusy");
    QTemporaryDir stage(target.absoluteDir().filePath(".vdb-backup-XXXXXX"));
    if(!stage.isValid())return fail(error,"VdbBackupStageUnavailable");
    const QDir bundle(stage.path());const auto sqlDir=bundle.filePath("snapshot");
    if(!bundle.mkpath("snapshot"))return fail(error,"VdbBackupStageUnavailable");
    const auto sqlite=QDir(sqlDir).filePath("data.sqlite");
    if(!snapshotDatabaseCancellable(s(sqlite),error,stop,300000))return false;
    ProjectStore snapshot;
    if(!snapshot.open(sqlDir,false,{},error,true))return false;
    Assets assets;QJsonObject metadata;
    if(!describe(snapshot,QDir(impl_->store.root),assets,metadata,error))return false;
    snapshot.close();
    QString hash;long long dbBytes=0;
    if(!fullFileSha256(sqlite,hash,error,stop,&dbBytes))return false;
    if(!QFile::rename(sqlite,bundle.filePath("project.sqlite")) || !bundle.rmdir("snapshot"))return fail(error,"VdbBackupSnapshotPublishFailed");
    metadata["databaseSha256"]=hash;metadata["databaseBytes"]=QString::number(dbBytes);
    if(!copyAssets(QDir(impl_->store.root),bundle,assets,stop,error))return false;
    const auto bytes=QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    QFile manifest(bundle.filePath(Manifest));
    if(bytes.size()>MaxManifestBytes||!manifest.open(QIODevice::WriteOnly|QIODevice::NewOnly)
        ||manifest.write(bytes)!=bytes.size()||!manifest.flush())return fail(error,"VdbBackupManifestWriteFailed");
    manifest.close();
    return !cancelled(stop,error)&&publish(stage,target,error);
}
bool DataService::restoreVdbProject(const std::string& input,const std::string& output,std::string& error,const CancelCheck& stop){
    error.clear();QFileInfo target;
    if(input.empty()||cancelled(stop,error)||!destination(output,target,error))return false;
    const QDir bundle(q(input));
    QFile manifest(bundle.filePath(Manifest));
    if(redirected(QFileInfo(bundle.path())) || redirected(QFileInfo(manifest))||!manifest.open(QIODevice::ReadOnly)
        ||manifest.size()<=0||manifest.size()>MaxManifestBytes)return fail(error,"VdbBackupInvalidManifest");
    const auto document=QJsonDocument::fromJson(manifest.read(MaxManifestBytes+1));
    const auto spec=document.object();manifest.close();
    if(!document.isObject()||spec["format"].toString()!="paleo-vdb-backup/1")return fail(error,"VdbBackupUnsupportedManifest");
    QTemporaryDir stage(target.absoluteDir().filePath(".vdb-restore-XXXXXX"));
    if(!stage.isValid())return fail(error,"VdbBackupStageUnavailable");
    const QDir restored(stage.path());
    if(!copyVerified(bundle.filePath("project.sqlite"),restored.filePath("data.sqlite"),
        spec["databaseSha256"].toString(),spec["databaseBytes"].toString().toLongLong(),false,stop,error))return false;
    ProjectStore db;Assets assets;QJsonObject data;
    if(!db.open(restored.path(),false,{},error,true)||!describe(db,bundle,assets,data,error))return false;
    auto asserted=spec;asserted.remove("databaseSha256");asserted.remove("databaseBytes");
    if(asserted!=data)return fail(error,"VdbBackupModelOrManifestMismatch");
    db.close();
    if(!copyAssets(bundle,restored,assets,stop,error) || !db.open(restored.path(),false,{},error) || !quarantine(db,error))return false;
    db.close();
    return !cancelled(stop,error)&&publish(stage,target,error);
}
}
