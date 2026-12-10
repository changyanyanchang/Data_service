#pragma once

#include "paleo_data/vdb_transport.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QSslCertificate>
#include <QUrlQuery>
#include <functional>
#include <map>

class QHttpMultiPart;
namespace paleo::data::vdb {

void installPeerValidation(QNetworkReply&, const QSslCertificate&, const QSslCertificate&, TrustMode);

namespace wire {
QString q(const std::string&);
std::string utf(const QString&);
void require(bool, const char*);
void check(bool, const char*);
QJsonArray array(const QJsonValue&, const char*);
QJsonObject object(const QJsonValue&, const char*);
std::string field(const QJsonObject&, const char*, bool mandatory = true);
qint64 integer(const QJsonValue&, const char*);
QJsonArray strings(const std::vector<std::string>&);
void put(QJsonObject&, const char*, const std::string&);
void add(QUrlQuery&, const char*, const std::string&);
void paging(int, int);
QJsonValue parseValue(const std::string&);
std::string jsonText(const QJsonValue&);
void filename(const std::string&);
}

class Transport::Impl {
public:
    Impl(TransportSettings, std::optional<MultipartProfile>);
    TransportSettings settings;
    std::optional<MultipartProfile> multipart;
    CancelCheck cancelled; // Polled while a request is in flight; see Transport::setCancelCheck.
    QNetworkAccessManager network;
    QUrl base, helper, decryptHelper;
    QSslConfiguration tls;
    QSslCertificate intermediate;
    QByteArray ticket;
    void clear();
    QUrl target(const QByteArray& path, const QUrlQuery& query = {}) const;
    QNetworkRequest request(const QUrl&, bool helperRequest = false);
    // Limit body bytes while receiving, including after transfer decoding by Qt.
    QByteArray receive(QNetworkReply*, QIODevice* output = nullptr, DownloadReceipt* receipt = nullptr);
    QJsonValue decoded(QNetworkReply*);
    QJsonValue get(const QByteArray& path, const QUrlQuery& query = {});
    QJsonValue post(const QByteArray& path, const QJsonValue& body = QJsonValue::Undefined,
                    const QUrlQuery& query = {});
    QJsonValue form(const QByteArray& path, QHttpMultiPart&);
    void ensureMultipart() const;
};

} // namespace paleo::data::vdb
