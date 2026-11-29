#include "store/vdb_project_store.h"
#include "file_digest.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QTemporaryFile>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace paleo::data::detail {
QString vdbMaintenanceLockPath(const QString& root){
    auto path=QFileInfo(root).canonicalFilePath();
#ifdef Q_OS_WIN
    path=path.toCaseFolded();
#endif
    const auto key=QCryptographicHash::hash(path.toUtf8(),QCryptographicHash::Sha256).toHex();
    return QDir::temp().filePath("paleo-vdb-assets-"+QString::fromLatin1(key)+".lock");
}
namespace {
#ifdef Q_OS_WIN
QString identity(HANDLE handle){
    BY_HANDLE_FILE_INFORMATION i{};
    if(!GetFileInformationByHandle(handle,&i) || i.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))return {};
    return QString("%1/%2/%3/%4/%5").arg(i.dwVolumeSerialNumber).arg(i.nFileIndexHigh).arg(i.nFileIndexLow)
            .arg(i.ftLastWriteTime.dwHighDateTime).arg(i.ftLastWriteTime.dwLowDateTime);
}
#else
QString identity(int fd){
    struct stat i{};
    if(fstat(fd,&i)!=0 || !S_ISREG(i.st_mode))return {};
    return QString("%1/%2/%3/%4").arg(qulonglong(i.st_dev)).arg(qulonglong(i.st_ino)).arg(qlonglong(i.st_size)).arg(qlonglong(i.st_mtime));
}
#endif
QString heldIdentity(const VdbAsset& a){
#ifdef Q_OS_WIN
    return identity(a.readLease.get());
#else
    return identity(*static_cast<int*>(a.readLease.get()));
#endif
}
}
bool sameLeasedVdbAsset(const ProjectStore& store,const VdbAsset& held,const QString& relative,
                        const QString& digest,long long size){
#ifdef Q_OS_WIN
    if(!held.readLease || relative!=held.relativePath || digest!=held.sha256 || size!=held.bytes ||
       QDir(store.root).filePath(relative)!=held.absolutePath)return false;
    const auto path=held.absolutePath;
    if(QFileInfo(QDir(store.root).filePath("vdb-assets")).isJunction())return false;
    HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,
                         OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    const auto closer=std::shared_ptr<void>(h,[](void* f){CloseHandle(f);});
    const auto current=identity(h);
    return !current.isEmpty() && current==heldIdentity(held);
#else
    // Advisory file locks cannot establish immutability against external writers.
    Q_UNUSED(store);Q_UNUSED(held);Q_UNUSED(relative);Q_UNUSED(digest);Q_UNUSED(size);
    return false;
#endif
}
bool openVdbAsset(const ProjectStore& st,const QString& relative,const QString& digest,long long size,
                  VdbAsset& result,std::string& error,const CancelCheck& cancelled){
    result={};
    static const QRegularExpression valid("^vdb-assets/([0-9a-f]{64})\\.(json|las|segy)$");
    const auto match=valid.match(relative);
    if(!match.hasMatch() || match.captured(1)!=digest || size<=0){error="VdbStoredAssetIdentityInvalid";return false;}
    const QDir root(st.root);
    const auto path=root.filePath(relative);
    if(QFileInfo(root.filePath("vdb-assets")).isSymLink() || QFileInfo(root.filePath("vdb-assets")).isJunction() || QFileInfo(path).isSymLink() ||
       !QFileInfo(path).isFile()){error="VdbAssetInvalid";return false;}
    std::shared_ptr<void> lease;
#ifdef Q_OS_WIN
    HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE){error="VdbAssetBusy";return false;}
    lease=std::shared_ptr<void>(h,[](void* f){CloseHandle(f);});
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(h,&info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
       !(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY)){error="VdbAssetNotImmutable";return false;}
#else
    const int fd=::open(QFile::encodeName(path).constData(),O_RDONLY|O_NOFOLLOW);
    if(fd<0){error="VdbAssetUnavailable";return false;}
    lease=std::shared_ptr<void>(new int(fd),[](void* p){auto* handle=static_cast<int*>(p);::close(*handle);delete handle;});
    if(flock(fd,LOCK_SH|LOCK_NB)!=0){error="VdbAssetBusy";return false;}
