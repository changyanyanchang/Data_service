#include "window.h"
#include "simulator_profile.h"
#include "paleo_data/service.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <iostream>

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

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setApplicationName("paleo_vdb_local_window");
    QCommandLineParser args;
    args.setApplicationDescription(QStringLiteral("VDB 本地模拟工作站"));
    args.addHelpOption();
    args.addPositionalArgument("project",QStringLiteral("已存在的工区目录"));
    args.process(app);
    try {
        if(args.positionalArguments().size()!=1)args.showHelp(2);
        const QFileInfo project(args.positionalArguments().front());
        if(!project.isDir())throw std::runtime_error("Project directory does not exist");
        namespace sim=paleo::data::vdb::simulator;
        VdbWindowOptions options;
        options.fixedConnection=sim::settings();
        options.projectPreset=fixturePreset(project.canonicalFilePath(),*options.fixedConnection);
        const auto scope=project.canonicalFilePath().toUtf8()+'|'+QByteArray::number(sim::helperPort())+'|'+QByteArray::number(sim::apiPort());
        options.channel="sim-window-"+QCryptographicHash::hash(scope,QCryptographicHash::Sha256).toHex().left(16).toStdString();
        QString agentName="paleo_vdb_local_agent";
#ifdef Q_OS_WIN
        agentName+=".exe";
#endif
        const QFileInfo agent(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(agentName));
        if(!agent.isFile())throw std::runtime_error("The local VDB agent is missing");
        options.agentPath=agent.absoluteFilePath().toStdString();
        showVdbWorkstation(nullptr,project.canonicalFilePath(),std::move(options));
        return app.exec();
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
