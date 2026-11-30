#include "ipc_p.h"
#include "project_codec_p.h"
#ifdef PDS_LOCAL_VDB_SIMULATOR
#include "../test_agent_factory.h"
#include "../simulator_profile.h"
#endif
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLockFile>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>
#include <iostream>

using namespace paleo::data::vdb;
namespace {
std::unique_ptr<Transport> connectWorkstation(const AgentConnection& requested) {
#ifdef PDS_LOCAL_VDB_SIMULATOR
    const auto local=simulator::settings();
    const auto& candidate=requested.settings;
    if(candidate.software!=local.software || candidate.softwareVersion!=local.softwareVersion ||
       candidate.expectedBaseUrl!=local.expectedBaseUrl || candidate.trust!=local.trust ||
       candidate.trustAnchorFile!=local.trustAnchorFile || candidate.intermediateCaFile!=local.intermediateCaFile)
        throw TransportError(TransportFailure::Configuration,"Local fixture software and loopback endpoint required");
    return TransportFixture::create(candidate,simulator::helperPort(),requested.multipart);
#else
    return std::make_unique<Transport>(requested.settings,requested.multipart);
#endif
}
class Agent {
    QLocalServer server_;
    QLockFile owner_;
    QThreadPool worker_;
    QString stateFile_,workerId_=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QTimer poll_;
    int active_=0;
    bool stopping_=false;
    void send(QLocalSocket* peer,const QJsonObject& response) {
        if(!peer)return;
        try{peer->write(ipc::frame(response));peer->flush();peer->disconnectFromServer();}
        catch(const std::exception&){peer->abort();}
    }
    void run(QLocalSocket* peer,const QJsonObject& message) {
        const auto id=message.value("id").toString();
        QJsonObject response{{"version",ipc::majorVersion},{"id",id}};
        try {
            if(message.value("version").toInt(-1)!=ipc::majorVersion || id.isEmpty() || id.size()>100)
                throw TransportError(TransportFailure::Contract,"Unsupported workstation protocol or command ID");
            const auto op=message.value("operation").toString();
            if(stopping_)throw TransportError(TransportFailure::Network,"Workstation is draining");
            if(op=="status"){
                QJsonObject properties{{"processId",QCoreApplication::applicationPid()},
                                       {"executablePath",QCoreApplication::applicationFilePath()}};
#ifdef PDS_LOCAL_VDB_SIMULATOR
                properties.insert("localHelperPort",int(simulator::helperPort()));
                properties.insert("localApiPort",int(simulator::apiPort()));
#endif
                response.insert("data",properties);
            } else if(op=="stop"){
                stopping_=true;server_.close();
                if(active_==0)QTimer::singleShot(100,qApp,&QCoreApplication::quit);
            } else {
                if(active_>=8)throw TransportError(TransportFailure::Limit,"Workstation request queue is full");
                ++active_;
                const auto data=message.value("data").toObject();
                auto peerGuard=QPointer<QLocalSocket>(peer);
                worker_.start([this,op,data,response,peerGuard]() mutable {
                    try {
                        QJsonObject result;
                        if(op=="inspectConnection")result=ipc::probe(data,connectWorkstation);
                        else if(op=="datasets"||op=="sources"||op=="packages"||op=="relatedSoftware"||op=="receivers"
                             || op=="workAreas"||op=="objects"||op=="projects"||op=="crs"||op=="localUser")
                            result=ipc::browse(op,data,connectWorkstation);
                        else if(op=="startSync"||op=="pauseSync"||op=="syncStatus")
                            result=ipc::subscriptionCommand(stateFile_,op,data);
                        else result=ipc::projectCommand(op,data,workerId_,stateFile_,connectWorkstation);
                        response.insert("data",result);response.insert("ok",true);
                    }
                    catch(const TransportError& e){
                        response.insert("ok",false);response.insert("errorCode",int(e.kind()));
                        response.insert("message",QString::fromUtf8(e.what()).left(1024));
                    }
                    catch(const std::exception&){response.insert("errorCode",int(TransportFailure::Contract));response.insert("message","Workstation probe failed");}
                    QMetaObject::invokeMethod(&server_,[this,response,peerGuard]{
                        --active_;send(peerGuard,response);
                        if(stopping_&&active_==0)QTimer::singleShot(100,qApp,&QCoreApplication::quit);
                    },Qt::QueuedConnection);
                });
                return;
            }
            response.insert("ok",true);
        } catch(const TransportError& e){
            response.insert("ok",false);response.insert("errorCode",int(e.kind()));response.insert("message",QString::fromUtf8(e.what()));
        }
        send(peer,response);
    }
    void accept() {
        while(auto* peer=server_.nextPendingConnection()) {
            try{ipc::verifyPeer(*peer,true);}catch(const TransportError&){peer->abort();peer->deleteLater();continue;}
            peer->setReadBufferSize(ipc::maximumFrame+4);
            auto* timeout=new QTimer(peer);timeout->setSingleShot(true);timeout->start(10000);
            QObject::connect(timeout,&QTimer::timeout,peer,&QLocalSocket::abort);
            QObject::connect(peer,&QLocalSocket::disconnected,peer,&QObject::deleteLater);
            auto read=[this,peer,timeout]{
                if(peer->property("dispatched").toBool() || peer->bytesAvailable()<4)return;
                try {
                    const auto size=ipc::payloadSize(peer->peek(4));
                    if(peer->bytesAvailable()<qint64(size)+4)return;
                    if(peer->bytesAvailable()!=qint64(size)+4)throw TransportError(TransportFailure::InvalidArgument,"Unexpected IPC bytes");
                    peer->setProperty("dispatched",true);
                    timeout->stop();peer->read(4);
                    run(peer,ipc::readObject(peer->read(size)));
                } catch(const std::exception&){peer->abort();}
            };
            QObject::connect(peer,&QLocalSocket::readyRead,peer,read);
            read();
        }
    }
public:
    explicit Agent(const std::string& channel):owner_(QDir(ipc::storageDirectory()).filePath(ipc::subscriptionFileName(channel)+".lock")) {
        const auto name=ipc::serverName(channel);
        if(!QDir().mkpath(ipc::storageDirectory()))throw std::runtime_error("Cannot create workstation state directory");
        owner_.setStaleLockTime(0);
        if(!owner_.tryLock(0))throw std::runtime_error("Another agent owns this workstation channel");
#ifndef Q_OS_WIN
        QLocalServer::removeServer(name);
#endif
        worker_.setMaxThreadCount(1);
        server_.setSocketOptions(QLocalServer::UserAccessOption);
        if(!server_.listen(name))throw std::runtime_error("Cannot open the current user's workstation endpoint");
        QObject::connect(&server_,&QLocalServer::newConnection,&server_,[this]{accept();});
        stateFile_=QDir(ipc::storageDirectory()).filePath(ipc::subscriptionFileName(channel)+".json");
        poll_.setInterval(1000);
        QObject::connect(&poll_,&QTimer::timeout,&server_,[this]{
            if(stopping_||active_!=0 || !QFileInfo::exists(stateFile_))return;
            ++active_;
            worker_.start([this]{
                try{ipc::advanceSubscriptions(stateFile_,workerId_,connectWorkstation);}
                catch(const std::exception& e){qWarning("VDB scheduler: %s",e.what());}
                QMetaObject::invokeMethod(&server_,[this]{
                    --active_;if(stopping_&&active_==0)QTimer::singleShot(100,qApp,&QCoreApplication::quit);
                },Qt::QueuedConnection);
            });
        });
        poll_.start();
    }
    ~Agent(){server_.close();worker_.waitForDone();}
};
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    QCoreApplication::setApplicationName("paleo_vdb_agent");
    QCommandLineParser args;args.addHelpOption();
    args.addOption(QCommandLineOption("channel","Isolated local user channel","name"));args.process(app);
    try {
        const auto channel=args.value("channel");
#ifdef PDS_LOCAL_VDB_SIMULATOR
        if(!channel.startsWith("sim-") && !channel.startsWith("local-"))
            throw TransportError(TransportFailure::Configuration,"A dedicated simulator channel is required");
        simulator::settings();
#endif
        Agent agent(channel.toStdString());
        return app.exec();
    }
    catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
