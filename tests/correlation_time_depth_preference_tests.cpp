// Synthetic preferences are configuration; no source arrays/metadata are edited.
#include "paleo_data/service.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace paleo::data;
namespace {
std::string u(const QString& v){return v.toUtf8().toStdString();}
void require(bool ok,const std::string& error){if(!ok)throw std::runtime_error(error);}
QVariant sql(const QString& project,const QString& command,const QVariantList& values={}){
    const auto name=QStringLiteral("preference-test-")+QUuid::createUuid().toString();QVariant out;std::string error;
    {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(project+"/data.sqlite");if(!db.open())error=u(db.lastError().text());else{QSqlQuery query(db);if(!query.prepare(command))error=u(query.lastError().text());else{for(const auto& value:values)query.addBindValue(value);if(!query.exec())error=u(query.lastError().text());else if(query.next())out=query.value(0);}}db.close();}QSqlDatabase::removeDatabase(name);require(error.empty(),error);return out;
}
bool same(const std::vector<CorrelationTimeDepthPreference>& a,const std::vector<CorrelationTimeDepthPreference>& b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(a[i].wellId!=b[i].wellId||a[i].timeDepthId!=b[i].timeDepthId||a[i].evidenceJson!=b[i].evidenceJson)return false;return true;}

void verifyImpact(const QString& dir, const QString& firstPath, const QByteArray& source) {
    DataService db;
    std::string error;
    const auto project=dir+"/impact";
    require(db.createProject(u(project),"Preference deltas",error),error);
    // Writable reopen of a pre-feature journal replaces the old metadata triggers.
    db.closeProject();
    sql(project,"DROP TRIGGER pds_model_ds_meta_i");
    sql(project,"DROP TRIGGER pds_model_ds_meta_u");
    sql(project,"DROP TABLE pds_model_preference_write");
    for (const auto& event:QStringList{"INSERT","UPDATE"}) {
        const auto name="pds_model_ds_meta_"+event.left(1).toLower();
        sql(project,"CREATE TRIGGER "+name+" AFTER "+event+" ON ds_meta BEGIN "
                    "INSERT OR IGNORE INTO pds_model_dirty VALUES('store',0,0,0); END");
    }
    require(db.openProject(u(project),error),error);
    ImportReport report;
    require(db.importFile(u(firstPath),{},report,error),error);
    const auto secondPath=dir+"/second.checkshots";
    QFile f(secondPath);
    auto modified=source;
    modified.replace("-80 100","-70 100");
    require(f.open(QIODevice::WriteOnly|QIODevice::NewOnly) && f.write(modified)==modified.size(),"alternate checkshots");
    f.close();
    require(db.importFile(u(secondPath),{},report,error),error);
    std::vector<WellSummary> wells;
    require(db.listWells(wells,error) && wells.size()==2,"two wells for impact");
    std::vector<DataEntry> as,bs;
    require(db.listData("time_depth",wells[0].id,as,error) && as.size()==2,"two time-depth relations in one well");
    require(db.listData("time_depth",wells[1].id,bs,error) && !bs.empty(),"other well relation");
    const CorrelationTimeDepthPreference a{wells[0].id,as[0].id,R"({"sample":"A"})"};
    auto b=a;
    b.timeDepthId=as[1].id;
    const CorrelationTimeDepthPreference other{wells[1].id,bs[0].id,R"({"sample":"other"})"};
    const auto well=[](const auto& v){return std::to_string(v.wellId);};
    const auto pair=[&](const auto& v){return well(v)+"/"+std::to_string(v.timeDepthId);};
    const auto bind=[&](const char* output,const char* kind,const std::string& key){
        require(db.registerResultDependencies({"test-preference-consumer",output,"1"},{{kind,key,{}}},error),error);
    };
    bind("auto","time-depth-preference",well(a));
    bind("other-auto","time-depth-preference",well(other));
    bind("A","time-depth-preference-evidence",pair(a));
    bind("B","time-depth-preference-evidence",pair(b));
    bind("other","time-depth-preference-evidence",pair(other));
    ModelChangeHead base;
    require(db.readModelChangeHead(base,error),error);
    const auto save=[&](const std::vector<CorrelationTimeDepthPreference>& values,
                        const std::set<std::string>& expected, bool reopen=false) {
        require(db.saveCorrelationTimeDepthPreferences(values,error),error);
        if(reopen){db.closeProject();require(db.openProjectReadOnly(u(project),error),error);}
        ResultImpactReport changes;
        require(db.queryModelChangeImpact(base,changes,error),error);
        require(!changes.requiresFullReview,"managed delta was too broad: "+changes.reason);
        std::set<std::string> actual;
        for(const auto& change:changes.affected){
            require(change.distance==1 && change.result.kind=="test-preference-consumer","unexpected consumer");
            actual.insert(change.result.key);
        }
        require(actual==expected,"preference delta affected unexpected consumers");
        require(changes.examinedThrough.sequence==base.sequence+(expected.empty()?0:1),"incorrect change sequence");
        base=changes.examinedThrough;
        if(reopen){db.closeProject();require(db.openProject(u(project),error),error);}
    };
    save({},{});
    save({a},{"auto","A"},true);
    save({other,a},{"other-auto","other"});
    save({a,other},{});
    auto revised=a;
    revised.evidenceJson=R"({"sample":"A2"})";
    save({revised,other},{"A"});
    revised.evidenceJson=R"({ "sample" : "A2" })";
    save({revised,other},{});
    save({b,other},{"auto","A","B"});
    save({other},{"auto","B"},true);
    save({},{"other-auto","other"});
    save({},{});
    // A genuinely unrelated write in the same transaction must retain its conservative signal.
    sql(project,"CREATE TRIGGER extra_preference_change AFTER UPDATE ON ds_meta "
                "WHEN NEW.key='correlation_time_depth_preferences_v1' BEGIN "
                "INSERT INTO ds_meta(key,value) VALUES('other_unclassified_setting','changed'); END");
    require(db.saveCorrelationTimeDepthPreferences({a},error),error);
    ResultImpactReport mixed;
    require(db.queryModelChangeImpact(base,mixed,error),error);
    require(mixed.requiresFullReview && mixed.affected.size()==2,"unclassified sibling was lost");
    sql(project,"DROP TRIGGER extra_preference_change");
    base=mixed.examinedThrough;
    // External writers do not hold the transaction-scoped proof of a validated replacement.
    sql(project,"UPDATE ds_meta SET value='{}' WHERE key='correlation_time_depth_preferences_v1'");
    ResultImpactReport external;
    require(db.queryModelChangeImpact(base,external,error) && external.requiresFullReview,
            "external metadata change did not require review: "+error);
}
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);try{
    QTemporaryDir temp;require(temp.isValid(),"Temporary project");const auto project=temp.path()+"/project",path=temp.path()+"/synthetic.checkshots";
    const QByteArray bytes="# Petrel checkshots format\n# Unit in depth: m\n# Unit in time: ms\n# Unit in X and Y direction: m\nVERSION 1\nBEGIN HEADER\nX\nY\nZ\nTWT picked\nMD\nWell\nEND HEADER\n100 200 0 0 0 \"SYNTH-A\"\n100 200 -100 -80 100 \"SYNTH-A\"\n100 200 -200 -150 200 \"SYNTH-A\"\n300 400 0 0 0 \"SYNTH-B\"\n300 400 -100 -85 100 \"SYNTH-B\"\n300 400 -200 -160 200 \"SYNTH-B\"\n";
    {QFile f(path);require(f.open(QIODevice::WriteOnly|QIODevice::NewOnly)&&f.write(bytes)==bytes.size(),"Write synthetic relation");}
    DataService service;std::string error;require(service.createProject(u(project),"SYNTHETIC preference tests",error),error);std::vector<CorrelationTimeDepthPreference> values;require(service.readCorrelationTimeDepthPreferences(values,error)&&values.empty(),"Missing preferences read empty");ImportReport report;require(service.importFile(u(path),{},report,error)&&report.failed==0,error);
    std::vector<WellSummary> wells;require(service.listWells(wells,error)&&wells.size()==2,"Two synthetic wells");std::sort(wells.begin(),wells.end(),[](const auto& a,const auto& b){return a.id<b.id;});std::vector<DataEntry> a,b;require(service.listData("time_depth",wells[0].id,a,error)&&a.size()==1,"First TD");require(service.listData("time_depth",wells[1].id,b,error)&&b.size()==1,"Second TD");
    const auto original=sql(project,"SELECT payload FROM well_objects WHERE id=?",{a[0].id}).toString();
    values={{wells[0].id,a[0].id,"{\"grade\":\"synthetic provisional\",\"source\":\"author fixture\"}"},{wells[1].id,b[0].id,"{\"source\":\"independent synthetic author\"}"}};require(service.saveCorrelationTimeDepthPreferences(values,error),error);std::vector<CorrelationTimeDepthPreference> saved;require(service.readCorrelationTimeDepthPreferences(saved,error),error);
    auto reversed=values;std::reverse(reversed.begin(),reversed.end());require(service.saveCorrelationTimeDepthPreferences(reversed,error),error);require(sql(project,"SELECT count(*) FROM changes WHERE kind='correlation_time_depth_preferences'").toInt()==1,"Identical bindings are order-independent and idempotent");
    const auto audit=QJsonDocument::fromJson(sql(project,"SELECT description FROM changes WHERE kind='correlation_time_depth_preferences'").toString().toUtf8()).object();require(audit.value("before").isNull()&&audit.value("after").isObject(),"Binding audit before/after");require(!audit.value("sourceMetadataChanged").toBool(true)&&!audit.value("sourceArraysChanged").toBool(true),"Audit distinguishes binding from source changes");
    for(int test=0;test<5;++test){auto invalid=saved;if(test==0)invalid[0].timeDepthId=b[0].id;if(test==1)invalid[0].timeDepthId=999999;if(test==2)invalid[0].wellId=999999;if(test==3)invalid[0].evidenceJson="{}";if(test==4)invalid.push_back(invalid[0]);require(!service.saveCorrelationTimeDepthPreferences(invalid,error)&&!error.empty(),"Invalid ownership/identity/evidence/duplicate accepted");std::vector<CorrelationTimeDepthPreference> current;require(service.readCorrelationTimeDepthPreferences(current,error)&&same(current,saved),"Invalid binding changed prior configuration");}
    sql(project,"CREATE TRIGGER reject_preference_audit BEFORE INSERT ON changes WHEN NEW.kind='correlation_time_depth_preferences' BEGIN SELECT RAISE(ABORT,'synthetic audit failure'); END");auto replacement=saved;replacement[0].evidenceJson="{\"source\":\"synthetic revision\"}";require(!service.saveCorrelationTimeDepthPreferences(replacement,error),"Audit failure must abort binding save");std::vector<CorrelationTimeDepthPreference> rolledBack;require(service.readCorrelationTimeDepthPreferences(rolledBack,error)&&same(rolledBack,saved),"Binding save did not roll back with audit");sql(project,"DROP TRIGGER reject_preference_audit");
    service.closeProject();require(service.openProject(u(project),error),error);std::vector<CorrelationTimeDepthPreference> restored;require(service.readCorrelationTimeDepthPreferences(restored,error)&&same(restored,saved),"Bindings survive reopen");require(sql(project,"SELECT payload FROM well_objects WHERE id=?",{a[0].id}).toString()==original,"Source TD samples or metadata were modified");{QFile file(path);require(file.open(QIODevice::ReadOnly)&&file.readAll()==bytes,"Source file bytes unchanged");}
    const auto stored=sql(project,"SELECT value FROM ds_meta WHERE key='correlation_time_depth_preferences_v1'").toString();sql(project,"UPDATE ds_meta SET value='{}' WHERE key='correlation_time_depth_preferences_v1'");require(!service.readCorrelationTimeDepthPreferences(restored,error)&&restored.empty(),"Malformed persisted binding must fail");require(!service.saveCorrelationTimeDepthPreferences(saved,error),"Unreadable prior audit state cannot be silently replaced");sql(project,"UPDATE ds_meta SET value=? WHERE key='correlation_time_depth_preferences_v1'",{stored});
    require(service.deleteData("time_depth",b[0].id,error),error);require(service.readCorrelationTimeDepthPreferences(restored,error)&&same(restored,saved),"A deleted TD must not make other wells' historical preferences unreadable");require(!service.saveCorrelationTimeDepthPreferences(saved,error),"Save must still reject stale relation bindings");require(service.saveCorrelationTimeDepthPreferences({saved[0]},error),error);require(service.readCorrelationTimeDepthPreferences(restored,error)&&restored.size()==1&&restored[0].timeDepthId==a[0].id,"Stale binding may be explicitly removed without affecting a valid well");
    require(service.saveCorrelationTimeDepthPreferences({},error),error);require(service.readCorrelationTimeDepthPreferences(restored,error)&&restored.empty(),"Explicit empty replacement clears preferences");
    verifyImpact(temp.path(),path,bytes);
    DataService unopened;require(!unopened.readCorrelationTimeDepthPreferences(restored,error),"Unopened service cannot read defaults");std::cout<<"PASS preferred TD ownership, persistence, audit rollback, scope, idempotence and source preservation\n";return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
