#include "paleo_data/vdb_workstation.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <iostream>

// External consumer: connect to the installed user-session worker and inspect
// durable receive tasks. Listing a project does not start a transfer.
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption(QCommandLineOption("channel","Optional isolated workstation channel","name"));
    parser.addPositionalArgument("agent","Absolute path to the workstation executable");
    parser.addPositionalArgument("project","Existing project directory");
    parser.process(app);
    const auto args=parser.positionalArguments();
    if(args.size()!=2)parser.showHelp(2);
    try{
        paleo::data::vdb::WorkstationClient client(parser.value("channel").toStdString());
        auto agent=client.startAgent(args[0].toStdString());
        auto project=client.identifyProject(args[1].toStdString());
        std::cout<<"Agent protocol "<<agent.protocolMajor<<"\n";
        long long cursor=0;
        for(;;){
            const auto page=client.inbox(project,cursor,64);
            if(page.empty())break;
            for(const auto& task:page){
                std::cout<<task.id<<'\t'<<task.resourceName<<'\t'<<task.stage<<'\t'<<task.revision<<'\n';
                cursor=task.id;
            }
        }
        return 0;
    }catch(const std::exception& error){
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