#endif
    QString storedHash;
    if(!fullFileSha256(path,storedHash,error,cancelled))return false;
    if(storedHash!=digest || QFileInfo(path).size()!=size){error="VdbStoredAssetMismatch";return false;}
    result={relative,path,digest,size,std::move(lease)};
    return true;
}
bool sealVdbAsset(const ProjectStore& st,const QString& input,VdbFileFormat format,
                  const std::string& expected,VdbAsset& result,std::string& error,const CancelCheck& cancelled) {
    result={};
    QString suffix;
    switch(format) {
    case VdbFileFormat::Json:suffix=".json";break;
    case VdbFileFormat::Las:suffix=".las";break;
    case VdbFileFormat::SegY:suffix=".segy";break;
    default:error="VdbUnknownFileFormat";return false;
    }
    QDir root(st.root);
    const QString folder="vdb-assets";
    if(!root.mkpath(folder)||QFileInfo(root.filePath(folder)).isSymLink()||QFileInfo(root.filePath(folder)).isJunction()){error="VdbAssetDirectoryUnavailable";return false;}
    if(!expected.empty()){
        const auto digest=q(expected).toLower();
        const auto relative=folder+"/"+digest+suffix;
        if(QFileInfo(input).absoluteFilePath()==QFileInfo(root.filePath(relative)).absoluteFilePath())
            return openVdbAsset(st,relative,digest,QFileInfo(input).size(),result,error,cancelled);
        static const QRegularExpression sha256("^[0-9a-f]{64}$");
        if(!sha256.match(digest).hasMatch()){error="VdbAssetInvalidDigest";return false;}
        if(QFileInfo(root.filePath(relative)).isFile()){
            QString incoming;
            if(!fullFileSha256(input,incoming,error,cancelled))return false;
            if(incoming!=digest){error="VdbAssetIncompleteOrDigestMismatch";return false;}
            return openVdbAsset(st,relative,digest,QFileInfo(input).size(),result,error,cancelled);
        }
    }
    QFile source(input);
    if(!QFileInfo(source).isFile() || !source.open(QIODevice::ReadOnly)){error="VdbSourceUnavailable";return false;}
    const QStorageInfo volume(root.filePath(folder));
    if(volume.isValid() && volume.isReady() && volume.bytesAvailable()>=0 && source.size()>volume.bytesAvailable()){
        error="VdbAssetInsufficientSpace";return false;
    }
    QTemporaryFile tmp(root.filePath(folder+"/.incoming-XXXXXX"));
    if(!tmp.open()){error="VdbAssetStagingUnavailable";return false;}
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buf(1024*1024,Qt::Uninitialized);
    qint64 size=0;
    while(true){
        if(cancelled && cancelled()){error="cancelled";return false;}
        const auto n=source.read(buf.data(),buf.size());
        if(n<0){error="VdbSourceReadFailed";return false;}
        if(!n) break;
        if(tmp.write(buf.constData(),n)!=n){error="VdbAssetWriteFailed";return false;}
        hash.addData(QByteArrayView(buf.constData(),n));size+=n;
    }
    const auto digest=QString::fromLatin1(hash.result().toHex());
    if(!size || (!expected.empty() && digest.compare(q(expected),Qt::CaseInsensitive)!=0)){
        error="VdbAssetIncompleteOrDigestMismatch";return false;
    }
    const QString relative=folder+"/"+digest+suffix, path=root.filePath(relative);
    if(!tmp.flush()){error="VdbAssetFlushFailed";return false;}
    tmp.close();
    bool created=false;
    if(!QFileInfo::exists(path)){
        if(tmp.rename(path)){
            tmp.setAutoRemove(false);
            if(!QFile::setPermissions(path,QFileDevice::ReadOwner|QFileDevice::ReadGroup)){
                error="VdbAssetReadOnlyFailed";return false;
            }
            created=true;
        }else if(!QFileInfo::exists(path)){error="VdbAssetPublishFailed";return false;}
    }
    if(!openVdbAsset(st,relative,digest,size,result,error,cancelled))return false;
    if(!created)return true;
    const auto key=heldIdentity(result);
    if(key.isEmpty()){error="VdbAssetIdentityUnavailable";return false;}
    return st.exec("INSERT INTO vdb_exchange_owned_asset(path,identity,bytes,created) VALUES(?,?,?,unixepoch()) "
                   "ON CONFLICT(path) DO UPDATE SET identity=excluded.identity,bytes=excluded.bytes,created=excluded.created",
                   {relative,key,size},error);
}

