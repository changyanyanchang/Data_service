#include "result_dependencies.h"
#include "bounded_metadata.h"
#include "model_change_journal.h"
#include "project_store.h"
#include <QSqlError>
#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <tuple>

namespace paleo::data {
using namespace detail;
namespace {
constexpr int maxVisited=12000;
constexpr int maxEdges=48000;
constexpr int maxInputs=4096;

bool fail(std::string& error,const char* message){error=message;return false;}
bool cursorOk(const QSqlQuery& rows,std::string& error){
    if(!rows.lastError().isValid())return true;
    error=s(rows.lastError().text());return false;
}
bool validPart(const std::string& value,size_t limit,bool empty=false){
    if(value.empty())return empty;
    if(value.size()>limit||value.find('\0')!=std::string::npos)return false;
    const auto text=q(value);
    return !text.trimmed().isEmpty() && text==text.trimmed() && s(text)==value;
}
bool validRef(const ResultVersionRef& ref,bool allowEmptyVersion){
    return validPart(ref.kind,96) && validPart(ref.key,512) && validPart(ref.version,512,allowEmptyVersion);
}
bool schema(ProjectStore& st,std::string& error){
    // These are immutable provenance metadata. They do not modify the scientific
    // values observed by the existing pds_model change journal.
    return st.exec("CREATE TABLE IF NOT EXISTS pds_model_result_versions("
                   "kind TEXT NOT NULL,key TEXT NOT NULL,version TEXT NOT NULL,PRIMARY KEY(kind,key,version)) WITHOUT ROWID",{},error)
        && st.exec("CREATE TABLE IF NOT EXISTS pds_model_result_inputs("
                   "kind TEXT NOT NULL,key TEXT NOT NULL,version TEXT NOT NULL,"
                   "input_kind TEXT NOT NULL,input_key TEXT NOT NULL,input_version TEXT NOT NULL,"
                   "PRIMARY KEY(kind,key,version,input_kind,input_key,input_version),"
                   "FOREIGN KEY(kind,key,version) REFERENCES pds_model_result_versions(kind,key,version)) WITHOUT ROWID",{},error)
        && st.exec("CREATE INDEX IF NOT EXISTS pds_result_consumers ON "
                   "pds_model_result_inputs(input_kind,input_key,input_version,kind,key,version)",{},error);
}
QVariantList parts(const ResultVersionRef& ref){return {q(ref.kind),q(ref.key),q(ref.version)};}
ResultVersionRef readRef(const QSqlQuery& row){
    return {s(row.value(0).toString()),s(row.value(1).toString()),s(row.value(2).toString())};
}

class Dependencies {
    const ProjectStore& store_;
    std::set<QString> tables_;
public:
    explicit Dependencies(const ProjectStore& store): store_(store){}
    bool open(std::string& error){
        QSqlQuery rows;
        if(!store_.exec("SELECT name FROM sqlite_master WHERE type='table' AND name IN "
                        "('vdb_geo_revision','vdb_geo_survey_origin','pds_model_result_inputs','pds_model_result_versions',"
                        "'interpretation_revisions','strat_scheme_revisions','strat_result_bindings','correlation_input_snapshots')",{},error,&rows))return false;
        while(rows.next())tables_.insert(rows.value(0).toString());
        return cursorOk(rows,error);
    }
    bool checkHistoricalCoverage(ResultImpactReport& report,std::string& error)const {
        // Older releases stored these products but did not persist all inputs.
        // The payload is not evidence that the producer consumed a given object.
        using Product=std::tuple<QString,QString,QString,QString>;
        for(const auto& [table,kind,key,version]:std::initializer_list<Product>{
                {"interpretation_revisions","interpretation","interpretation_id","revision"},
                {"strat_scheme_revisions","stratigraphic-scheme","scheme_id","revision"},
                {"strat_result_bindings","subinterval-result","id","id"},
                {"correlation_input_snapshots","correlation-snapshot","id","fingerprint"}}){
            if(!tables_.contains(table))continue;
            QString sql="SELECT 1 FROM "+table+" AS p";
            if(tables_.contains("pds_model_result_versions"))
                sql+=" WHERE NOT EXISTS (SELECT 1 FROM pds_model_result_versions AS v WHERE v.kind='"+kind+
                      "' AND v.key=p."+key+" AND v.version=p."+version+")";
            QSqlQuery row;
            if(!store_.exec(sql+" LIMIT 1",{},error,&row))return false;
            if(row.next()){
                report.requiresFullReview=true;
                report.reason="工区中有历史成果未记录完整输入依赖，请复核相应成果。";
                return true;
            }
            if(!cursorOk(row,error))return false;
        }
        return true;
    }
    template<class Visitor> bool downstream(const ResultVersionRef& from,Visitor visit,std::string& error)const {
        const auto read=[&](const QString& sql,const QVariantList& binds){
            QSqlQuery rows;
            if(!store_.exec(sql,binds,error,&rows))return false;
            while(rows.next())if(!visit(readRef(rows),rows.value(3).toBool()))return false;
            return cursorOk(rows,error);
        };
        if(tables_.contains("pds_model_result_inputs")){
            QString filter="input_kind=? AND input_key=?";
            QVariantList args={q(from.kind),q(from.key)};
            if(!from.version.empty()){filter+=" AND input_version IN ('',?)";args<<q(from.version);}
            if(!read("SELECT kind,key,version,input_version='' FROM pds_model_result_inputs WHERE "+filter,args))return false;
        }
        if(!tables_.contains("vdb_geo_revision"))return true;
        // These relationships already exist in, and are committed atomically by,
        // the native VDB publish/freeze paths, including in older work areas.
        if(from.kind=="vdb-asset" && (from.version.empty() || from.version==from.key))
            return read("SELECT DISTINCT 'vdb-object',r.object_id,r.id,0 FROM vdb_geo_member m "
                        "JOIN vdb_geo_revision r ON r.id=m.revision_id WHERE m.hash=?",{q(from.key)});
        if(from.kind!="vdb-object")return true;
        QString filter="r.object_id=?";
        QVariantList args={q(from.key)};
        if(!from.version.empty()){filter+=" AND r.id=?";args<<q(from.version);}
        // A local edit derives from its actual parent. An independent remote
        // redelivery may supersede an earlier version without consuming it.
        if(!read("SELECT 'vdb-object',child.object_id,child.id,0 FROM vdb_geo_revision r JOIN vdb_geo_revision child "
                 "ON child.parent_id=r.id AND child.origin='local' WHERE "+filter,args))return false;
        if(!read("SELECT 'vdb-delivery',j.id,r.id,0 FROM vdb_geo_revision r JOIN vdb_exchange_job j ON j.revision=r.id WHERE "+filter,args))return false;
        if(!read("SELECT 'source',m.source_id,m.hash,0 FROM vdb_geo_revision r JOIN vdb_geo_member m "
                 "ON m.revision_id=r.id AND m.source_id IS NOT NULL WHERE "+filter,args))return false;
        return !tables_.contains("vdb_geo_survey_origin") ||
               read("SELECT DISTINCT 'vdb-object',s.object_id,s.id,0 FROM vdb_geo_revision r JOIN vdb_geo_survey_origin anchor "
                    "ON anchor.head_revision=r.id JOIN vdb_geo_revision s ON s.id=anchor.revision WHERE "+filter,args);
    }
    bool walk(const std::set<ResultVersionRef>& roots,ResultImpactReport& report,std::string& error)const {
        if(roots.size()>maxVisited)return fail(error,"ResultImpactBudgetExceeded");
        std::deque<std::pair<ResultVersionRef,int>> queue;
        std::map<ResultVersionRef,int> reached;
        std::set<ResultVersionRef> enqueued=roots;
        for(const auto& root:roots)queue.emplace_back(root,0);
        int scanned=0;
        while(!queue.empty()){
            auto [ref,depth]=std::move(queue.front());
            queue.pop_front();
            if(!downstream(ref,[&](const ResultVersionRef& child,bool unversioned){
                if(++scanned>maxEdges || enqueued.size()>maxVisited)return fail(error,"ResultImpactBudgetExceeded");
                report.hasUnversionedInputs|=unversioned;
                reached.try_emplace(child,depth+1);
                if(enqueued.insert(child).second)queue.emplace_back(child,depth+1);
                return true;
            },error))return false;
        }
        for(auto& [ref,depth]:reached)report.affected.push_back({ref,depth});
        std::sort(report.affected.begin(),report.affected.end(),[](const auto& a,const auto& b){
            return std::tie(a.distance,a.result)<std::tie(b.distance,b.result);
        });
        return true;
    }
};
bool boundedWalk(const Dependencies& deps,const std::set<ResultVersionRef>& roots,ResultImpactReport& report,std::string& error){
    if(deps.walk(roots,report,error))return true;
    if(error!="ResultImpactBudgetExceeded")return false;
    error.clear();
    report.affected.clear();
    report.requiresFullReview=true;
    report.reason="依赖范围超过单次核查预算，请按具体输入版本分批复核。";
    return true;
}
}

bool detail::persistResultDependencies(ProjectStore& st,const ResultVersionRef& result,
                                      const std::vector<ResultVersionRef>& inputs,std::string& error,std::size_t distinctInputLimit){
    if(!validRef(result,false))return fail(error,"InvalidResultDependencies");
    if(result.kind=="vdb-object"||result.kind=="vdb-asset"||result.kind=="vdb-delivery"||
       result.kind=="source"||result.kind=="well")return fail(error,"NativeResultKindReserved");
    std::set<ResultVersionRef> expected;
    for(const auto& input:inputs){
        if(!validRef(input,true))return fail(error,"InvalidResultDependencies");
        if(input.kind==result.kind && input.key==result.key && (input.version.empty()||input.version==result.version))
            return fail(error,"CyclicResultDependencies");
        expected.insert(input);
        if(expected.size()>distinctInputLimit)return fail(error,"ResultInputBudgetExceeded");
    }
    if(!schema(st,error))return false;
    auto key=parts(result);
    QSqlQuery row;
    if(!st.exec("SELECT 1 FROM pds_model_result_versions WHERE kind=? AND key=? AND version=?",key,error,&row))return false;
    if(row.next()){
        row.finish();
        if(!st.exec("SELECT input_kind,input_key,input_version FROM pds_model_result_inputs WHERE kind=? AND key=? AND version=?",key,error,&row))return false;
        std::set<ResultVersionRef> previous;
        while(row.next())previous.insert(readRef(row));
        if(!cursorOk(row,error))return false;
        return previous==expected || fail(error,"ResultRevisionDependenciesChanged");
    }
    row.finish();
    if(!expected.empty()){
        Dependencies deps(st);
        ResultImpactReport report;
        if(!deps.open(error)||!deps.walk({result},report,error))return false;
        for(auto& hit:report.affected){
            if(expected.contains(hit.result))return fail(error,"CyclicResultDependencies");
            hit.result.version.clear();
            if(expected.contains(hit.result))return fail(error,"CyclicResultDependencies");
        }
    }
    if(!st.exec("INSERT INTO pds_model_result_versions VALUES(?,?,?)",key,error))return false;
    for(const auto& input:expected){
        if(!st.exec("INSERT INTO pds_model_result_inputs VALUES(?,?,?,?,?,?)",key+parts(input),error))return false;
    }
    return st.exec("INSERT INTO pds_model_dirty(kind,object_id,source_id,deleted) "
                   "VALUES('lineage-ref:'||json_array(?,?,?),1,0,0) ON CONFLICT(kind,object_id) DO NOTHING",key,error);
}

bool DataService::registerResultDependencies(const ResultVersionRef& result,const std::vector<ResultVersionRef>& inputs,std::string& error){
    error.clear();
    auto& st=impl_->store;
    if(!st.db.isOpen()||st.readOnly)return fail(error,"WritableProjectRequired");
    Transaction tx(st,error);
    return tx.active && persistResultDependencies(st,result,inputs,error,maxInputs) && tx.commit(error);
}

bool DataService::queryResultImpact(const ResultVersionRef& changed,ResultImpactReport& result,std::string& error)const {
    result={};error.clear();
    if(!validRef(changed,true))return fail(error,"InvalidResultVersionRef");
    auto& st=impl_->store;
    MetadataReadSnapshot snapshot(st,error);
    Dependencies deps(st);
    ResultImpactReport found;
    if(!snapshot.active() || !deps.open(error) || !deps.checkHistoricalCoverage(found,error) ||
       !boundedWalk(deps,{changed},found,error) || !snapshot.finish(error))return false;
    result=std::move(found);
    return true;
}

bool DataService::queryModelChangeImpact(const ModelChangeHead& since,ResultImpactReport& result,std::string& error)const {
    result={};error.clear();
    if(since.sequence<0)return fail(error,"InvalidModelChangeCursor");
    auto& st=impl_->store;
    MetadataReadSnapshot snapshot(st,error);
    if(!snapshot.active())return false;
    ResultImpactReport found;
    if(!readJournalHead(st,found.examinedThrough,error)){
        if(!error.starts_with("RebuildRequired"))return false;
        error.clear();
    }
    const auto& head=found.examinedThrough;
    if(!head.available || !since.available || since.generation!=head.generation || since.storeId!=head.storeId ||
       since.sequence>head.sequence){
        found.requiresFullReview=true;
        found.reason="变更基线与当前工区历史不连续，请复核成果并重新建立基线。";
    }else{
        Dependencies deps(st);
        if(!deps.open(error) || !deps.checkHistoricalCoverage(found,error))return false;
        QSqlQuery rows;
        if(!st.exec("SELECT count(*),count(CASE WHEN NOT EXISTS(SELECT 1 FROM pds_model_items i "
                    "WHERE i.sequence=b.sequence) THEN 1 END) FROM pds_model_batches b WHERE sequence>? AND sequence<=?",
                    {qlonglong(since.sequence),qlonglong(head.sequence)},error,&rows)||!rows.next())return false;
        if(rows.value(0).toLongLong()!=head.sequence-since.sequence || rows.value(1).toLongLong()){
            found.requiresFullReview=true;
            found.reason="指定期间缺少变更批次或其明细，请复核成果并重新建立基线。";
        }
        rows.finish();
        // Summarize journal metadata inside SQLite; do not transfer after-images
        // of every changed object into the read session.
        if(!st.exec("SELECT DISTINCT kind,object_id,source_id,json_extract(metadata,'$.requiresRebuild'),"
                    "CASE WHEN kind='vdb_revision' THEN json_extract(metadata,'$.value.objectId') END,"
                    "json_extract(metadata,'$.resultInput[0]'),json_extract(metadata,'$.resultInput[1]'),"
                    "json_extract(metadata,'$.resultInput[2]'),"
                    "CASE WHEN kind='well_objects' THEN json_extract(metadata,'$.value.objectKind') END,"
                    "json_extract(metadata,'$.impactDirect') "
                    "FROM pds_model_items WHERE sequence>? AND sequence<=? LIMIT ?",
                    {qlonglong(since.sequence),qlonglong(head.sequence),maxVisited+1},error,&rows))return false;
        std::set<ResultVersionRef> roots;
        int scanned=0;
        while(rows.next()){
            if(++scanned>maxVisited){
                found.requiresFullReview=true;
                found.reason="变更范围超过单次核查预算，请分批复核。";
                break;
            }
            const auto kind=s(rows.value(0).toString()),id=s(rows.value(1).toString());
            if(!rows.value(5).isNull()){
                roots.insert({s(rows.value(5).toString()),s(rows.value(6).toString()),s(rows.value(7).toString())});
                continue;
            }
            if(rows.value(3).toBool() || kind=="store"){
                found.requiresFullReview=true;
                found.reason="变更日志包含无法精确归属的工区变更，请复核成果。";
            }
            if((kind=="well" || kind=="source") && !rows.value(9).isNull() && !rows.value(9).toBool())continue;
            if(kind=="vdb_revision"){
                if(rows.value(4).isNull()){
                    found.requiresFullReview=true;
                    found.reason="历史修订记录缺少所属 VDB 对象，请复核成果。";
                }else roots.insert({"vdb-object",s(rows.value(4).toString()),id});
            }else if(kind!="store")roots.insert({kind=="vdb_object"?"vdb-object":kind,id,{}});
            static const std::map<std::string,std::string> kinds{
                {"curves","curve"},{"horizons","horizon"},{"tracks","interval-track"},{"volumes","volume"},
                {"log_sets","log-set"},{"sample_tables","sample-table"},{"maps","map"},
                {"sections","section"},{"source_tables","source-table"},{"seismic_interpretations","seismic-interpretation"}};
            if(const auto it=kinds.find(kind);it!=kinds.end())roots.insert({it->second,id,{}});
            if(kind=="well_objects"){
                // Deleted after-images have no payload. IDs are shared across
                // both subtypes, so retain candidates for either registration.
                const auto type=rows.value(8).toString();
                if(type.isEmpty() || type=="time_depth")roots.insert({"time-depth",id,{}});
                if(type.isEmpty() || type=="trajectories")roots.insert({"trajectory",id,{}});
                if(type.isEmpty() || type=="markers")roots.insert({"markers",id,{}});
            }
            if(rows.value(9).isNull() && rows.value(2).toLongLong()>0)roots.insert({"source",s(rows.value(2).toString()),{}});
        }
        if(!cursorOk(rows,error))return false;
        rows.finish();
        if(!boundedWalk(deps,roots,found,error))return false;
    }
    if(!snapshot.finish(error))return false;
    result=std::move(found);
    return true;
}
}
