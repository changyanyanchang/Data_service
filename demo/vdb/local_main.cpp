#include "../mainwindow.h"
#include "local_host.h"
#include <QAction>
#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <iostream>

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setApplicationName("paleo_vdb_local_window");
    QCommandLineParser args;
    args.setApplicationDescription(QStringLiteral("多源数据服务 · VDB 本地模拟"));
    args.addHelpOption();
    args.addOption({"project",QStringLiteral("打开现有工区目录"),"directory"});
    args.addPositionalArgument("project",QStringLiteral("已存在的工区目录"),"[project]");
    args.process(app);
    if(args.positionalArguments().size()+(args.isSet("project")?1:0)!=1)args.showHelp(2);
    const auto project=QFileInfo(args.isSet("project")?args.value("project"):args.positionalArguments().front()).canonicalFilePath();
    if(project.isEmpty()){std::cerr<<"Project directory does not exist\n";return 1;}
    try{
        MainWindow window(nullptr,showLocalVdbWorkstation);
        if(!window.openProjectPath(project,false))return 1;
        window.show();
        window.findChild<QAction*>("vdbWorkstation")->trigger();
        return app.exec();
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
