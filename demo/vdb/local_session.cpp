#include "local_session.h"
#include "window.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
using namespace paleo::data::vdb;

unsigned short sessionPort(const QJsonValue& value){
    const auto port=value.toInt();
    if(port<1024 || port>65535 || port==9876)throw std::runtime_error("本地 VDB 返回了无效的模拟端口。");
    return static_cast<unsigned short>(port);
}

VdbWindowOptions sessionOptions(const QByteArray& receipt,const QDir& state,const QString& project,const QDir& bin){
    const auto json=QJsonDocument::fromJson(receipt).object();
    if(json.value("protocolVersion").toInt()!=1)throw std::runtime_error("本地 VDB 会话版本不兼容。");
    const auto helper=sessionPort(json.value("helperPort")),api=sessionPort(json.value("apiPort"));
    const QString base=QStringLiteral("https://127.0.0.1:%1/vdb/sim").arg(api);
    const auto instance=json.value("instanceId").toString();
    const QFileInfo cert(json.value("trustAnchor").toString());
    const QFileInfo registeredCert(state.filePath("tls/trust.crt"));
    if(helper==api || json.value("base").toString()!=base || instance.trimmed().isEmpty() ||
       !cert.isAbsolute() || !cert.isFile() || cert.canonicalFilePath()!=registeredCert.canonicalFilePath())
        throw std::runtime_error("模拟服务地址、实例或 HTTPS 信任证书与本次会话不符。");

    QString agent="paleo_vdb_local_agent";
#ifdef Q_OS_WIN
    agent+=".exe";
#endif
    const QFileInfo executable(bin.filePath(agent));
    if(!executable.isFile())throw std::runtime_error("未安装本地 VDB 工作站代理。");
    VdbWindowOptions options;
    options.agentPath=executable.absoluteFilePath().toStdString();
    options.simulatorAgent=SimulatorAgentPorts{helper,api,cert.canonicalFilePath().toStdString()};
    TransportSettings connection;
    connection.software="paleo-vdb-fixture";
    connection.softwareVersion="1.0.0";
    connection.expectedBaseUrl=base.toStdString();
    connection.trust=TrustMode::DevelopmentHttps;
    connection.trustAnchorFile=options.simulatorAgent->trustAnchor;
    options.fixedConnection=std::move(connection);
    QFile anchor(cert.absoluteFilePath());
    if(!anchor.open(QIODevice::ReadOnly) || anchor.size()<=0 || anchor.size()>1024*1024)
        throw std::runtime_error("无法读取本地 HTTPS 信任证书。");
    // Keep the same persisted subscriptions across restarts of this platform.
    // Port, certificate and executable changes each require a distinct agent.
    const auto identity=QFileInfo(project).canonicalFilePath().toUtf8()+'\0'+state.canonicalPath().toUtf8()+
                        '\0'+base.toUtf8()+'\0'+QByteArray::number(helper)+'\0'+
                        executable.canonicalFilePath().toUtf8()+'\0'+anchor.readAll();
    options.channel="sim-host-"+QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex().left(24).toStdString();
    options.localModelCatalog=bin.filePath("vdb-simulator/workstation-models.json");
    return options;
}

QString python(QStringList& args){
    const auto configured=qEnvironmentVariable("PALEO_VDB_SIM_PYTHON");
    if(!configured.isEmpty())return QFileInfo(configured).isAbsolute() ? configured : QString{};
#ifdef Q_OS_WIN
    for(const auto& path:{QStandardPaths::findExecutable("py"),
                          QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Programs/Python/Launcher/py.exe"),
                          QDir(qEnvironmentVariable("SystemRoot")).filePath("py.exe")}){
        if(QFileInfo(path).isAbsolute() && QFileInfo(path).isFile()){args<<"-3";return path;}
    }
#endif
    for(const auto* name:{"python3","python"}){
        const auto path=QStandardPaths::findExecutable(name);
        if(!path.isEmpty())return path;
    }
    return {};
}

