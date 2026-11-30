// Cross-process check for a producer's valid tops file that is incomplete for the receiving model.
#include "paleo_data/service.h"
#include "paleo_data/vdb_workstation.h"
#include "simulator_profile.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QUuid>
#include <iostream>
#include <stdexcept>

using namespace paleo::data;
using namespace paleo::data::vdb;
void projectionAcceptance(const QString& stage,const QString& root,const QString& evidence,WorkstationClient&);
void verifyExistingProject(const QString& stage,const QString& root,const QString& receipt);
namespace {
void check(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
struct Agent {
    WorkstationClient client{"sim-site-contract-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString()};
    explicit Agent(const QString& exe){
        check(QFileInfo(exe).baseName()=="paleo_vdb_local_agent","Expected isolated workstation agent");
        client.startAgent(exe.toStdString());
    }
    ~Agent(){try{client.stopAgent();}catch(const std::exception&){}}
};
void exercise(const QString& root,WorkstationClient& client){
    DataService db;
    std::string error;
    check(db.createProject(root.toStdString(),"Synthetic tops review",error),error);
    db.closeProject();
    const auto project=client.identifyProject(root.toStdString());
    const AgentConnection connection{simulator::settings(),{}};
    VdbBinding binding;
    binding.id="tops-review";binding.environment=connection.settings.expectedBaseUrl;
    binding.software=connection.settings.software;binding.softwareVersion=connection.settings.softwareVersion;
    binding.projectId="sim-project";binding.typeId="sim-strata";binding.downloadEnabled=true;
    binding.registrationReference="Authorized synthetic site-sample VDB_3 download model";
    binding.downloadModel.typeCode="VDB_3";binding.downloadModel.layout=VdbJsonLayout::RecordArray;
    binding.downloadModel.layoutEvidence="Producer tops array with explicit missing target fields";
    client.bindProject(project,binding);
    ReceiveScope scope;
    scope.bindingId=binding.id;scope.bot="井筒";scope.pageSize=1;
    scope.startTime="2000-01-01 00:00:00";scope.endTime="2099-12-31 23:59:59";
    int pages=1;
    while(!client.discover(project,connection,"tops-review-scan",scope))check(++pages<20,"Unexpected page count");
    check(pages>=2,"No duplicate wire page exercised");
    auto tasks=client.inbox(project,0,20);
    check(tasks.size()==1 && tasks.front().resourceId=="sim-tops-review" && tasks.front().bo.empty(),
          "Duplicate or wrong resource entered inbox");
    QDeadlineTimer deadline(60000);
    while(!deadline.hasExpired()){
        const auto task=client.inbox(project,0,2).at(0);
        if(task.stage=="review"){
            check(task.diagnostic.starts_with("VdbMissingField: Bottom_MD"),"Wrong review reason: "+task.diagnostic);
            return;
        }
        try{client.receiveStep(project,connection,task.id,{});}
        catch(const TransportError& e){
            const std::string why=e.what();
            check(why.find("VdbReceiveRetryDeferred")!=std::string::npos ||
                  why.find("VdbMissingField: Bottom_MD")!=std::string::npos,why);
        }
        QThread::msleep(150);
    }
    throw std::runtime_error("Reception did not reach review");
}
void reopen(const QString& root,const QString& output,WorkstationClient& client){
    const auto project=client.identifyProject(root.toStdString());
    const auto tasks=client.inbox(project,0,5);
    check(tasks.size()==1,"Unexpected reopened resource count");
    const auto& task=tasks.front();
    check(task.stage=="review" && !task.revision && task.diagnostic.starts_with("VdbMissingField: Bottom_MD")
          && !task.fileId.empty() && !task.logId.empty() && !task.sha256.empty(),"Incomplete reopened receipt");
    const auto relative=QString::fromStdString(task.storedPath);
    check(relative=="vdb-assets/"+QString::fromStdString(task.sha256)+".json","Unexpected managed asset path");
    QFile original(QDir(root).filePath(relative));
    check(original.open(QIODevice::ReadOnly),"Sealed original missing");
    const auto bytes=original.readAll();
    check(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString()==task.sha256,"Digest changed");
    const auto records=QJsonDocument::fromJson(bytes).array();check(records.size()==8,"Missing raw strata rows");
    for(const auto& value:records){
        const auto row=value.toObject();
        check(row["Well_Name"].toString()=="SYN-TOPS-REVIEW" && !row["Strata_Name"].toString().isEmpty() &&
              row["MD"].isDouble() && row["TOP_TVD"].isDouble() && !row.contains("Wellbore_Name") && !row.contains("Bottom_MD"),
              "Original tops values or missing fields changed");
    }
    DataService db;std::string error;std::vector<WellSummary> wells;
    check(db.openProjectReadOnly(root.toStdString(),error) && db.listWells(wells,error),error);
    check(wells.empty() && client.jobs(project,0,8).empty(),"Incomplete file published or enqueued a result");
    QFile proof(output);check(proof.open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot save new receipt");
    const QJsonObject result{{"resourceId",QString::fromStdString(task.resourceId)},{"typeId",QString::fromStdString(task.typeId)},
        {"fileId",QString::fromStdString(task.fileId)},{"logId",QString::fromStdString(task.logId)},{"stage",QString::fromStdString(task.stage)},
        {"diagnostic",QString::fromStdString(task.diagnostic)},{"sha256",QString::fromStdString(task.sha256)},{"bytes",bytes.size()},
        {"storedPath",relative},{"originalRows",records},{"wells",int(wells.size())},{"revision",task.revision},{"sendJobs",0}};
    const auto data=QJsonDocument(result).toJson();check(proof.write(data)==data.size() && proof.flush(),"Receipt write failed");
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        const auto args=app.arguments();
        check(args.size()==5,"Expected stage, local agent, project and receipt path");
        if(args[1].startsWith("--control-")){
            verifyExistingProject(args[1],args[3],args[4]);return 0;
        }
        Agent agent(args[2]);
        if(args[1]=="--receive")exercise(args[3],agent.client);
        else if(args[1]=="--reopen")reopen(args[3],args[4],agent.client);
        else if(args[1].startsWith("--project-"))projectionAcceptance(args[1],args[3],args[4],agent.client);
        else throw std::runtime_error("Unknown stage");
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
