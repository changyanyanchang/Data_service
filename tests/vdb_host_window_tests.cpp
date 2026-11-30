#include "../demo/mainwindow.h"
#include "../demo/vdb/local_host.h"
#include "paleo_data/vdb_workstation.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDeadlineTimer>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>

namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class Widget> Widget* control(QWidget& parent,const char* name){
    auto* widget=parent.findChild<Widget*>(name);
    check(widget,name);
    return widget;
}
template<class Predicate> void waitFor(Predicate ready,const char* error){
    QDeadlineTimer deadline(20000);
    while(!ready() && !deadline.hasExpired()){
        QCoreApplication::processEvents(QEventLoop::AllEvents,50);
        QThread::msleep(10);
    }
    check(ready(),error);
}
struct StopAgent{
    std::string channel;
    ~StopAgent(){try{paleo::data::vdb::WorkstationClient(channel).stopAgent();}catch(const std::exception&){}}
};

void verify(const QString& directory,const QString& receiptPath,const QString& evidencePath){
    QFile receipt(receiptPath);check(receipt.open(QIODevice::ReadOnly),"Missing business receipt");
    const auto expected=QJsonDocument::fromJson(receipt.readAll()).object();
    const auto a=expected.value("revisionA").toString(),b=expected.value("revisionB").toString();
    check(!a.isEmpty() && !b.isEmpty() && a!=b,"Invalid revision A/B pair");
    StopAgent stop{localHostChannel(directory)};
    MainWindow host(nullptr,showLocalVdbWorkstation);
    check(host.openProjectPath(directory,false),"Base application could not open the verified project");
    host.show();
    host.showDataManager();
    host.selectKind("intervals");
    auto* entries=control<QListWidget>(host,"dataEntries");
    auto* data=control<QTableWidget>(host,"queryTable");
    bool mainFound=false,sideFound=false;
    for(int row=0;row<entries->count();++row){
        entries->setCurrentRow(row);
        const auto hasValue=[&](const QString& value){return !data->findItems(value,Qt::MatchExactly).empty();};
        mainFound|=hasValue("100.25") && hasValue("108.75");
        sideFound|=hasValue("142.75") && hasValue("155");
    }
    check(mainFound && sideFound,"Base application did not read both wells' native interval values");
    auto* action=control<QAction>(host,"vdbWorkstation");
    action->trigger();
    auto* view=control<QDialog>(host,"vdbWorkstationWindow");
    check(view->property("projectPath").toString()==directory,"Workstation opened a different project");
    action->trigger();
    check(host.findChildren<QDialog*>("vdbWorkstationWindow").size()==1,"Toolbar opened duplicate workstations");
    auto* connection=control<QPlainTextEdit>(*view,"vdbConnectionReport");
    auto* status=control<QPlainTextEdit>(*view,"vdbExchangeLog");
    waitFor([&]{return connection->toPlainText().contains("上传方向数据集") && status->toPlainText().contains("已核验工区。");},
            "Workstation could not verify its connection, catalogs and project");
    const auto catalog=connection->toPlainText();
    check(catalog.contains("下载方向数据集：21 项") && catalog.contains("上传方向数据集：19 项"),"Incorrect direction grants in the UI");
    auto* jobs=control<QTableWidget>(*view,"vdbJobs");
    auto* inbox=control<QTableWidget>(*view,"vdbInbox");
    check(inbox->rowCount()==1 && inbox->item(0,3)->text()=="published","Missing published inbox row");
    check(jobs->rowCount()==1 && jobs->item(0,0)->text()==expected["jobId"].toString()
          && jobs->item(0,2)->text()==a && jobs->item(0,3)->text()=="接收方已回读","Incorrect frozen job or readback state");
    auto* revision=control<QLineEdit>(*view,"vdbRevision");
    auto* compare=control<QLineEdit>(*view,"vdbBaseline");
    auto* values=control<QPlainTextEdit>(*view,"vdbRevisionValues");
    QPushButton* read=nullptr;
    for(auto* button:view->findChildren<QPushButton*>())if(button->text()=="读取并对照修订")read=button;
    check(read,"Missing revision comparison action");revision->setText(a);compare->setText(b);read->click();
    waitFor([&]{return values->toPlainText().contains("MD = 142.75");},"Failed to compare revisions from the workspace");
    const auto lines=values->toPlainText().split('\n');
    check(lines.size()==4 && lines[0]=="修订 "+a && lines[1].contains("MD = 141.25") && lines[2]=="修订 "+b
          && lines[1].contains("SIDE-1") && lines[3].contains("MD = 142.75"),"Revision values or identities changed");
    if(qEnvironmentVariableIsSet("PDS_VDB_VERIFY_REFERENCE_UI")){
        auto* kind=control<QComboBox>(*view,"vdbReferenceKind");
        auto* results=control<QTableWidget>(*view,"vdbReferenceResults");
        const auto press=[&](const QString& title){
            for(auto* button:view->findChildren<QPushButton*>()){
                if(button->text()==title){button->click();return;}
            }
            throw std::runtime_error("Missing reference action");
        };
        for(const auto& label:QStringList{"项目","工区","接收对象","回传对象","下载目标坐标系","成果文件坐标系"}){
            kind->setCurrentText(label);press("查询平台");
            waitFor([&]{return results->rowCount()>0;},"Platform lookup returned no options");
            results->selectRow(0);press("使用选中项");
            check(status->toPlainText().contains("已填入"),"Could not apply selected platform result");
            if(label=="项目")
                check(control<QLineEdit>(*view,"vdbReferenceProject")->text()=="sim-project","Wrong project field");
            if(label=="下载目标坐标系")
                check(control<QLineEdit>(*view,"vdbReferenceDownloadCrs")->text()==results->item(0,2)->text(),
                      "Download target did not receive the chosen coordinate definition");
        }
        press("核对当前工作站用户");
        waitFor([&]{return status->toPlainText().contains("当前用户");},"Local helper did not resolve the working identity");
    }
    const QJsonObject evidence{{"project",directory},{"source",expected["sourceResourceId"]},{"result",expected["resultId"]},
        {"toolbar",action->text()},{"downloadGrants",21},{"uploadGrants",19},{"published",inbox->rowCount()},
        {"jobId",jobs->item(0,0)->text()},{"jobStage",jobs->item(0,3)->text()},{"frozenRevision",a},{"currentRevision",b},
        {"frozenMd",141.25},{"currentMd",142.75},{"mainTopMd",100.25},{"mainBottomMd",108.75}};
    // Switching projects closes the previous project's exchange controls.
    QTemporaryDir alternate;check(alternate.isValid(),"No directory for second project");
    const auto other=alternate.filePath("project");paleo::data::DataService db;std::string error;
    check(db.createProject(other.toStdString(),"other",error),"Cannot create second workspace");db.closeProject();
    check(host.openProjectPath(other,false) && !view->isVisible(),"Stale workstation remained open after project switch");
    QFile output(evidencePath);check(output.open(QIODevice::WriteOnly|QIODevice::NewOnly),"Expected a new report path");
    const auto bytes=QJsonDocument(evidence).toJson();
    check(output.write(bytes)==bytes.size() && output.flush(),"Could not persist UI evidence");
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        const auto args=app.arguments();check(args.size()==4,"Expected PROJECT RECEIPT EVIDENCE");
        verify(QFileInfo(args.at(1)).canonicalFilePath(),args.at(2),args.at(3));
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
