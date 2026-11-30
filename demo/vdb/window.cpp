#include "window.h"
#include "project_panel.h"
#include "paleo_data/vdb_workstation.h"
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace paleo::data::vdb;
namespace {
class WorkstationDialog : public QDialog {
    VdbWindowOptions options_;
    QComboBox* trust_=nullptr;
    QLineEdit *software_=nullptr,*version_=nullptr,*endpoint_=nullptr,*root_=nullptr,*issuer_=nullptr;
    QPlainTextEdit* result_=nullptr;
    QPushButton* probe_=nullptr;
public:
    WorkstationDialog(QWidget* parent,const QString& project,VdbWindowOptions options):QDialog(parent),options_(std::move(options)) {
        const bool local=options_.fixedConnection.has_value();
        setObjectName("vdbWorkstationWindow");setAttribute(Qt::WA_DeleteOnClose);
        setProperty("projectPath",project);
        setWindowTitle(local?QStringLiteral("VDB 本地模拟工作站"):QStringLiteral("VDB 工作站"));resize(830,690);
        auto* layout=new QVBoxLayout(this);
        auto* pages=new QTabWidget;layout->addWidget(pages,1);
        auto* connectionTab=new QWidget;auto* connectionBox=new QVBoxLayout(connectionTab);
        pages->addTab(connectionTab,QStringLiteral("连接与授权"));
        auto* form=new QFormLayout;
        auto makeField=[&](const QString& label){
            auto* field=new QLineEdit;form->addRow(label,field);return field;
        };
        form->addRow(QStringLiteral("当前工区"),new QLabel(project.isEmpty()?QStringLiteral("尚未打开"):project));
        software_=makeField(QStringLiteral("登记软件编码"));version_=makeField(QStringLiteral("登记版本"));
        endpoint_=makeField(QStringLiteral("目标服务完整前缀"));
        trust_=new QComboBox;
        trust_->setObjectName("vdbTrustMode");
        endpoint_->setObjectName("vdbExpectedBaseUrl");
        if(local){
            const auto mode=options_.fixedConnection->trust;
            const auto name=mode==TrustMode::SiteHttps?QStringLiteral("本地 HTTPS（证书链）"):
                mode==TrustMode::DevelopmentHttps?QStringLiteral("本地 HTTPS（测试自签证书）"):QStringLiteral("本地 HTTP");
            trust_->addItem(name,int(mode));
        }else{
            trust_->addItem(QStringLiteral("中软测试 HTTPS"),int(TrustMode::DevelopmentHttps));
            trust_->addItem(QStringLiteral("海油 HTTPS"),int(TrustMode::SiteHttps));
            trust_->addItem(QStringLiteral("已获准开发入口 HTTP"),int(TrustMode::DevelopmentHttp));
        }
        form->addRow(QStringLiteral("环境"),trust_);
        auto cert=[&](const QString& label){
            auto* row=new QHBoxLayout;
            auto* field=new QLineEdit;auto* browse=new QPushButton(QStringLiteral("选择文件…"));
            row->addWidget(field);row->addWidget(browse);form->addRow(label,row);
            connect(browse,&QPushButton::clicked,this,[this,field]{
                const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("选择已核验的环境证书"),{},
                    QStringLiteral("证书 (*.crt *.pem *.cer);;所有文件 (*)"));
                if(!path.isEmpty())field->setText(path);
            });return field;
        };
        if(!local){
            root_=cert(QStringLiteral("根证书或测试自签证书"));issuer_=cert(QStringLiteral("海油下级 CA"));
        }
        connectionBox->addLayout(form);
        if(local){
            const auto& s=*options_.fixedConnection;
            software_->setText(QString::fromStdString(s.software));
            version_->setText(QString::fromStdString(s.softwareVersion));
            endpoint_->setText(QString::fromStdString(s.expectedBaseUrl));
            software_->setReadOnly(true);version_->setReadOnly(true);endpoint_->setReadOnly(true);
            trust_->setEnabled(false);
        }else{
            auto updateCerts=[this]{
                auto trust=TrustMode(trust_->currentData().toInt());
                root_->setEnabled(trust!=TrustMode::DevelopmentHttp);issuer_->setEnabled(trust==TrustMode::SiteHttps);
            };
            connect(trust_,&QComboBox::currentIndexChanged,this,[updateCerts](int){updateCerts();});
            QSettings settings("PaleoDataService","VdbWorkstation");
            software_->setText(settings.value("software").toString());version_->setText(settings.value("version").toString());
            endpoint_->setText(settings.value("base").toString());root_->setText(settings.value("anchor").toString());
            issuer_->setText(settings.value("issuer").toString());
            trust_->setCurrentIndex(trust_->findData(settings.value("trust",int(TrustMode::DevelopmentHttps)).toInt()));
            updateCerts();
        }
        probe_=new QPushButton(local?QStringLiteral("验证本地连接与数据集权限"):QStringLiteral("验证真实连接与数据集权限"));
        probe_->setObjectName("vdbVerifyConnection");connectionBox->addWidget(probe_);
        result_=new QPlainTextEdit;result_->setReadOnly(true);result_->setObjectName("vdbConnectionReport");
        if(!local)result_->setPlaceholderText(QStringLiteral("先在数智 CEC 登录，由平台为本软件下发工作站授权。"));
        connectionBox->addWidget(result_,1);
#ifdef Q_OS_WIN
        if(!local){
        auto* startup=new QCheckBox(QStringLiteral("当前用户登录 Windows 后启动 VDB 后台"));connectionBox->addWidget(startup);
        startup->setChecked(WorkstationClient().startsAtLogin());
        connect(startup,&QCheckBox::clicked,this,[this,startup](bool enabled){
            try{WorkstationClient().setStartAtLogin(enabled);}catch(const std::exception& e){
                startup->setChecked(!enabled);result_->setPlainText(QString::fromUtf8(e.what()));
            }
        });
        }
#endif
        auto* stop=new QPushButton(QStringLiteral("完成当前操作后退出后台"));connectionBox->addWidget(stop);
        connect(stop,&QPushButton::clicked,this,[this]{try{WorkstationClient(options_.channel).stopAgent();result_->setPlainText("后台已停止接收新任务。");}
            catch(const std::exception& e){result_->setPlainText(QString::fromUtf8(e.what()));}});
        if(!project.isEmpty()){
            pages->addTab(createVdbProjectPanel(project,[this]{return AgentConnection{this->settings(),{}};},options_,pages),
                          QStringLiteral("工区交换"));
            if(options_.projectPreset)pages->setCurrentIndex(1);
        }
        connect(probe_,&QPushButton::clicked,this,[this]{probe();});
        auto* close=new QDialogButtonBox(QDialogButtonBox::Close);layout->addWidget(close);
        connect(close,&QDialogButtonBox::rejected,this,&QDialog::close);
        if(local)QTimer::singleShot(0,this,[this]{probe();});
    }
private:
    TransportSettings settings()const{
        if(options_.fixedConnection)return *options_.fixedConnection;
        TransportSettings s;
        s.software=software_->text().trimmed().toStdString();s.softwareVersion=version_->text().trimmed().toStdString();
        s.expectedBaseUrl=endpoint_->text().trimmed().toStdString();s.trust=TrustMode(trust_->currentData().toInt());
        s.trustAnchorFile=root_->text().toStdString();s.intermediateCaFile=issuer_->text().toStdString();
        return s;
    }
    void probe(){
        const auto s=settings();
        if(s.software.empty()||s.softwareVersion.empty()||s.expectedBaseUrl.empty()){
            result_->setPlainText(QStringLiteral("请填写登记的软件编码、版本以及当前环境的完整服务前缀。"));return;
        }
        if(!options_.fixedConnection){
            QSettings settings("PaleoDataService","VdbWorkstation");
            settings.setValue("software",software_->text());settings.setValue("version",version_->text());
            settings.setValue("base",endpoint_->text());settings.setValue("trust",int(s.trust));
            settings.setValue("anchor",root_->text());settings.setValue("issuer",issuer_->text());
        }
        probe_->setEnabled(false);result_->setPlainText(QStringLiteral("正在验证工作站代理和授权数据集…"));
        QPointer<WorkstationDialog> view(this);
        auto* thread=QThread::create([s,view,channel=options_.channel,agentPath=options_.agentPath,simulator=options_.simulatorAgent]{
            QStringList lines;
            try{
                WorkstationClient client(channel);
                auto agent=client.startAgent(agentPath,simulator);
                lines<<QStringLiteral("后台进程 %1，通信协议 %2").arg(agent.processId).arg(agent.protocolMajor);
                const auto report=client.inspectConnection(s);
                if(report.helperVerified)lines<<QStringLiteral("本机代理已返回匹配本软件与目标环境的会话。");
                auto list=[&](const QString& name,const auto& codes){
                    QStringList names;for(const auto& c:codes)names<<QString::fromStdString(c);
                    lines<<QStringLiteral("%1：%2 项").arg(name).arg(names.size());
                    if(!names.isEmpty())lines<<names.join(QStringLiteral("、"));
                };
                if(report.downloadCatalogRead)list(QStringLiteral("下载方向数据集"),report.downloadTypeCodes);
                if(report.uploadCatalogRead)list(QStringLiteral("上传方向数据集"),report.uploadTypeCodes);
                if(report.failure){
                    if(report.failedStep=="helper" && *report.failure==TransportFailure::Network)
                        lines<<QStringLiteral("本机代理未能完成取票请求，请核对代理运行状态与 CEC 连接。");
                    else if(report.failedStep=="helper" && *report.failure==TransportFailure::Authentication &&
                            report.reason.find("Credential not found")!=std::string::npos)
                        lines<<QStringLiteral("本机代理尚未收到授权，请核对 CEC 登录和平台授权下发。");
                    lines<<QStringLiteral("停在 %1，%2").arg(QString::fromStdString(report.failedStep),QString::fromStdString(report.reason));
                }
            }catch(const std::exception& e){lines<<QString::fromUtf8(e.what());}
            QMetaObject::invokeMethod(qApp,[view,lines]{
                if(view){view->result_->setPlainText(lines.join('\n'));view->probe_->setEnabled(true);}
            },Qt::QueuedConnection);
        });
        connect(thread,&QThread::finished,thread,&QObject::deleteLater);thread->start();
    }
};
}
QDialog* createVdbWorkstation(QWidget* parent,const QString& projectPath,VdbWindowOptions options){
    return new WorkstationDialog(parent,projectPath,std::move(options));
}
QDialog* showVdbWorkstation(QWidget* parent,const QString& projectPath,VdbWindowOptions options){
    if(auto* old=parent?parent->findChild<QDialog*>("vdbWorkstationWindow",Qt::FindDirectChildrenOnly):nullptr){
        if(old->property("projectPath")==projectPath && old->isVisible()){old->raise();old->activateWindow();return old;}
        old->close();
    }
    auto* window=createVdbWorkstation(parent,projectPath,std::move(options));window->show();return window;
}
