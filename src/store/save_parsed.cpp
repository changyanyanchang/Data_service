#include "project_store.h"
#include "curve_windows.h"
#include <QSqlDriver>
#include <QSqlError>
#include <QJsonDocument>
#include <cstring>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace paleo::data::detail {
namespace {
QJsonObject timeDepthJson(const TimeDepthTable& td){
    QJsonArray points;
    for(const auto& p:td.depthTimePairs)points.append(QJsonObject{
        {"depth",QJsonValue::fromVariant(number(p.depthValue))},
        {"time",QJsonValue::fromVariant(number(p.timeValue))},
        {"x",QJsonValue::fromVariant(number(p.x))},
        {"y",QJsonValue::fromVariant(number(p.y))},
        {"z",QJsonValue::fromVariant(number(p.z))},
        {"verticalDepth",QJsonValue::fromVariant(number(p.verticalDepth))}});
    return {{"depth",depthJson(td.depthInfo)},{"timeUnit",q(td.timeUnit)},
        {"timeType",q(td.timeType)},{"timeReference",q(td.timeReference)},{"timeSign",q(td.timeSign)},
        {"positionDepth",depthJson(td.positionDepthInfo)},
        {"coordinateSystem",q(td.coordinateSystem)},{"coordinateUnit",q(td.coordinateUnit)},
        {"sourceSheet",q(td.sourceSheet)},{"points",points}};
}
struct Sqlite3DirectApi {
    int (*prepare_v2)(void*, const char*, int, void**, const char**) = nullptr;
    int (*bind_int64)(void*, int, long long) = nullptr;
    int (*bind_int)(void*, int, int) = nullptr;
    int (*bind_double)(void*, int, double) = nullptr;
    int (*bind_null)(void*, int) = nullptr;
    int (*step)(void*) = nullptr;
    int (*reset)(void*) = nullptr;
    int (*finalize)(void*) = nullptr;
    const char* (*errmsg)(void*) = nullptr;
    bool ready = false;
};
const Sqlite3DirectApi& resolveSqlite3DirectApi(){
    static const Sqlite3DirectApi api = []{
        Sqlite3DirectApi a;
#ifdef _WIN32
        HMODULE mod = GetModuleHandleW(L"sqlite3.dll");
        if(!mod) return a;
        auto load = [mod](const char* name)->void*{
            return reinterpret_cast<void*>(GetProcAddress(mod, name));
        };
#else
        auto load = [](const char* name)->void*{
            return dlsym(RTLD_DEFAULT, name);
        };
#endif
        a.prepare_v2 = reinterpret_cast<decltype(a.prepare_v2)>(load("sqlite3_prepare_v2"));
        a.bind_int64 = reinterpret_cast<decltype(a.bind_int64)>(load("sqlite3_bind_int64"));
        a.bind_int = reinterpret_cast<decltype(a.bind_int)>(load("sqlite3_bind_int"));
        a.bind_double = reinterpret_cast<decltype(a.bind_double)>(load("sqlite3_bind_double"));
        a.bind_null = reinterpret_cast<decltype(a.bind_null)>(load("sqlite3_bind_null"));
        a.step = reinterpret_cast<decltype(a.step)>(load("sqlite3_step"));
        a.reset = reinterpret_cast<decltype(a.reset)>(load("sqlite3_reset"));
        a.finalize = reinterpret_cast<decltype(a.finalize)>(load("sqlite3_finalize"));
        a.errmsg = reinterpret_cast<decltype(a.errmsg)>(load("sqlite3_errmsg"));
        a.ready = a.prepare_v2 && a.bind_int64 && a.bind_int && a.bind_double &&
                  a.bind_null && a.step && a.reset && a.finalize && a.errmsg;
        return a;
    }();
    return api;
}
enum class DirectInsertStatus { Success, Failed, Unavailable };
DirectInsertStatus insertHorizonPointsDirectSqlite3(QSqlDatabase& db, long long hid,
                                                      const std::vector<SeismicHorizonPoint>& points,
                                                      std::string& e, const CancelCheck& cancelled){
    if(points.empty()) return DirectInsertStatus::Success;
    const auto& api = resolveSqlite3DirectApi();
    if(!api.ready) return DirectInsertStatus::Unavailable;
    QSqlDriver* driver = db.driver();
    if(!driver) return DirectInsertStatus::Unavailable;
    const QVariant handle = driver->handle();
    const char* tn = handle.typeName();
    if(!handle.isValid() || !tn || std::strstr(tn, "sqlite3") == nullptr ||
       std::strchr(tn, '*') == nullptr || handle.metaType().sizeOf() != sizeof(void*)){
        return DirectInsertStatus::Unavailable;
    }
    void* rawDb = *static_cast<void* const*>(handle.constData());
    if(!rawDb) return DirectInsertStatus::Unavailable;
    static constexpr const char* kSql =
        "INSERT INTO horizon_points(horizon_id,seq,inline_no,crossline_no,x,y,z) VALUES(?,?,?,?,?,?,?)";
    void* stmt = nullptr;
    if(api.prepare_v2(rawDb, kSql, -1, &stmt, nullptr) != 0 || !stmt){
        const char* msg = api.errmsg(rawDb);
        e = msg ? msg : "horizon_points prepare failed";
        return DirectInsertStatus::Failed;
    }
    struct StmtGuard {
        int (*finalize)(void*);
        void* stmt;
        ~StmtGuard(){ if(stmt) finalize(stmt); }
    } guard{api.finalize, stmt};
    api.bind_int64(stmt, 1, hid);
    const size_t total = points.size();
    for(size_t i = 0; i < total; ++i){
        if((i & 8191) == 0 && cancelled && cancelled()){
            e = "已取消";
            return DirectInsertStatus::Failed;
        }
        const auto& p = points[i];
        api.bind_int64(stmt, 2, static_cast<long long>(i));
        api.bind_int(stmt, 3, p.inlineNumber);
        api.bind_int(stmt, 4, p.crosslineNumber);
        if(std::isfinite(p.x)) api.bind_double(stmt, 5, p.x); else api.bind_null(stmt, 5);
        if(std::isfinite(p.y)) api.bind_double(stmt, 6, p.y); else api.bind_null(stmt, 6);
        if(std::isfinite(p.zTime)) api.bind_double(stmt, 7, p.zTime); else api.bind_null(stmt, 7);
        if(api.step(stmt) != 101){
            const char* msg = api.errmsg(rawDb);
            e = msg ? msg : "horizon_points direct insert failed";
            return DirectInsertStatus::Failed;
        }
        api.reset(stmt);
    }
    return DirectInsertStatus::Success;
}
bool insertHorizonPointsFast(QSqlDatabase& db,long long hid,const std::vector<SeismicHorizonPoint>& points,
                             std::string& e,const CancelCheck& cancelled){
    if(points.empty())return true;
    const auto direct=insertHorizonPointsDirectSqlite3(db,hid,points,e,cancelled);
    if(direct==DirectInsertStatus::Success)return true;
    if(direct==DirectInsertStatus::Failed)return false;
    const QString statement=QStringLiteral("INSERT INTO horizon_points(horizon_id,seq,inline_no,crossline_no,x,y,z) VALUES ");
    static const QString tuple=QStringLiteral("(?,?,?,?,?,?,?)");
    const size_t total=points.size();
    // Target 4096 rows (28,672 params < SQLite 3.32+ default 32,766 limit).
    // If the runtime SQLite rejects that prepare, transparently fall back to 128.
    size_t chunkSize=4096;
    QSqlQuery query(db);
    size_t preparedRows=0;
    const auto ensurePrepared=[&](size_t count)->bool{
        if(count==preparedRows)return true;
        if(query.prepare(statement+QStringList(qsizetype(count),tuple).join(','))){
            preparedRows=count;return true;
        }
        return false;
    };
    const size_t probeCount=std::min(chunkSize,total);
    if(!ensurePrepared(probeCount)){
        chunkSize=128;
        if(!ensurePrepared(std::min(chunkSize,total))){e=s(query.lastError().text());return false;}
    }
    const QVariant hidVal(hid);
    for(size_t offset=0;offset<total;offset+=chunkSize){
        if(cancelled&&cancelled()){e="已取消";return false;}
        const size_t count=std::min(chunkSize,total-offset);
        if(!ensurePrepared(count)){e=s(query.lastError().text());return false;}
        int b=0;
        for(size_t i=0;i<count;++i){
            const auto& p=points[offset+i];
            query.bindValue(b++,hidVal);
            query.bindValue(b++,qlonglong(offset+i));
            query.bindValue(b++,p.inlineNumber);
            query.bindValue(b++,p.crosslineNumber);
            query.bindValue(b++,std::isfinite(p.x)?QVariant(p.x):QVariant());
            query.bindValue(b++,std::isfinite(p.y)?QVariant(p.y):QVariant());
            query.bindValue(b++,std::isfinite(p.zTime)?QVariant(p.zTime):QVariant());
        }
        if(!query.exec()){e=s(query.lastError().text());return false;}
    }
    return true;
}
}

