#include "transport_p.h"
#include <QStorageInfo>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <limits>

namespace paleo::data::vdb {
using Failure = TransportFailure;
TransportError::TransportError(Failure kind, const std::string& message, int status)
    : std::runtime_error(message), kind_(kind), status_(status) {}

namespace wire {
QString q(const std::string& s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
std::string utf(const QString& s) { return s.toUtf8().toStdString(); }
void require(bool ok, const char* message) { if (!ok) throw TransportError(Failure::InvalidArgument, message); }
void check(bool ok, const char* message) { if (!ok) throw TransportError(Failure::Contract, message); }
QJsonArray array(const QJsonValue& v, const char* name) { check(v.isArray(),name); return v.toArray(); }
QJsonObject object(const QJsonValue& v, const char* name) { check(v.isObject(),name); return v.toObject(); }
std::string field(const QJsonObject& o, const char* name, bool mandatory) {
    const auto value = o.value(name);
    if (!mandatory && (value.isUndefined() || value.isNull())) return {};
    check(value.isString(), name);
    const auto text = utf(value.toString());
    check(!mandatory || !text.empty(), name);
    return text;
}
qint64 integer(const QJsonValue& v, const char* name) {
    check(v.isDouble() && v.toInteger(-1) >= 0, name);
    return v.toInteger();
}
QJsonArray strings(const std::vector<std::string>& values) {
    QJsonArray result;
    for (const auto& value : values) { require(!value.empty(),"Empty identifier"); result.append(q(value)); }
    return result;
}
void put(QJsonObject& o, const char* name,const std::string& value) {
    if (!value.empty()) o.insert(name,q(value));
}
void add(QUrlQuery& query,const char* name,const std::string& value) {
    if (!value.empty()) query.addQueryItem(name, QString::fromLatin1(QUrl::toPercentEncoding(q(value))));
}
void paging(int page, int size) { require(page > 0 && size > 0,"Invalid pagination"); }
std::string jsonText(const QJsonValue& v) {
    if (v.isUndefined()) return {};
    const auto bytes = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
    return bytes.mid(1,bytes.size()-2).toStdString();
}
QJsonValue parseValue(const std::string& s) {
    const auto doc = QJsonDocument::fromJson("[" + QByteArray::fromStdString(s) + "]");
    require(doc.isArray() && doc.array().size() == 1,"Metadata requires exactly one JSON value");
    return doc.array().first();
}
void filename(const std::string& value) {
    require(!value.empty() && value != "." && value != "..", "Empty or invalid file name");
    require(std::none_of(value.begin(),value.end(),[](unsigned char ch){
        return ch < 32 || ch == 127 || ch == '/' || ch == '\\' || ch == '"';
    }),"Invalid multipart file name");
}
}
using namespace wire;

namespace {
constexpr int kCancelPollIntervalMs = 100; // Cancellation poll while a request is in flight.
QUrl checkedBase(const std::string& raw) {
    QUrl url(q(raw), QUrl::StrictMode);
    if (!url.isValid() || url.isRelative() || url.host().isEmpty() ||
        (url.scheme() != "https" && url.scheme() != "http") || url.authority().contains('@') ||
        url.hasQuery() || url.hasFragment()) throw TransportError(Failure::Configuration,"Invalid VDB base URL");
    const auto segments = url.path(QUrl::FullyDecoded).split('/');
    if (segments.contains("..") || segments.contains(".") || url.path().contains('\\'))
        throw TransportError(Failure::Configuration,"Invalid VDB base path");
    return url.adjusted(QUrl::StripTrailingSlash);
}
QSslCertificate loadCertificate(const std::string& path) {
    QFile f(q(path));
    if (!f.open(QIODevice::ReadOnly) || f.size() > 1024*1024)
        throw TransportError(Failure::Configuration,"Unable to read configured VDB certificate");
    const auto data = f.readAll();
    auto list = QSslCertificate::fromData(data,QSsl::Pem);
    if (list.isEmpty()) list = QSslCertificate::fromData(data,QSsl::Der);
    if (list.size() != 1 || list.first().isNull())
        throw TransportError(Failure::Configuration,"Expected one VDB certificate");
    return list.first();
}
}
Transport::Impl::Impl(TransportSettings value, std::optional<MultipartProfile> profile)
    : settings(std::move(value)), multipart(std::move(profile)), base(checkedBase(settings.expectedBaseUrl)),
      helper(QStringLiteral("http://127.0.0.1:%1/getTicket").arg(settings.helperPort)),
      decryptHelper(helper.resolved(QUrl(QStringLiteral("/decryptTicket")))) {
    require(QCoreApplication::instance(),"Transport requires a running Qt application");
    require(!settings.software.empty() && !settings.softwareVersion.empty(),"Missing registered software identity");
    require(settings.helperPort > 0 && settings.helperPort <= 65535,"Invalid helper port");
    require(settings.inactivityTimeoutMs > 0 && settings.maxControlBytes > 0 && settings.maxDownloadBytes > 0,
            "Invalid transport budget");
    network.setProxy(QNetworkProxy::NoProxy);
    if ((settings.trust == TrustMode::DevelopmentHttp) != (base.scheme() == "http"))
        throw TransportError(Failure::Configuration,"VDB protocol differs from the configured trust mode");
    if (base.scheme() == "https") {
        if (!QSslSocket::supportsSsl()) throw TransportError(Failure::Configuration,"TLS backend unavailable");
        auto root = loadCertificate(settings.trustAnchorFile);
        if (!root.isSelfSigned()) throw TransportError(Failure::Configuration,"VDB trust anchor must be self-signed");
        tls = QSslConfiguration::defaultConfiguration();
        tls.setCaCertificates({root});
        tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        if (settings.trust == TrustMode::SiteHttps) {
            const auto issuer = loadCertificate(settings.intermediateCaFile);
            if (issuer.isSelfSigned() || issuer == root)
                throw TransportError(Failure::Configuration,"Site intermediate is not a trust anchor");
            intermediate = issuer;
        }
    }
    if (multipart) {
        require(!multipart->contractReference.empty(),"Missing deployment multipart contract reference");
        constexpr qint64 decimal = 4000000000LL, binary = 4294967296LL;
        const auto n = multipart->firstMultipartByte;
        require(n == decimal || n == decimal+1 || n == binary || n == binary+1,"Unknown 4 GB threshold");
    }
}
void Transport::Impl::clear() {
    ticket.fill('\0'); ticket.clear();
    network.clearAccessCache();
}
namespace {
TransportSettings withHelperPort(TransportSettings settings, unsigned short port) {
    settings.helperPort = port;
    return settings;
}
}
Transport::Transport(TransportSettings settings, std::optional<MultipartProfile> multipart)
    : impl_(std::make_unique<Impl>(std::move(settings), std::move(multipart))) {}
Transport::Transport(TransportSettings settings, std::optional<MultipartProfile> multipart, unsigned short helperPort)
    : Transport(withHelperPort(std::move(settings), helperPort), std::move(multipart)) {}
Transport::~Transport() = default;
const TransportSettings& Transport::settings() const noexcept { return impl_->settings; }
const std::optional<MultipartProfile>& Transport::multipartProfile() const noexcept { return impl_->multipart; }
void Transport::clearSession() { impl_->clear(); }
void Transport::setCancelCheck(CancelCheck cancelled) { impl_->cancelled = std::move(cancelled); }
QUrl Transport::Impl::target(const QByteArray& path, const QUrlQuery& query) const {
    auto url = QUrl::fromEncoded(base.toEncoded() + path, QUrl::StrictMode);
    if (!query.isEmpty()) url.setQuery(query);
    return url;
}
QNetworkRequest Transport::Impl::request(const QUrl& url, bool helperRequest) {
    require(network.thread()==QThread::currentThread(),"Transport called from a different thread");
    QNetworkRequest r(url);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    r.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::Http2AllowedAttribute,false);
    r.setTransferTimeout(settings.inactivityTimeoutMs);
    r.setRawHeader("Accept-Encoding","identity");
    if (!helperRequest) {
        if (ticket.isEmpty()) throw TransportError(Failure::Authentication,"VDB session requires authentication");
        if (url.scheme()=="https") r.setSslConfiguration(tls);
        r.setRawHeader("Ticket",ticket);
    }
    return r;
}
QByteArray Transport::Impl::receive(QNetworkReply* raw, QIODevice* output, DownloadReceipt* receipt) {
    std::unique_ptr<QNetworkReply> reply(raw);
    constexpr qsizetype block = 64*1024;
    reply->setReadBufferSize(4*block);
    QByteArray body;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 size = 0;
    const auto limit = output ? settings.maxDownloadBytes : settings.maxControlBytes;
    std::optional<Failure> localFailure;
    bool checkedLength=false;
    auto checkBudget=[&]{
        if(checkedLength || !reply->hasRawHeader("Content-Length") || localFailure)return;
        bool ok=false;const auto bytes=reply->rawHeader("Content-Length").toLongLong(&ok);
        checkedLength=true;
        if(!ok || bytes<0)localFailure=Failure::Contract;
        else if(bytes>limit)localFailure=Failure::Limit;
        else if(auto* file=qobject_cast<QFile*>(output)){
            QStorageInfo volume(QFileInfo(file->fileName()).absolutePath());
            if(volume.isValid() && volume.isReady() && volume.bytesAvailable()>=0 && bytes>volume.bytesAvailable())
                localFailure=Failure::LocalFile;
        }
        if(localFailure)reply->abort();
    };
    auto drain = [&] {
        checkBudget();
        while (reply->bytesAvailable()>0 && !localFailure) {
            if (cancelled && cancelled()) { localFailure = Failure::Cancelled;reply->abort();break; }
            const auto bytes = reply->read(block);
            if (bytes.isEmpty()) break;
            if (bytes.size()>limit-size) localFailure = Failure::Limit;
            else if (output && output->write(bytes)!=bytes.size()) localFailure=Failure::LocalFile;
            if (localFailure) { reply->abort(); break; }
            size+=bytes.size();
            if (output) hash.addData(bytes);
            else body+=bytes;
        }
    };
    QEventLoop loop;
    QTimer idle;
    idle.setSingleShot(true);
    idle.setInterval(settings.inactivityTimeoutMs);
    QObject::connect(&idle,&QTimer::timeout,&loop,[&]{ reply->abort(); });
    // Cancellation is also polled while no block arrives, so a stalled or uploading request
    // stops without waiting for the inactivity timeout.
    QTimer cancelPoll;
    QObject::connect(&cancelPoll,&QTimer::timeout,&loop,[&]{
        if (!localFailure && cancelled && cancelled()) { localFailure = Failure::Cancelled;reply->abort(); }
    });
    QObject::connect(reply.get(),&QNetworkReply::metaDataChanged,&loop,checkBudget);
    QObject::connect(reply.get(),&QNetworkReply::readyRead,&loop,[&]{idle.start();drain();});
    QObject::connect(reply.get(),&QNetworkReply::uploadProgress,&loop,[&](qint64,qint64){idle.start();});
    QObject::connect(reply.get(),&QNetworkReply::finished,&loop,&QEventLoop::quit);
    if (reply->url().scheme()=="https")
        installPeerValidation(*reply,tls.caCertificates().front(),intermediate,settings.trust);
    cancelPoll.start(kCancelPollIntervalMs);
    if (!reply->isFinished()) { idle.start();loop.exec(QEventLoop::ExcludeUserInputEvents); }
    drain();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (localFailure == Failure::Cancelled) throw TransportError(Failure::Cancelled,"VDB request cancelled",status);
    if (localFailure) throw TransportError(*localFailure,"VDB response exceeds budget or local write failed",status);
    if (status == 401) { clear(); throw TransportError(Failure::Authentication,"VDB authentication expired",status); }
    if (status == 403) throw TransportError(Failure::Permission,"VDB operation not permitted",status);
    if (reply->error()==QNetworkReply::SslHandshakeFailedError || reply->property("vdbTrustFailed").toBool())
        throw TransportError(Failure::Configuration,"VDB TLS identity or certificate chain validation failed",status);
    if (status>=300 && status<400) throw TransportError(Failure::Configuration,"VDB redirects are not permitted",status);
    if (reply->error()!=QNetworkReply::NoError || status!=200)
        throw TransportError(Failure::Network,"VDB request did not complete successfully",status);
    bool lengthOk=false;
    const auto declared = reply->rawHeader("Content-Length").toLongLong(&lengthOk);
    if (reply->hasRawHeader("Content-Length") && (!lengthOk || declared!=size))
        throw TransportError(Failure::Contract,"VDB response length mismatch",status);
    const auto mime = reply->rawHeader("Content-Type").toLower().split(';').front().trimmed();
    if (output) {
        const auto disposition = reply->rawHeader("Content-Disposition");
        check(!disposition.trimmed().isEmpty(),"VDB file response lacks Content-Disposition");
        check(mime!="text/html" && mime!="application/xhtml+xml","VDB returned an HTML page");
        receipt->bytes=size;
        receipt->sha256=hash.result().toHex().toStdString();
        receipt->contentDisposition=disposition.toStdString();
    } else if (reply->url()!=helper && reply->url()!=decryptHelper) {
        check(mime=="application/json","VDB control response must be application/json");
    }
    return body;
}
QJsonValue Transport::Impl::decoded(QNetworkReply* reply) {
    const bool isHelper = reply->url()==helper || reply->url()==decryptHelper;
    const auto doc = QJsonDocument::fromJson(receive(reply));
    check(doc.isObject(),"Invalid VDB control response");
    const auto obj = doc.object();
    const auto code = integer(obj.value("code"),"Invalid VDB business code");
    if (code!=0) {
        // The helper may return credential context. Only expose this known status.
        if(isHelper){
            const auto reason=obj.value("msg").toString().trimmed();
            if(reason=="Credential not found")
                throw TransportError(Failure::Authentication,"Workstation helper has no delegated credential (Credential not found)",200);
            throw TransportError(Failure::Authentication,"Workstation helper rejected the request (code "+std::to_string(code)+")",200);
        }
        QByteArray detail = obj.value("msg").toString().toUtf8();
        if (!ticket.isEmpty()) detail.replace(ticket,"[redacted]");
        throw TransportError(Failure::RemoteFailure,
                             "VDB business failure " + std::to_string(code) + ": " + detail.left(512).toStdString(),200);
    }
    return obj.value("data");
}
QJsonValue Transport::Impl::get(const QByteArray& path,const QUrlQuery& query) {
    return decoded(network.get(request(target(path,query))));
}
QJsonValue Transport::Impl::post(const QByteArray& path,const QJsonValue& value,const QUrlQuery& query) {
    auto r = request(target(path,query));
    QByteArray body;
    if (!value.isUndefined()) {
        r.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        body = value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
                               : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
    }
    return decoded(network.post(r,body));
}
QJsonValue Transport::Impl::form(const QByteArray& path,QHttpMultiPart& multipartBody) {
    return decoded(network.post(request(target(path)),&multipartBody));
}
void Transport::authenticate() {
    auto& i=*impl_;
    i.clear();
    auto r=i.request(i.helper,true);
    r.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    const auto body = QJsonDocument(QJsonObject{{"software",q(i.settings.software)},
                                                {"softwareVersion",q(i.settings.softwareVersion)}}).toJson(QJsonDocument::Compact);
    const auto obj = object(i.decoded(i.network.post(r,body)),"Invalid helper response");
    if (field(obj,"software")!=i.settings.software || field(obj,"softwareVersion")!=i.settings.softwareVersion)
        throw TransportError(Failure::Authentication,"Helper session belongs to another software identity");
    if (checkedBase(field(obj,"domain")) != i.base)
        throw TransportError(Failure::Configuration,"Helper returned an unexpected VDB endpoint");
    auto candidate=QByteArray::fromStdString(field(obj,"ticket"));
    check(std::all_of(candidate.begin(),candidate.end(),[](unsigned char b){return b>=33 && b<127;}),
          "Invalid helper credential");
    i.ticket=std::move(candidate);
}
WorkstationUser Transport::localUser() {
    auto& i=*impl_;
    if(i.ticket.isEmpty())throw TransportError(Failure::Authentication,"No authenticated workstation session");
    auto r=i.request(i.decryptHelper,true);
    r.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    const auto body=QJsonDocument(QJsonObject{{"ticket",QString::fromLatin1(i.ticket)}}).toJson(QJsonDocument::Compact);
    const auto obj=object(i.decoded(i.network.post(r,body)),"Invalid local user response");
    WorkstationUser user{field(obj,"software"),field(obj,"softwareVersion"),field(obj,"loginName")};
    if(user.software!=i.settings.software || user.softwareVersion!=i.settings.softwareVersion){
        i.clear();
        throw TransportError(Failure::Authentication,"Local user belongs to another software session");
    }
    return user;
}
} // namespace paleo::data::vdb
