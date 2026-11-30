#include "paleo_data/service.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace paleo::data;
namespace {
void check(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
int depth(const ResultImpactReport& report,const ResultVersionRef& ref){
    for(const auto& row:report.affected)if(row.result==ref)return row.distance;
    return 0;
}
void nativeInputs(DataService& db,const QString& root){
    std::string error;
    const auto filename=root+"/observations.las";
    QFile las(filename);
    check(las.open(QIODevice::WriteOnly),"LAS file");
    las.write("~Version\nVERS. 2.0 : version\nWRAP. NO : wrap\n~Well\nWELL. A : well\nNULL. -999.25 : null\n"
              "~Curve\nDEPT.M : depth\nGR.API : gamma\nDT.US : sonic\n~Ascii\n100 10 70\n101 12 75\n");las.close();
    ImportReport report;
    check(db.importFile(filename.toStdString(),{},report,error),error);
    std::vector<DataEntry> curves;
    check(db.listData("curves",0,curves,error)&&curves.size()==2,"missing actual curves");
    const auto path=root+"/horizon.txt";
    const QByteArray payload="synthetic horizon";
    QFile file(path);check(file.open(QIODevice::WriteOnly),"horizon file");file.write(payload);file.close();
    ParsedFile input;input.kind="synthetic";input.status="parsed";
    SeismicHorizon horizon;horizon.horizonName="K1";horizon.points.push_back({1,1,2.,3.,4.});input.horizons.push_back(horizon);
    long long sourceId=0;
    const auto hash=QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex().toStdString();
    check(db.importPreparedFile(path.toStdString(),path.toStdString(),path.toStdString(),hash,input,sourceId,error),error);
    std::vector<DataEntry> horizons;
    check(db.listData("horizons",0,horizons,error)&&horizons.size()==1,"missing actual horizon");
    const ResultVersionRef logResult{"test-derived","log","1"},surfaceResult{"test-derived","surface","1"};
    check(db.registerResultDependencies(logResult,{{"curve",std::to_string(curves[0].id),{}}},error),error);
    check(db.registerResultDependencies(surfaceResult,{{"horizon",std::to_string(horizons[0].id),{}}},error),error);
    CorrelationInputRequest selected;
    selected.wells.push_back({curves[0].wellId,curves[0].id});
    CorrelationInputSnapshot first,second;
    check(db.captureCorrelationInputs(selected,first,error),error);
    selected.wells.front().curveId=curves[1].id;
    check(db.captureCorrelationInputs(selected,second,error),error);
    ModelChangeHead checkpoint;ResultImpactReport impact;
    check(db.readModelChangeHead(checkpoint,error),error);
    check(db.updateCurveValue(curves[0].id,1,20,error),error);
    check(db.queryModelChangeImpact(checkpoint,impact,error),error);
    check(!impact.requiresFullReview && depth(impact,logResult)==1 && depth(impact,surfaceResult)==0,
          "curve edit impact incorrect: "+impact.reason+", log="+std::to_string(depth(impact,logResult))+
          ", horizon="+std::to_string(depth(impact,surfaceResult)));
    check(db.readModelChangeHead(checkpoint,error),error);
    horizon.horizonName="K1 picked";
    check(depth(impact,{"correlation-snapshot",first.id,first.fingerprint})==1 &&
          depth(impact,{"correlation-snapshot",second.id,second.fingerprint})==0,
          "an edit to one curve implicated the other curve from the same LAS/well");
    check(db.saveHorizonInfo(horizons[0].id,horizon,error),error);
    check(db.queryModelChangeImpact(checkpoint,impact,error),error);
    check(depth(impact,surfaceResult)==1 && depth(impact,logResult)==0,"horizon edit impact incorrect");
}
void verify(const QString& root){
    DataService db;
    std::string error;
    check(db.createProject(root.toStdString(),"工程影响测试",error),error);
    nativeInputs(db,root);
    const ResultVersionRef source{"well","7","A"},other{"well","7","B"};
    const ResultVersionRef interpretation{"unit-test-interpretation","I-1","甲"};
    const ResultVersionRef map{"unit-test-map","M-1","1"};
    const ResultVersionRef next{"unit-test-map","M-1","2"};
    const ResultVersionRef report{"unit-test-report","P-1","R"};
    ResultImpactReport hits;
    check(db.registerResultDependencies(interpretation,std::vector<ResultVersionRef>(4097,source),error),error);
    check(db.registerResultDependencies(interpretation,{source},error),error);
    check(!db.registerResultDependencies(interpretation,{other},error) && error=="ResultRevisionDependenciesChanged","altered immutable input set");
    check(db.registerResultDependencies(map,{interpretation},error),error);
    check(db.registerResultDependencies(next,{{"seismic","line-1",{}}},error),error);
    check(db.registerResultDependencies(report,{map,next},error),error);
    check(db.queryResultImpact(source,hits,error),error);
    check(!hits.requiresFullReview && !hits.hasUnversionedInputs && hits.affected.size()==3 &&
          depth(hits,interpretation)==1 && depth(hits,map)==2 && depth(hits,report)==3,"wrong transitive chain");
    check(db.queryResultImpact(other,hits,error)&&hits.affected.empty(),"unrelated revision marked");
    check(db.queryResultImpact({"seismic","line-1","v4"},hits,error),error);
    check(hits.hasUnversionedInputs&&depth(hits,next)==1&&depth(hits,report)==2,"inexact dependency omitted");
    check(db.queryResultImpact({"unit-test-map","M-1",{}},hits,error)&&hits.affected.size()==1&&depth(hits,report)==1,
          "two consumed versions double-counted");
    const ResultVersionRef a{"host","A","1"},b{"host","B","2"};
    check(db.registerResultDependencies(a,{{"host","B",{}}},error),error);
    check(!db.registerResultDependencies(b,{a},error)&&error=="CyclicResultDependencies","wildcard cycle committed");
    ModelChangeHead baseline;
    check(db.readModelChangeHead(baseline,error),error);
    check(db.registerResultDependencies(b,{},error),error);
    check(db.queryModelChangeImpact(baseline,hits,error),error);
    check(!hits.requiresFullReview&&hits.hasUnversionedInputs&&depth(hits,a)==1&&
          hits.examinedThrough.sequence>baseline.sequence,"precise publication lost from journal");
    db.closeProject();
    check(db.openProjectReadOnly(root.toStdString(),error),error);
    check(db.queryResultImpact(source,hits,error)&&depth(hits,report)==3,"lost linkage on read-only reopen");
    check(!db.registerResultDependencies(b,{},error),"read-only mutation");
    ModelChangeHead different=baseline;different.generation="unrelated";
    check(db.queryModelChangeImpact(different,hits,error)&&hits.requiresFullReview,"discontinuous journal treated as exact");
    db.closeProject();
    // An existing project's historical snapshots may predate dependency capture.
    {
        auto raw=QSqlDatabase::addDatabase("QSQLITE","old-product");
        raw.setDatabaseName(root+"/data.sqlite");check(raw.open(),"open old database");
        QSqlQuery q(raw);
        check(q.exec("INSERT INTO correlation_input_snapshots(id,project_id,fingerprint,created,payload,digest) "
                     "VALUES('old','test','a','2026-01-01',X'7B7D','old-digest')"),"legacy product");
        raw.close();
    }
    QSqlDatabase::removeDatabase("old-product");
    check(db.openProjectReadOnly(root.toStdString(),error),error);
    check(db.queryResultImpact(source,hits,error)&&hits.requiresFullReview&&depth(hits,report)==3,
          "incomplete historical coverage hidden");
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        QTemporaryDir temp;check(temp.isValid(),"temp");
        verify(temp.filePath("工区"));
        std::cout<<"Validated immutable result versions, journal, direct and transitive impacts, cycles and reopen\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