void addWebManager(QDialog* dialog,QVBoxLayout* layout,const QString& interpreter,
                   QStringList args,const QString& instance){
    args[args.indexOf("--session-only")]="--web-admin";
    auto* button=new QPushButton(QStringLiteral("在浏览器中打开 VDB 管理界面"),dialog);
    button->setObjectName("vdbOpenWebManager");
    layout->addWidget(button);
    QObject::connect(button,&QPushButton::clicked,dialog,[=]{
        button->setEnabled(false);
        auto* launcher=new QProcess(QCoreApplication::instance());
#ifdef Q_OS_WIN
        launcher->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* p){p->flags|=CREATE_NO_WINDOW;});
#endif
        QObject::connect(launcher,&QProcess::errorOccurred,button,[button](QProcess::ProcessError error){
            if(error==QProcess::FailedToStart){
                button->setText(QStringLiteral("无法启动本地管理界面，点击重试"));
                button->setEnabled(true);
            }
        });
        QObject::connect(launcher,&QProcess::errorOccurred,launcher,[launcher](QProcess::ProcessError error){
            if(error==QProcess::FailedToStart)launcher->deleteLater();
        });
        QObject::connect(launcher,&QProcess::finished,button,[=](int code,QProcess::ExitStatus status){
            button->setEnabled(true);
            const auto reply=QJsonDocument::fromJson(launcher->readAllStandardOutput()).object();
            const QUrl url(reply.value("adminUrl").toString());
            if(code==0 && status==QProcess::NormalExit && reply.value("instanceId").toString()==instance &&
               url.port()>=1024 && url.port()<=65535 &&
               url.toString()==QStringLiteral("http://127.0.0.1:%1/").arg(url.port())){
                if(QDesktopServices::openUrl(url)){
                    button->setText(QStringLiteral("在浏览器中打开 VDB 管理界面"));
                }else{
                    button->setText(QStringLiteral("请在浏览器中打开 %1").arg(url.toString()));
                }
            }else{
                button->setText(QStringLiteral("管理界面启动失败，点击重试"));
                button->setToolTip(QString::fromUtf8(launcher->readAllStandardError().right(2048)));
            }
        });
        QObject::connect(launcher,&QProcess::finished,launcher,&QObject::deleteLater);
        launcher->start(interpreter,args);
    });
}
}

QDialog* openInstalledLocalVdb(QWidget* parent,const QString& project,const QString& stateDirectory){
    const QDir bin(QCoreApplication::applicationDirPath());
    const QDir state(stateDirectory.isEmpty()?QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                     .absoluteFilePath("vdb-simulator"):stateDirectory);
    const auto script=bin.filePath("vdb-simulator/open_window.py");
    if(!QFileInfo(script).isFile())throw std::runtime_error("本机未安装配套的 VDB 模拟服务组件。");
    QStringList args;
    const auto interpreter=python(args);
    if(interpreter.isEmpty())throw std::runtime_error("需要 Python 3.10 或更高版本，可用 PALEO_VDB_SIM_PYTHON 指定解释器的绝对路径。");
    args<<"-B"<<script<<"--session-only"<<"--directory"<<state.absolutePath()<<"--helper-port"<<"0"<<"--port"<<"0";

    auto* dialog=new QDialog(parent);
    dialog->setObjectName("vdbLocalSession");
    dialog->setWindowTitle(QStringLiteral("本地 VDB"));
    dialog->setProperty("projectPath",project);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout=new QVBoxLayout(dialog);
    auto* message=new QLabel(QStringLiteral("正在连接本地模拟 VDB 并验证工作站授权…"));
    message->setObjectName("vdbLocalSessionStatus");
    message->setWordWrap(true);
    message->setTextFormat(Qt::PlainText);
    message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(message);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);

    // Finish preparing the shared local platform even if the user switches project.
    // The dialog is the context of every callback that can expose a workspace.
    auto* process=new QProcess(QCoreApplication::instance());
    QObject::connect(process,&QProcess::errorOccurred,dialog,[message,process](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)
            message->setText(QStringLiteral("无法启动 Python 解释器。请检查 PALEO_VDB_SIM_PYTHON 或系统 PATH。\n")+process->errorString());
    });
    QObject::connect(process,&QProcess::errorOccurred,process,[process](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)process->deleteLater();
    });
    QObject::connect(process,&QProcess::finished,dialog,[=](int code,QProcess::ExitStatus status){
        if(!dialog->isVisible())return;
        if(code!=0 || status!=QProcess::NormalExit){
            message->setText(QStringLiteral("本地 VDB 会话启动失败。\n")+QString::fromUtf8(process->readAllStandardError().right(2048)).trimmed());
            return;
        }
        try{
            const auto receipt=process->readAllStandardOutput();
            auto options=sessionOptions(receipt,state,project,bin);
            auto* panel=createVdbWorkstation(dialog,project,std::move(options));
            panel->setWindowFlags(Qt::Widget);
            panel->setAttribute(Qt::WA_DeleteOnClose,false);
            message->hide();buttons->hide();layout->setContentsMargins(0,0,0,0);
            if(QFileInfo(bin.filePath("vdb-simulator/web_manager.py")).isFile())
                addWebManager(dialog,layout,interpreter,args,QJsonDocument::fromJson(receipt).object().value("instanceId").toString());
            layout->addWidget(panel);
            QObject::connect(panel,&QDialog::finished,dialog,&QDialog::done);
            dialog->resize(850,720);panel->show();
        }catch(const std::exception& e){message->setText(QString::fromUtf8(e.what()));}
    });
    QObject::connect(process,&QProcess::finished,process,&QObject::deleteLater);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* p){p->flags|=CREATE_NO_WINDOW;});
#endif
    dialog->show();
    process->start(interpreter,args);
    return dialog;
}
