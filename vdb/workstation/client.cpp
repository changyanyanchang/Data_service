#include "ipc_p.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QThread>
#include <QUuid>
#include <algorithm>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace paleo::data::vdb {
QJsonObject ipc::call(const std::string& channel,const QString& operation,const QJsonObject& data,int timeoutMs) {
    QLocalSocket socket;
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    socket.connectToServer(serverName(channel));
    if(!socket.waitForConnected(qMin(timeoutMs,2000)))throw TransportError(TransportFailure::Network,"VDB workstation agent unavailable");
    verifyPeer(socket);
    QDeadlineTimer deadline(timeoutMs);
    const auto encoded=frame({{"version",majorVersion},{"id",id},{"operation",operation},{"data",data}});
    if(socket.write(encoded)!=encoded.size())throw TransportError(TransportFailure::Network,"Could not send workstation command");
    auto remaining=[&]{return int(qMax<qint64>(0,deadline.remainingTime()));};
    while(socket.bytesToWrite()>0) if(!socket.waitForBytesWritten(remaining()))
        throw TransportError(TransportFailure::Network,"IPC write timed out");
    QByteArray reply;
    while(!deadline.hasExpired()) {
        if(socket.bytesAvailable()==0 && !socket.waitForReadyRead(remaining()) && socket.bytesAvailable()==0)break;
        reply+=socket.read(qint64(maximumFrame)+4-reply.size());
        if(reply.size()<4)continue;
        auto size=payloadSize(reply);
        if(reply.size()<size+4)continue;
        if(reply.size()!=size+4)throw TransportError(TransportFailure::Contract,"Trailing IPC data");
        auto o=readObject(reply.mid(4));
        if(o.value("version").toInt(-1)!=majorVersion || o.value("id").toString()!=id)
            throw TransportError(TransportFailure::Contract,"Incompatible workstation response");
        if(!o.value("ok").toBool()) {
            const int failure=o.value("errorCode").toInt(int(TransportFailure::Contract));
            if(failure<0 || failure>int(TransportFailure::SubmissionUnknown))
                throw TransportError(TransportFailure::Contract,"Unknown agent error");
            throw TransportError(TransportFailure(failure),o.value("message").toString().toStdString());
        }
        return o.value("data").toObject();
    }
    throw TransportError(TransportFailure::Network,"Workstation agent did not acknowledge the command");
}
WorkstationClient::WorkstationClient(std::string channel):channel_(std::move(channel)){ipc::serverName(channel_);}
AgentStatus WorkstationClient::status() const {
    const auto data=ipc::call(channel_,"status",{},2000);
    return {ipc::majorVersion,data.value("processId").toInteger()};
}
bool WorkstationClient::startsAtLogin()const{
#ifdef Q_OS_WIN
    QSettings run("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run",QSettings::NativeFormat);
    return run.contains(ipc::subscriptionFileName(channel_));
#else
    return false;
#endif
}
void WorkstationClient::setStartAtLogin(bool enabled,const std::string& executable)const{
#ifdef Q_OS_WIN
    const auto key=ipc::subscriptionFileName(channel_);
    QSettings run("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run",QSettings::NativeFormat);
    if(enabled){
        const QFileInfo file(executable.empty()?QDir(QCoreApplication::applicationDirPath()).filePath("paleo_vdb_agent.exe"):QString::fromStdString(executable));
        if(!file.isAbsolute() || !file.isFile() || file.fileName().compare("paleo_vdb_agent.exe",Qt::CaseInsensitive)!=0)
            throw TransportError(TransportFailure::Configuration,"Installed VDB agent executable is missing");
        const auto path=QDir::toNativeSeparators(file.canonicalFilePath());
        if(path.isEmpty()||path.contains('"'))throw TransportError(TransportFailure::InvalidArgument,"Invalid agent executable path");
        auto command=QStringLiteral("\"")+path+QStringLiteral("\"");
        if(!channel_.empty())command+=" --channel "+QString::fromStdString(channel_);
        run.setValue(key,command);
    }else run.remove(key);
    run.sync();
    if(run.status()!=QSettings::NoError)throw TransportError(TransportFailure::Permission,"Could not update current user's login setting");
#else
    Q_UNUSED(enabled);Q_UNUSED(executable);throw TransportError(TransportFailure::Configuration,"Login startup is available on Windows");
#endif
}
AgentStatus WorkstationClient::startAgent(const std::string& executable) const {
    return startAgent(executable,std::nullopt);
}
AgentStatus WorkstationClient::startAgent(const std::string& executable,const std::optional<SimulatorAgentPorts>& simulator) const {
    if(simulator){
        auto usable=[](unsigned short p){return p>=1024 && p!=9876;};
        const QFileInfo anchor(QString::fromStdString(simulator->trustAnchor));
        if(!channel_.starts_with("sim-") || QFileInfo(QString::fromStdString(executable)).completeBaseName()!="paleo_vdb_local_agent" ||
           !usable(simulator->helper) || !usable(simulator->api) || simulator->helper==simulator->api ||
           !anchor.isAbsolute() || !anchor.isFile())
            throw TransportError(TransportFailure::Configuration,"Invalid simulator agent configuration");
    }
    const auto lookup=[&]{
        if(executable.empty())return status();
        const auto data=ipc::call(channel_,"status",{},2000);
        const QFileInfo requested(QString::fromStdString(executable));
        const auto reported=data.value("executablePath").toString();
        // Earlier released agents only reported the PID. Keep them usable by the
        // production client, while requiring an exact binary match for alternatives.
        if(reported.isEmpty()?requested.completeBaseName()!="paleo_vdb_agent":QFileInfo(reported)!=requested)
            throw TransportError(TransportFailure::Configuration,"This channel is owned by a different workstation executable");
        if(simulator && (data.value("localHelperPort").toInt()!=simulator->helper || data.value("localApiPort").toInt()!=simulator->api))
            throw TransportError(TransportFailure::Configuration,"The running simulator agent uses different loopback ports");
        return AgentStatus{ipc::majorVersion,data.value("processId").toInteger()};
    };
    try{return lookup();}catch(const TransportError& e){if(e.kind()!=TransportFailure::Network)throw;}
    QString path=QString::fromStdString(executable);
    if(path.isEmpty()) {
        path=QDir(QCoreApplication::applicationDirPath()).filePath("paleo_vdb_agent");
#ifdef Q_OS_WIN
        path+=".exe";
#endif
    }
    QFileInfo info(path);
    if(!info.isAbsolute() || !info.isFile())throw TransportError(TransportFailure::Configuration,"Installed VDB agent executable is missing");
    QProcess process;
    if(simulator){
        auto env=QProcessEnvironment::systemEnvironment();
        env.insert("PALEO_VDB_SIM_HELPER_PORT",QString::number(simulator->helper));
        env.insert("PALEO_VDB_SIM_API_PORT",QString::number(simulator->api));
        env.insert("PALEO_VDB_SIM_CA",QString::fromStdString(simulator->trustAnchor));
        env.remove("PALEO_VDB_SIM_ISSUER");
        process.setProcessEnvironment(env);
    }
    process.setProgram(info.absoluteFilePath());
    if(!channel_.empty())process.setArguments({"--channel",QString::fromStdString(channel_)});
    process.setWorkingDirectory(info.absolutePath());
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args){args->flags|=CREATE_NO_WINDOW;});
#endif
    if(!process.startDetached())throw TransportError(TransportFailure::LocalFile,"Unable to start the workstation agent");
    QDeadlineTimer deadline(10000);
    while(!deadline.hasExpired()) {
        try{return lookup();}catch(const TransportError& e){if(e.kind()!=TransportFailure::Network)throw;}
        QThread::msleep(100);
    }
    throw TransportError(TransportFailure::Network,"Workstation agent did not open its local endpoint");
}
ConnectionProbe WorkstationClient::inspectConnection(const TransportSettings& s) const {
    const auto data=ipc::call(channel_,"inspectConnection",ipc::encodeSettings(s),
                              int(std::clamp<qint64>(3*qint64(s.inactivityTimeoutMs)+10000,10000,1810000)));
    ConnectionProbe p;
    p.helperVerified=data.value("helperVerified").toBool();p.downloadCatalogRead=data.value("downloadCatalogRead").toBool();
    p.uploadCatalogRead=data.value("uploadCatalogRead").toBool();
    for(const auto& code:data.value("download").toArray())p.downloadTypeCodes.push_back(code.toString().toStdString());
    for(const auto& code:data.value("upload").toArray())p.uploadTypeCodes.push_back(code.toString().toStdString());
    if(data.contains("errorCode")){
        p.failure=TransportFailure(data.value("errorCode").toInt());
        p.failedStep=data.value("failedStep").toString().toStdString();p.reason=data.value("reason").toString().toStdString();
    }
    return p;
}
void WorkstationClient::stopAgent() const {ipc::call(channel_,"stop",{},5000);}
}
