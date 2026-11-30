#pragma once
#include "paleo_data/vdb_sync.h"
#include "paleo_data/vdb_workstation.h"
#include <QString>
#include <optional>
class QWidget;
class QDialog;
struct VdbProjectPreset {
    paleo::data::VdbBinding binding;
    paleo::data::vdb::ReceiveScope scope;
    QString owners,timeZone;
};
struct VdbWindowOptions {
    std::string channel;
    std::string agentPath;
    std::optional<paleo::data::vdb::SimulatorAgentPorts> simulatorAgent;
    std::optional<paleo::data::vdb::TransportSettings> fixedConnection;
    std::optional<VdbProjectPreset> projectPreset;
    QString localModelCatalog;
};
QDialog* showVdbWorkstation(QWidget* parent,const QString& projectPath,VdbWindowOptions options={});
QDialog* createVdbWorkstation(QWidget* parent,const QString& projectPath,VdbWindowOptions options);
