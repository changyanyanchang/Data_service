#pragma once
#include "paleo_data/vdb_workstation.h"
#include <QJsonObject>
#include <QLocalSocket>
#include <QByteArray>
#include <functional>

namespace paleo::data::vdb::ipc {
constexpr int majorVersion=1;
constexpr quint32 maximumFrame=1024*1024;
QString serverName(const std::string& channel);
QString subscriptionFileName(const std::string& channel);
QString storageDirectory();
void verifyPeer(QLocalSocket&,bool serverSide=false);
QByteArray frame(const QJsonObject&);
quint32 payloadSize(const QByteArray&);
QJsonObject readObject(const QByteArray&);
QJsonObject encodeSettings(const TransportSettings&);
TransportSettings decodeSettings(const QJsonObject&);
using ConnectionFactory=std::function<std::unique_ptr<Transport>(const AgentConnection&)>;
QJsonObject probe(const QJsonObject&,const ConnectionFactory&);
QJsonObject call(const std::string& channel,const QString& operation,const QJsonObject& data,int timeoutMs);
}
