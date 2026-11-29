#include "ipc_p.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtEndian>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace paleo::data::vdb::ipc {
namespace {
[[noreturn]] void invalid(const char* message){throw TransportError(TransportFailure::InvalidArgument,message);}
#ifdef Q_OS_WIN
QByteArray sidFor(HANDLE process) {
    HANDLE token=nullptr;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token)) return {};
    DWORD size=0;
    GetTokenInformation(token,TokenUser,nullptr,0,&size);
    QByteArray data(size,Qt::Uninitialized);
    const bool ok=GetTokenInformation(token,TokenUser,data.data(),size,&size);
    CloseHandle(token);
    if(!ok)return {};
    auto* sid=reinterpret_cast<const TOKEN_USER*>(data.constData())->User.Sid;
    return QByteArray(static_cast<const char*>(sid),GetLengthSid(sid));
}
#endif
}
QString storageDirectory(){
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("PaleoDataService/Vdb");
}
QString serverName(const std::string& channel) {
    const auto label=QString::fromStdString(channel);
    static const QRegularExpression valid("^[a-zA-Z0-9_-]{0,64}$");
    if(!valid.match(label).hasMatch()) invalid("Invalid workstation channel");
    QByteArray id;
#ifdef Q_OS_WIN
    id=sidFor(GetCurrentProcess());
    DWORD session=0;
    if(id.isEmpty() || !ProcessIdToSessionId(GetCurrentProcessId(),&session)) invalid("Cannot identify Windows user session");
    id+=":"+QByteArray::number(session);
#else
    id=QByteArray::number(qulonglong(geteuid()));
#endif
    id+=":"+label.toUtf8();
    return "paleo-vdb-"+QCryptographicHash::hash(id,QCryptographicHash::Sha256).toHex().left(32);
}
QString subscriptionFileName(const std::string& channel){
    // The directory is per user. The file survives a new logon session number.
    return "subscriptions-"+QString::fromLatin1(QCryptographicHash::hash(
        QByteArray::fromStdString(channel),QCryptographicHash::Sha256).toHex().left(32));
}
void verifyPeer(QLocalSocket& socket,bool serverSide) {
#ifdef Q_OS_WIN
    ULONG pid=0;
    auto handle=reinterpret_cast<HANDLE>(socket.socketDescriptor());
    if(!(serverSide?GetNamedPipeClientProcessId(handle,&pid):GetNamedPipeServerProcessId(handle,&pid)))
        throw TransportError(TransportFailure::Permission,"Cannot verify local VDB agent");
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    auto actual=process?sidFor(process):QByteArray();
    if(process) CloseHandle(process);
    DWORD theirs=0,ours=0;
    if(actual.isEmpty() || actual!=sidFor(GetCurrentProcess()) || !ProcessIdToSessionId(pid,&theirs) ||
       !ProcessIdToSessionId(GetCurrentProcessId(),&ours) || theirs!=ours)
        throw TransportError(TransportFailure::Permission,"VDB agent belongs to another user or session");
#else
    Q_UNUSED(socket);
    Q_UNUSED(serverSide);
#endif
}
QByteArray frame(const QJsonObject& json) {
    const auto bytes=QJsonDocument(json).toJson(QJsonDocument::Compact);
    if(bytes.size()>maximumFrame) invalid("IPC frame exceeds size limit");
    QByteArray out(4,Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(bytes.size()),out.data());
    out+=bytes;return out;
}
quint32 payloadSize(const QByteArray& bytes) {
    if(bytes.size()<4) invalid("Incomplete IPC frame header");
    auto size=qFromBigEndian<quint32>(bytes.constData());
    if(!size || size>maximumFrame) invalid("Invalid IPC frame size");
    return size;
}
QJsonObject readObject(const QByteArray& data) {
    auto doc=QJsonDocument::fromJson(data);
    if(!doc.isObject())invalid("Invalid IPC object");
    return doc.object();
}
QJsonObject encodeSettings(const TransportSettings& s) {
    return {{"software",QString::fromStdString(s.software)},{"version",QString::fromStdString(s.softwareVersion)},
        {"base",QString::fromStdString(s.expectedBaseUrl)},{"trust",int(s.trust)},{"anchor",QString::fromStdString(s.trustAnchorFile)},
        {"issuer",QString::fromStdString(s.intermediateCaFile)},{"timeout",s.inactivityTimeoutMs},
        {"maxFile",qint64(s.maxDownloadBytes)},{"maxControl",qint64(s.maxControlBytes)}};
}
TransportSettings decodeSettings(const QJsonObject& o) {
    TransportSettings s;
    auto text=[&](const char* key){return o.value(key).toString().toStdString();};
    s.software=text("software");s.softwareVersion=text("version");s.expectedBaseUrl=text("base");
    const auto mode=o.value("trust").toInt(-1);
    if(mode<int(TrustMode::DevelopmentHttp)||mode>int(TrustMode::SiteHttps))invalid("Invalid trust setting");
    s.trust=TrustMode(mode);s.trustAnchorFile=text("anchor");s.intermediateCaFile=text("issuer");
    s.inactivityTimeoutMs=o.value("timeout").toInt(-1);s.maxDownloadBytes=o.value("maxFile").toInteger(-1);
    s.maxControlBytes=o.value("maxControl").toInteger(-1);
    if(s.inactivityTimeoutMs<=0 || s.inactivityTimeoutMs>600000 || s.maxControlBytes<=0 || s.maxDownloadBytes<=0)
        invalid("Invalid transfer limits");
    return s;
}
} // namespace paleo::data::vdb::ipc