namespace {
constexpr auto unreferenced=
    "NOT EXISTS(SELECT 1 FROM vdb_geo_member WHERE path=a.path) "
    "AND NOT EXISTS(SELECT 1 FROM vdb_exchange_send_file WHERE path=a.path) "
    "AND NOT EXISTS(SELECT 1 FROM vdb_exchange_inbox WHERE local_path=a.path) "
    "AND NOT EXISTS(SELECT 1 FROM sources WHERE stored_path=a.path)";
// A writable exclusive handle cannot coexist with a publisher's read lease.
bool removeOwned(const QString& path,const QString& expected,bool& removed){
    removed=false;
#ifdef Q_OS_WIN
    HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),DELETE|FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES,
                         0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)return true;
    const auto closer=std::shared_ptr<void>(h,[](void* f){CloseHandle(f);});
    if(identity(h)!=expected)return true;
    FILE_BASIC_INFO info{};
    if(!GetFileInformationByHandleEx(h,FileBasicInfo,&info,sizeof(info)))return false;
    const auto original=info;
    info.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
    if(!info.FileAttributes)info.FileAttributes=FILE_ATTRIBUTE_NORMAL;
    if(!SetFileInformationByHandle(h,FileBasicInfo,&info,sizeof(info)))return false;
    FILE_DISPOSITION_INFO disposition{TRUE};
    if(!SetFileInformationByHandle(h,FileDispositionInfo,&disposition,sizeof(disposition))){
        info=original;SetFileInformationByHandle(h,FileBasicInfo,&info,sizeof(info));return false;
    }
#else
    const auto bytes=QFile::encodeName(path);
    const int fd=::open(bytes.constData(),O_RDONLY|O_NOFOLLOW);
    if(fd<0)return true;
    const auto closer=std::shared_ptr<int>(new int(fd),[](int* p){::close(*p);delete p;});
    if(flock(fd,LOCK_EX|LOCK_NB)!=0 || identity(fd)!=expected)return true;
    if(::unlink(bytes.constData())!=0)return false;
#endif
    removed=true;return true;
}
}
}

namespace paleo::data {
bool VdbProject::collectUnusedAssets(int retention,int limit,bool remove,VdbAssetCollection& out,std::string& error){
    using namespace detail;
    error.clear();out={};auto& store=service_.impl_->store;
    if(retention<0 || limit<1 || limit>1000 || (remove && store.readOnly)){error="VdbInvalidCollectionRequest";return false;}
    if(!checkVdbSchema(store,error))return false;
    QLockFile maintenance(vdbMaintenanceLockPath(store.root));
    maintenance.setStaleLockTime(0);
    if(remove && !maintenance.tryLock()){error="VdbAssetMaintenanceBusy";return false;}
    const QDir root(store.root);
    const QFileInfo folder(root.filePath("vdb-assets"));
    if(folder.isSymLink()||folder.isJunction()){error="VdbAssetDirectoryUnavailable";return false;}
    struct Candidate{QString relative,identity;long long bytes;};
    std::vector<Candidate> candidates;
    QSqlQuery rows;
    if(!store.exec("SELECT path,identity,bytes FROM vdb_exchange_owned_asset a WHERE created<=unixepoch()-? AND "+
        QString::fromLatin1(unreferenced)+" ORDER BY created,path LIMIT ?",{retention,limit},error,&rows))return false;
    while(rows.next())candidates.push_back({rows.value(0).toString(),rows.value(1).toString(),rows.value(2).toLongLong()});
    rows.finish();
    static const QRegularExpression valid("^vdb-assets/[0-9a-f]{64}\\.(json|las|segy)$");
    for(const auto& item:candidates){
        ++out.examined;
        if(!valid.match(item.relative).hasMatch() || item.identity.isEmpty())continue;
        ++out.eligible;
        if(!remove)continue;
        Transaction tx(store,error);
        if(!tx.active)return false;
        // Acquire the writer lock before rechecking references and file identity.
        if(!store.exec("DELETE FROM vdb_exchange_owned_asset AS a WHERE path=? AND identity=? AND "+
            QString::fromLatin1(unreferenced),{item.relative,item.identity},error,&rows))return false;
        const bool claimed=rows.numRowsAffected()==1;rows.finish();
        if(!claimed)continue;
        bool removed=false;
        const auto path=root.filePath(item.relative);
        if(!removeOwned(path,item.identity,removed)){error="VdbAssetRemovalFailed";return false;}
        if(!removed && QFileInfo::exists(path))continue;
        if(!tx.commit(error))return false;
        if(removed){++out.removed;out.bytesRemoved+=item.bytes;}
    }
    return true;
}
}