bool ProjectStore::saveParsed(long long sourceId,const ParsedFile& file,const ParseOptions& options,std::string& e,const CancelCheck& cancelled,bool inputNullsResolved){
    if(!ensureCurveWindowSchema(*this,e))return false;
    auto insert=[&](const QString& sql,const QVariantList& args,long long& id){QSqlQuery r;if(!exec(sql,args,e,&r))return false;id=r.lastInsertId().toLongLong();return true;};
    auto insertRows=[&](const QString& statement,const QVector<QVariantList>& columns){
        if(columns.isEmpty()||columns.front().isEmpty())return true;
        const auto rows=columns.front().size();
        for(const auto& column:columns)if(column.size()!=rows){e="批量写入列长度不一致";return false;}
        // QSQLite implements execBatch as individual executions. One bounded
        // VALUES statement amortizes that work, without disabling row triggers.
        // Stay below SQLite's legacy 999-variable limit as well as the existing
        // 256-row cancellation interval.
        const auto chunkSize=std::min<qsizetype>(256,900/columns.size());
        if(chunkSize<1){e="批量写入列数超出参数预算";return false;}
        const auto tuple="("+QStringList(columns.size(),"?").join(',')+")";
        QSqlQuery query(db);qsizetype preparedRows=0;
        for(qsizetype offset=0;offset<rows;offset+=chunkSize){
            if(cancelled&&cancelled()){e="已取消";return false;}
            const auto count=std::min(chunkSize,rows-offset);
            if(count!=preparedRows){
                if(!query.prepare(statement+" VALUES "+QStringList(count,tuple).join(','))){e=s(query.lastError().text());return false;}
                preparedRows=count;
            }
            int binding=0;
            for(qsizetype row=0;row<count;++row)for(const auto& column:columns)query.bindValue(binding++,column[offset+row]);
            if(!query.exec()){e=s(query.lastError().text());return false;}
        }
        return true;
    };
    for(const auto& issue:file.issues)if(!exec("INSERT INTO issues(source_id,code,message,original_text,sheet,row_num,blocking) VALUES(?,?,?,?,?,?,?)",{sourceId,q(issue.code),q(issue.message),q(issue.originalText),q(issue.sheet),issue.row,issue.blocking},e))return false;
    for(const auto& well:file.wells){
        long long wid;if(!ensureWell(well.wellInfo,wid,e))return false;
        const auto& w=well.wellInfo;
        if(std::isfinite(w.wellheadX)&&std::isfinite(w.wellheadY)){
            if(!saveCoordinateSystemCandidate(sourceId,"well",wid,w.coordinateSystem,w.coordinateUnit,e))return false;
            QSqlQuery old;if(!exec("SELECT x,y,crs,unit FROM wells WHERE id=?",{wid},e,&old))return false;old.next();
            if(!old.value(0).isNull()&&(old.value(0).toDouble()!=w.wellheadX||old.value(1).toDouble()!=w.wellheadY||old.value(2).toString()!=q(w.coordinateSystem)||old.value(3).toString()!=q(w.coordinateUnit))){
                if(!exec("INSERT INTO issues(source_id,code,message,original_text,blocking) VALUES(?,?,?,?,1)",{sourceId,"coordinate_conflict",q(w.wellName)+" 的井坐标与已保存记录不同，未覆盖",QString("%1,%2").arg(w.wellheadX,0,'g',16).arg(w.wellheadY,0,'g',16)},e))return false;
            }else if(!exec("UPDATE wells SET x=?,y=?,crs=?,unit=? WHERE id=?",{w.wellheadX,w.wellheadY,q(w.coordinateSystem),q(w.coordinateUnit),wid},e))return false;
        }
        QSqlQuery depthRow;if(!exec("SELECT depth_json FROM wells WHERE id=?",{wid},e,&depthRow)||!depthRow.next())return false;auto merged=object(depthRow.value(0).toString());const auto incoming=depthJson(well.defaultDepthInfo);bool depthConflict=false;
        for(auto it=incoming.begin();it!=incoming.end();++it){if(it.value().toString().isEmpty())continue;const auto previous=merged[it.key()].toString();if(previous.isEmpty())merged[it.key()]=it.value();else if(previous!=it.value().toString())depthConflict=true;}
        if(depthConflict){if(!exec("INSERT INTO issues(source_id,code,message,original_text,blocking) VALUES(?,?,?,?,1)",{sourceId,"well_depth_context_conflict",q(w.wellName)+" 的默认深度约定冲突，本批井数据未发布；请核对映射或明确转换",json(incoming)},e))return false;continue;}
        if(!exec("UPDATE wells SET depth_json=? WHERE id=?",{json(merged),wid},e))return false;
        for(const auto& log:well.wellbore.logSets){
            auto n=log.samplingAxis.depthValues.size();
            if((!log.samplingAxis.tvdValues.empty()&&log.samplingAxis.tvdValues.size()!=n)||(!log.samplingAxis.tvdssValues.empty()&&log.samplingAxis.tvdssValues.size()!=n)){e="附加深度轴长度不一致";return false;}
            long long sid;if(!insert("INSERT INTO log_sets(well_id,source_id,name,depth_json,depths,tvd,tvdss,step,sample_count,sheet) VALUES(?,?,?,?,?,?,?,?,?,?)",{wid,sourceId,q(log.logSetName),json(depthJson(log.depthInfo)),pack(log.samplingAxis.depthValues),pack(log.samplingAxis.tvdValues),pack(log.samplingAxis.tvdssValues),number(log.samplingAxis.sampleStep),qlonglong(n),q(log.sourceSheet)},sid))return false;
            if(!writeCurveAxisWindows(*this,sid,log.samplingAxis,e,cancelled))return false;
            for(const auto& curve:log.logCurves){
                if(curve.sampleValues.size()!=n){e="曲线与深度轴长度不一致";return false;}
                std::vector<double> effective=curve.sampleValues;
                QByteArray quality(qsizetype(n),char(0));bool changed=false;
                const CurveCleaningRule* rule=nullptr;
                for(const auto& candidate:options.cleaningRules)if(!candidate.curveType.empty()&&q(candidate.curveType).compare(q(curve.curveName),Qt::CaseInsensitive)==0){rule=&candidate;break;}
                bool rangeValid=rule&&(!rule->checkMinimum&&!rule->checkMaximum||(!rule->unit.empty()&&rule->unit==curve.curveUnit&&(!rule->checkMinimum||std::isfinite(rule->minimum))&&(!rule->checkMaximum||std::isfinite(rule->maximum))&&(!rule->checkMinimum||!rule->checkMaximum||rule->minimum<=rule->maximum)));
                if(rule&&!rangeValid&&!exec("INSERT INTO issues(source_id,code,message,blocking) VALUES(?,?,?,0)",{sourceId,"cleaning_rule_units",q(curve.curveName)+" 清理范围未应用：单位未确认、不匹配或阈值无效"},e))return false;
                auto nulls=!file.declaredNullValues.empty()?file.declaredNullValues:(rule&&!rule->nullValues.empty()?rule->nullValues:std::vector<double>{-99999,-9999,-999,-999.25});
                for(size_t i=0;i<n;++i){if(i%8192==0&&cancelled&&cancelled()){e="已取消";return false;}bool missing=!std::isfinite(effective[i]);if(!inputNullsResolved)for(double null:nulls)if(effective[i]==null)missing=true;if(missing){quality[qsizetype(i)]=1;if(std::isfinite(effective[i]))changed=true;effective[i]=Missing;}else if(rangeValid&&((rule->checkMinimum&&effective[i]<rule->minimum)||(rule->checkMaximum&&effective[i]>rule->maximum))){quality[qsizetype(i)]=2;if(rule->replaceInvalidWithMissing){effective[i]=Missing;changed=true;}}}
                QJsonArray declared;for(double v:file.declaredNullValues)declared.append(v);
                QJsonObject rules{{"declared_nulls",declared}};if(rule){rules["curve"]=q(rule->curveType);rules["unit"]=q(rule->unit);rules["rangeApplied"]=rangeValid;rules["checkMinimum"]=rule->checkMinimum;rules["minimum"]=rule->minimum;rules["checkMaximum"]=rule->checkMaximum;rules["maximum"]=rule->maximum;rules["replace"]=rule->replaceInvalidWithMissing;QJsonArray configured;for(double v:rule->nullValues)configured.append(v);rules["nulls"]=configured;}
                long long cid;if(!insert("INSERT INTO curves(set_id,name,unit,description,raw_values,processed_values,quality,rule_json) VALUES(?,?,?,?,?,?,?,?)",{sid,q(curve.curveName),q(curve.curveUnit),q(curve.description),pack(curve.sampleValues),changed?QVariant(pack(effective)):QVariant(),quality,json(rules)},cid))return false;
                if(!writeCurveValueWindows(*this,cid,sid,curve.sampleValues,changed?&effective:nullptr,quality,e,cancelled))return false;
            }
        }
        for(const auto& track:well.wellbore.intervalTracks){
            long long tid;if(!insert("INSERT INTO tracks(well_id,source_id,name,type,depth_json,sheet) VALUES(?,?,?,?,?,?)",{wid,sourceId,q(track.trackName),q(track.trackType),json(depthJson(track.depthInfo)),q(track.sourceSheet)},tid))return false;
            const QString statement="INSERT INTO intervals(track_id,ordinal,original_id,name,top,bottom,top_tvd,bottom_tvd,top_ss,bottom_ss,facies,top_unc,bottom_unc,not_penetrated,properties,source_row)";
            QVector<QVariantList> columns(16);int order=0;
            for(const auto& v:track.intervals){int c=0;columns[c++]<<tid;columns[c++]<<order++;columns[c++]<<v.intervalId;columns[c++]<<q(v.intervalName);columns[c++]<<number(v.topDepth);columns[c++]<<number(v.bottomDepth);columns[c++]<<number(v.topTvd);columns[c++]<<number(v.bottomTvd);columns[c++]<<number(v.topTvdss);columns[c++]<<number(v.bottomTvdss);columns[c++]<<q(v.faciesType);columns[c++]<<v.topUnconformity;columns[c++]<<v.bottomUnconformity;columns[c++]<<v.bottomNotPenetrated;columns[c++]<<json(measurementsJson(v.properties));columns[c++]<<v.sourceRow;}
            if(!insertRows(statement,columns))return false;
        }
        for(const auto& table:well.wellbore.sampleTables){
            long long tid;if(!insert("INSERT INTO sample_tables(well_id,source_id,name,sheet) VALUES(?,?,?,?)",{wid,sourceId,q(table.tableName),q(table.sourceSheet)},tid))return false;
            for(const auto& sample:table.samples){long long sid;if(!insert("INSERT INTO samples(table_id,number,type,source_range,top,bottom) VALUES(?,?,?,?,?,?)",{tid,q(sample.sampleNumber),q(sample.sampleType),q(sample.sourceRange),number(sample.topDepth),number(sample.bottomDepth)},sid))return false;
                const QString statement="INSERT INTO measurements(sample_id,name,unit,value,original_text)";
                QVector<QVariantList> columns(5);
                for(const auto& m:sample.measurements){int c=0;columns[c++]<<sid;columns[c++]<<q(m.measurementName);columns[c++]<<q(m.measurementUnit);columns[c++]<<number(m.numericValue);columns[c++]<<q(m.originalText);}
                if(!insertRows(statement,columns))return false;
            }
        }
        for(const auto& trajectory:well.wellbore.trajectories){QJsonArray points;for(auto& p:trajectory.surveyPoints)points.append(QJsonObject{{"md",QJsonValue::fromVariant(number(p.measuredDepth))},{"inclination",QJsonValue::fromVariant(number(p.inclinationDegrees))},{"azimuth",QJsonValue::fromVariant(number(p.azimuthDegrees))},{"verticalDepth",QJsonValue::fromVariant(number(p.verticalDepth))},{"eastOffset",QJsonValue::fromVariant(number(p.eastOffset))},{"northOffset",QJsonValue::fromVariant(number(p.northOffset))},{"projectedX",QJsonValue::fromVariant(number(p.projectedX))},{"projectedY",QJsonValue::fromVariant(number(p.projectedY))},{"elevation",QJsonValue::fromVariant(number(p.elevation))},{"horizontalBranch",q(p.horizontalBranch)}});if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",{wid,sourceId,"trajectories",q(trajectory.surveyName),json(QJsonObject{{"azimuthReference",q(trajectory.azimuthReference)},{"points",points}})},e))return false;}
        for(const auto& td:well.timeDepthRelations){if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",{wid,sourceId,"time_depth",q(td.relationName),json(timeDepthJson(td))},e))return false;}
        for(const auto& mt:well.wellbore.markerTracks){QJsonArray points;for(auto& p:mt.markers)points.append(QJsonObject{{"id",p.markerId},{"name",q(p.markerName)},{"depth",QJsonValue::fromVariant(number(p.depthValue))},{"tvd",QJsonValue::fromVariant(number(p.tvd))},{"tvdss",QJsonValue::fromVariant(number(p.tvdss))},{"row",p.sourceRow}});if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",{wid,sourceId,"markers",q(mt.trackName),json(QJsonObject{{"depth",depthJson(mt.depthInfo)},{"points",points}})},e))return false;}
        for(const auto& ct:well.wellbore.corePhotoTracks){QJsonArray images;for(auto& p:ct.photos)images.append(QJsonObject{{"path",q(p.imagePath)},{"top",QJsonValue::fromVariant(number(p.topDepth))},{"bottom",QJsonValue::fromVariant(number(p.bottomDepth))},{"description",q(p.description)}});if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",{wid,sourceId,"core_photos",q(ct.trackName),json(images)},e))return false;}
        for(const auto& a:well.attachments)if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",{wid,sourceId,"attachments",q(a.attachmentName),json(QJsonObject{{"path",q(a.filePath)},{"type",q(a.attachmentType)},{"targetType",q(a.targetType)},{"targetId",a.targetId}})},e))return false;
    }
    for(const auto& v:file.volumes){QJsonObject g{{"traceCount",double(v.geometry.traceCount)},{"inlineMin",v.geometry.inlineMin},{"inlineMax",v.geometry.inlineMax},{"crosslineMin",v.geometry.crosslineMin},{"crosslineMax",v.geometry.crosslineMax},{"crs",q(v.geometry.coordinateSystem)},{"unit",q(v.geometry.coordinateUnit)}};QJsonObject sampling{{"sampleCount",v.sampling.sampleCount},{"firstTime",QJsonValue::fromVariant(number(v.sampling.firstTime))},{"sampleInterval",QJsonValue::fromVariant(number(v.sampling.sampleInterval))},{"timeUnit",q(v.sampling.timeUnit)},{"timeType",q(v.sampling.timeType)},{"timeReference",q(v.sampling.timeReference)}};
        if(!exec("INSERT INTO volumes(source_id,name,path,format,amplitude_unit,geometry,sampling) VALUES(?,?,?,?,?,?,?)",{sourceId,q(v.volumeName),q(v.dataFile),q(v.fileFormat),q(v.amplitudeUnit),json(g),json(sampling)},e))return false;}
    for(const auto& td:file.unassignedTimeDepth){if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(NULL,?,?,?,?)",{sourceId,"time_depth",q(td.relationName),json(timeDepthJson(td))},e))return false;}
    for(const auto& h:file.horizons){
        long long hid;
        const int level=h.level==2?2:1;
        if(!insert("INSERT INTO horizons(source_id,name,volume_id,crs,unit,time_unit,time_type,time_reference,level,parent_top,parent_bottom,source_index) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                   {sourceId,q(h.horizonName),h.parentVolumeId?QVariant(h.parentVolumeId):QVariant(),q(h.coordinateSystem),q(h.coordinateUnit),q(h.timeUnit),q(h.timeType),q(h.timeReference),level,q(h.parentTop),q(h.parentBottom),h.sourceIndex},hid))return false;
        if(bulkHorizonDeferEligible&&!bulkHorizonDeferred&&h.points.size()>=50000){
            if(!deferHorizonBulkIndexes(e))return false;
        }
        if(!insertHorizonPointsFast(db,hid,h.points,e,cancelled))return false;
    }
    for(const auto& m:file.maps){QJsonArray strata;for(auto& stratum:m.stratigraphicNames)strata.append(q(stratum));if(!exec("INSERT INTO maps(source_id,name,type,area,strata,image_path,source_file,source_location,crs,geo_status,geo_file,description) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",{sourceId,q(m.mapName),q(m.mapType),q(m.areaName),json(strata),q(m.imagePath),q(m.sourceFile),q(m.sourceLocation),q(m.coordinateSystem),m.georeferenceStatus,q(m.georeferenceFile),q(m.description)},e))return false;}
    for(const auto& t:file.sourceTables){
        long long tid;if(!insert("INSERT INTO source_tables(source_id,name,rows,columns) VALUES(?,?,?,?)",{sourceId,q(t.sheetName),t.rowCount,t.columnCount},tid))return false;
        const QString statement="INSERT INTO source_cells(table_id,row_num,col_num,text)";
        QVector<QVariantList> columns(4);
        for(const auto& cell:t.cells){int c=0;columns[c++]<<tid;columns[c++]<<cell.row;columns[c++]<<cell.column;columns[c++]<<q(cell.text);}
        if(!insertRows(statement,columns))return false;
    }
    return saveParsedCoordinateSystems(sourceId,file,e);
}
}
