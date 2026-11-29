#pragma once
#include "ipc_p.h"
#include "paleo_data/vdb_sync.h"

namespace paleo::data::vdb::ipc {
QJsonObject encode(const VdbBinding&); VdbBinding decodeBinding(const QJsonObject&);
QJsonObject encode(const VdbSendOptions&); VdbSendOptions decodeTarget(const QJsonObject&);
QJsonObject encode(const VdbJob&); VdbJob decodeJob(const QJsonObject&);
QJsonObject encode(const ReceiveTask&); ReceiveTask decodeTask(const QJsonObject&);
QJsonObject encode(const ReceiveScope&); ReceiveScope decodeScope(const QJsonObject&);
QJsonObject encode(const WorkspaceRef&); WorkspaceRef decodeWorkspace(const QJsonObject&);
QJsonObject encode(const AgentConnection&); AgentConnection decodeConnection(const QJsonObject&);
QJsonArray encodeOwners(const std::vector<WellboreRef>&); std::vector<WellboreRef> decodeOwners(const QJsonArray&);
QJsonObject encode(const Subscription&); Subscription decodeSubscription(const QJsonObject&);
QJsonArray encodeIds(const std::vector<long long>&); std::vector<long long> decodeIds(const QJsonArray&);
QJsonObject projectCommand(const QString& operation,const QJsonObject& data,const QString& workerId,const QString& stateFile,const ConnectionFactory&);
void releaseReviewedFence(const QString& stateFile,const WorkspaceRef&,const VdbJob&);
QJsonObject browse(const QString& op,const QJsonObject& data,const ConnectionFactory&);
WorkspaceRef openWorkspace(DataService&,const WorkspaceRef& expected,bool readOnly,bool identify);
QJsonObject subscriptionCommand(const QString& stateFile,const QString& op,const QJsonObject& data);
void advanceSubscriptions(const QString& stateFile,const QString& workerId,const ConnectionFactory&);
}
