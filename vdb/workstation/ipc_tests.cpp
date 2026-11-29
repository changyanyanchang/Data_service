#include "paleo_data/vdb_workstation.h"
#include "paleo_data/service.h"
#include "ipc_p.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QThread>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>
#include <iostream>
using namespace paleo::data::vdb;
namespace {
void testProject(const WorkstationClient& one,const WorkstationClient& two,const QString& directory){
    paleo::data::DataService service;
    std::string error;
    if(!service.createProject(directory.toStdString(),"fixture",error))throw std::runtime_error(error);
    service.closeProject();
    const auto p=one.identifyProject(directory.toStdString());
    if(p.storeId.empty()||p.generation.empty())throw std::runtime_error("Missing workspace identity");
    paleo::data::VdbBinding b;b.id="fixture-binding";b.environment="http://127.0.0.1:1/fixture";
    b.software="fixture";b.softwareVersion="2";b.projectId="area";b.typeId="fixture-dataset";
    b.registrationReference="fixture";b.downloadEnabled=true;b.downloadModel.typeCode="VDB_3";
    b.downloadModel.layout=paleo::data::VdbJsonLayout::RecordArray;b.downloadModel.layoutEvidence="fixture";
    b.uploadEnabled=true;b.uploadModel=b.downloadModel;
    two.bindProject(p,b);one.bindProject(p,b);
    if(!two.inbox(p,0,10).empty()||!two.jobs(p,0,10).empty())throw std::runtime_error("Unexpected fixture tasks");
    auto invalid=p;invalid.generation+="invalid";
    try{two.jobs(invalid,0,1);throw std::runtime_error("Accepted wrong project generation");}
    catch(const TransportError& e){if(e.kind()!=TransportFailure::Configuration)throw;}
    Subscription sub;sub.project=p;sub.scope.bindingId=b.id;sub.scope.bot="well";sub.scope.packageId="approved-batch";
    sub.receiveEnabled=false;sub.sendEnabled=true;
    sub.timeZoneId="UTC";sub.connection.settings.software=b.software;sub.connection.settings.softwareVersion=b.softwareVersion;
    sub.connection.settings.trust=TrustMode::DevelopmentHttp;sub.connection.settings.expectedBaseUrl=b.environment;
    one.startSync("fixed",sub);two.pauseSync(p,b.id);
    // A delayed retry of the old start must not relaunch a paused exchange.
    one.startSync("fixed",sub);
    if(two.syncStatus(p,b.id).active)throw std::runtime_error("Replayed subscription resumed");
    sub.scope.packageId="another";
    try{two.startSync("fixed",sub);throw std::runtime_error("Reused command for another scan");}
    catch(const TransportError& e){if(e.kind()!=TransportFailure::InvalidArgument)throw;}
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    const auto channel=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    WorkstationClient one(channel),two(channel);
    const auto stateFile=QDir(ipc::storageDirectory()).filePath(ipc::subscriptionFileName(channel)+".json");
    struct Cleanup{QString file;~Cleanup(){QFile::remove(file);}} cleanup{stateFile};
    try{
        auto status=one.startAgent();
        if(status.protocolMajor!=1 || status.processId<=0 || two.startAgent().processId!=status.processId)
            throw std::runtime_error("Agent ownership or IPC handshake failed");
        try{two.startAgent(QCoreApplication::applicationFilePath().toStdString());throw std::runtime_error("Accepted another executable on an occupied channel");}
        catch(const TransportError& e){if(e.kind()!=TransportFailure::Configuration)throw;}
        TransportSettings invalid;
        auto probe=two.inspectConnection(invalid);
        if(!probe.failure || probe.failedStep!="configuration" || probe.helperVerified || probe.downloadCatalogRead || probe.uploadCatalogRead)
            throw std::runtime_error("Probe reported false connectivity");
        QTemporaryDir tmp;if(!tmp.isValid())throw std::runtime_error("No temp directory");
        testProject(one,two,tmp.filePath("工区 fixture"));
        one.stopAgent();
        QDeadlineTimer deadline(4000);
        while(!deadline.hasExpired()) {
            try{two.status();}catch(const TransportError& e){if(e.kind()==TransportFailure::Network)return 0;throw;}
            QThread::msleep(50);
        }
        throw std::runtime_error("Agent failed to drain");
    }catch(const std::exception& e){
        try{one.stopAgent();}catch(...){}
        std::cerr<<e.what()<<"\n";return 1;
    }
}
