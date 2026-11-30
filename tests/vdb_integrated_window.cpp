#include "../demo/mainwindow.h"
#include "../demo/vdb/local_session.h"
#include "../demo/vdb/window.h"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDeadlineTimer>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QThread>
#include <iostream>

namespace {
void check(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
template<class T>T* control(QWidget* w,const char* name){
    auto* obj=w->findChild<T*>(name);check(obj,name);return obj;
}
template<class T>T* field(QWidget* w,const QString& name){
    for(auto* label:w->findChildren<QLabel*>())
        if(label->text()==name)if(auto* e=qobject_cast<T*>(label->buddy()))return e;
    throw std::runtime_error(name.toStdString());
}
void click(QWidget* w,const QString& text){
    for(auto* b:w->findChildren<QPushButton*>())if(b->text()==text){check(b->isEnabled(),"Disabled action");b->click();return;}
    throw std::runtime_error(text.toStdString());
}
template<class F>void wait(F good,const char* why){
    QDeadlineTimer deadline(45000);
    while(!good()&&!deadline.hasExpired()){
        QCoreApplication::processEvents(QEventLoop::AllEvents,50);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QThread::msleep(10);
    }
    check(good(),why);
}
QDialog* local(MainWindow& host){
    control<QAction>(&host,"vdbLocalWorkstation")->trigger();
    auto* holder=control<QDialog>(&host,"vdbLocalSession");
    wait([&]{return holder->findChild<QDialog*>("vdbWorkstationWindow")!=nullptr;},"Missing integrated exchange panel");
    auto* panel=control<QDialog>(holder,"vdbWorkstationWindow");
    auto* report=control<QPlainTextEdit>(panel,"vdbConnectionReport");
    wait([&]{return report->toPlainText().contains("上传方向数据集")||report->toPlainText().contains("停在 ");},"Missing probe");
    check(report->toPlainText().contains("下载方向数据集：21 项")&&report->toPlainText().contains("上传方向数据集：19 项"),
          "Incorrect session grants");
    return panel;
}
void verify(const QString& state,const QString& root){
    using namespace paleo::data;
    const auto path=QDir(root).filePath("A"),other=QDir(root).filePath("B");
    DataService db;std::string error;
    check(db.createProject(path.toStdString(),"A",error),error);db.closeProject();
    check(db.createProject(other.toStdString(),"B",error),error);db.closeProject();
    MainWindow host(nullptr,[](QWidget* parent,const QString& p){return showVdbWorkstation(parent,p);},
                    [&](QWidget* parent,const QString& p){return openInstalledLocalVdb(parent,p,state);});
    host.show();
    auto* action=control<QAction>(&host,"vdbLocalWorkstation");check(!action->isEnabled(),"Local action without project");
    check(host.openProjectPath(path,false),"Cannot open A");check(action->isEnabled(),"Inactive local action");
    control<QCheckBox>(&host,"relevantWellsOnly")->setChecked(false);
    auto* panel=local(host);
    check(QDir(panel->property("projectPath").toString())==QDir(path),"Wrong A workspace");
    action->trigger();check(control<QDialog>(&host,"vdbWorkstationWindow")==panel,"Duplicate workstation");
    click(panel,"核验当前工区");
    auto* log=control<QPlainTextEdit>(panel,"vdbExchangeLog");
    wait([&]{return log->toPlainText().contains("已核验");},"Workspace identity unavailable");
    click(panel,"读取下载授权");
    auto* pick=field<QComboBox>(panel,"下载数据集");
    wait([&]{return pick->count()>1;},"No dataset choices");
    int selection=-1;
    for(int i=0;i<pick->count();++i)if(pick->itemData(i).toStringList().value(1)=="VDB_4")selection=i;
    check(selection>0,"Trajectory missing");pick->setCurrentIndex(selection);emit pick->activated(selection);
    control<QPushButton>(panel,"vdbLocalModelTemplate")->click();
    wait([&]{return log->toPlainText().contains("已按当前收发授权");},"No registered fixture model");
    check(field<QLineEdit>(panel,"登记依据")->text().size()>0 && field<QLineEdit>(panel,"已选数据集编码")->text()=="VDB_4" &&
          field<QComboBox>(panel,"下载 JSON 布局")->currentIndex()==2 && field<QLineEdit>(panel,"已核验的井筒归属")->text().isEmpty(),
          "Incorrect model mapping or invented owner");
    const auto binding=field<QLineEdit>(panel,"本地绑定编号")->text().toStdString();
    VdbBinding saved;
    check(db.openProject(path.toStdString(),error),error);
    check(!VdbProject(db).binding(binding,saved,error),"Selection persisted without saving");
    auto* projectId=field<QLineEdit>(panel,"VDB 项目编号");
    const auto registeredProject=projectId->text();
    projectId->setText(registeredProject+"-other");
    click(panel,"保存工区登记");
    check(log->toPlainText().contains("请重新填入本地模型登记") &&
          !VdbProject(db).binding(binding,saved,error),"Saved a template against the wrong project");
    projectId->setText(registeredProject);
    click(panel,"保存工区登记");
    wait([&]{return log->toPlainText().contains("已保存绑定");},"Could not save chosen model");
    check(VdbProject(db).binding(binding,saved,error)&&saved.downloadEnabled && saved.uploadEnabled &&
          saved.downloadModel.offsetReference=="wellhead","Stored registration mismatch");
    WellInfo well;well.wellName="LOCAL-REFRESH-CONTROL";long long id=0;
    check(db.createWell(well,id,error),error);db.closeProject();
    click(panel,"完成当前操作后退出后台");
    panel->close();
    auto* wells=control<QComboBox>(&host,"wellSelector");
    wait([&]{return wells->findData(QVariant::fromValue<qlonglong>(id))>=0;},"Host did not refresh externally stored well");
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    auto* reopened=local(host);
    click(reopened,"完成当前操作后退出后台");
    check(host.openProjectPath(other,false),"Cannot open B");check(!reopened->isVisible(),"Panel stale after project switch");
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    auto* b=local(host);
    check(QDir(b->property("projectPath").toString())==QDir(other) && field<QLineEdit>(b,"本地绑定编号")->text().isEmpty(),
          "Old workspace binding reused");
    check(db.openProjectReadOnly(other.toStdString(),error) && !VdbProject(db).binding(binding,saved,error),"Registration leaked into B");
    click(b,"完成当前操作后退出后台");
    control<QAction>(&host,"vdbWorkstation")->trigger();
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    auto* real=control<QDialog>(&host,"vdbWorkstationWindow");
    check(!real->findChild<QPushButton*>("vdbLocalModelTemplate") && !control<QLineEdit>(real,"vdbExpectedBaseUrl")->isReadOnly(),
          "Production action reused the local profile");
    check(qEnvironmentVariable("PALEO_VDB_SIM_HELPER_PORT")=="invalid-parent-value","Host process environment was changed");
    std::cout<<"main toolbar: 21 download, 19 upload; saved trajectory registration; no implicit owner; two workspaces; production isolated\n";
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        const auto args=app.arguments();check(args.size()==3,"Expected a simulator state and workspaces directory");
        verify(args[1],args[2]);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
