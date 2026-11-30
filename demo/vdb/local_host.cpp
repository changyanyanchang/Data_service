#include "local_host.h"
#include "window.h"
#include "simulator_profile.h"
#include "paleo_data/service.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>

namespace {
std::optional<VdbProjectPreset> fixturePreset(const QString& directory,const paleo::data::vdb::TransportSettings& connection){
    using namespace paleo::data;
    DataService db;
    std::string error;
    if(!db.openProjectReadOnly(directory.toStdString(),error) || db.projectName()!="VDB 本地模拟工区")return {};
    VdbProjectPreset preset;
    if(!VdbProject(db).binding("sim-side-strata",preset.binding,error) ||
       preset.binding.environment!=connection.expectedBaseUrl ||
       preset.binding.software!=connection.software || preset.binding.softwareVersion!=connection.softwareVersion)return {};
    preset.scope.bindingId=preset.binding.id;
    preset.scope.packageId="sim-package-1";
    preset.scope.bot="wellbore";
    preset.scope.bos={"SYN-01-SIDE"};
    preset.timeZone="UTC";
    std::optional<WellboreRef> bore;
    if(db.findWellbore(ExternalWellboreKey{"simulator",preset.binding.projectId,preset.scope.bos.front()},bore,error) && bore)
        preset.owners=QString::number(bore->wellId)+"/"+QString::fromStdString(bore->key);
    return preset;
}
}


std::string localHostChannel(const QString& projectPath){
    namespace sim=paleo::data::vdb::simulator;
    auto scope=QFileInfo(projectPath).canonicalFilePath().toUtf8()+'|'+QByteArray::number(sim::helperPort())+'|'+QByteArray::number(sim::apiPort());
    const auto settings=sim::settings();
    // The detached agent inherits its trust profile on startup. Reuse it only for the same profile.
    if(settings.trust!=paleo::data::vdb::TrustMode::DevelopmentHttp){
        scope.append('\0').append(QByteArray::fromStdString(settings.trustAnchorFile));
        scope.append('\0').append(QByteArray::fromStdString(settings.intermediateCaFile));
    }
    return "sim-host-"+QCryptographicHash::hash(scope,QCryptographicHash::Sha256).toHex().left(16).toStdString();
}

QDialog* showLocalVdbWorkstation(QWidget* parent,const QString& projectPath){
    namespace sim=paleo::data::vdb::simulator;
    VdbWindowOptions options;
    options.fixedConnection=sim::settings();
    options.projectPreset=fixturePreset(projectPath,*options.fixedConnection);
    options.channel=localHostChannel(projectPath);
    QString agentName="paleo_vdb_local_agent";
#ifdef Q_OS_WIN
    agentName+=".exe";
#endif
    const QFileInfo agent(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(agentName));
    if(!agent.isFile())throw std::runtime_error("The local VDB agent is missing");
    options.agentPath=agent.absoluteFilePath().toStdString();
    return showVdbWorkstation(parent,projectPath,std::move(options));
}
