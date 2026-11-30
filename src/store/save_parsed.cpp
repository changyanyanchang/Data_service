#include "project_store.h"
#include "curve_windows.h"
#include "wellbore_identity_store.h"
#include "well_identity_store.h"
#include "well_header_store.h"
#include <QSqlError>
#include <QJsonDocument>
#include <QStringList>

namespace paleo::data::detail {
namespace {
bool validEvidence(const FaciesEvidence& observation){
    static const QStringList types{"岩心","井壁取心","岩屑录井","测井相","气测","成像测井","地震"};
    const auto type=q(observation.evidenceType);
    const auto description=q(observation.evidenceDescription);
    const auto tag=q(observation.logFaciesTag);
    return fitsDepthHundredths(observation.topMeasuredDepth) && fitsDepthHundredths(observation.bottomMeasuredDepth)
        && observation.topMeasuredDepth<=observation.bottomMeasuredDepth && types.contains(type)
        && !description.trimmed().isEmpty() && description.toUcs4().size()<=1000
        && q(observation.evidenceCode).toUcs4().size()<=64 && tag.toUcs4().size()<=128
        && (type!="测井相" || !tag.trimmed().isEmpty());
}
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
}

bool ProjectStore::saveParsed(long long sourceId,const ParsedFile& file,const ParseOptions& options,std::string& e,const CancelCheck& cancelled,bool inputNullsResolved,const std::vector<WellboreRef>* owners){
    if (owners && owners->size()!=file.wells.size()) { e="Wellbore owner count mismatch"; return false; }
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
    for(size_t index=0;index<file.wells.size();++index){
        const auto& well=file.wells[index];
        const auto* bore=owners?&(*owners)[index]:nullptr;
        long long wid=0;
        if(bore){
            if(!prepareBoundBore(*this,*bore,e))return false;
            wid=bore->wellId;
            if(!exec("INSERT INTO wellbore_published_members(source_id,member_index,well_id,bore_key) VALUES(?,?,?,?)",
                     {sourceId,qlonglong(index),wid,q(bore->key)},e))return false;
            if(!well.wellInfo.uwi.empty()){
                std::optional<long long> confirmed;
                if(!findConfirmedUwi(*this,well.wellInfo.uwi,confirmed,e))return false;
                if(!confirmed || *confirmed!=wid){e="Source UWI does not match bound well";return false;}
            }
        }else if(!ensureWell(well.wellInfo,wid,e))return false;
        const auto insertOwned=[&](WellboreObjectKind kind,const QString& sql,const QVariantList& args,long long& id){
            return insert(sql,args,id) && (!bore || saveBoundObject(*this,*bore,kind,id,e));
        };
        const auto insertWellObject=[&](const QVariantList& args){
            long long id=0;
            return insertOwned(WellboreObjectKind::WellObject,"INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(?,?,?,?,?)",args,id);
        };
        const auto& w=well.wellInfo;
        if(bore && !mergeBoundWellFields(*this,wid,w,bore->key=="main",sourceId,e))return false;
        if(!storeWellHeader(*this,wid,w.headerDetails,true,e,bore?sourceId:0))return false;
        if(std::isfinite(w.wellheadX)&&std::isfinite(w.wellheadY)){
            if(!saveCoordinateSystemCandidate(sourceId,"well",wid,w.coordinateSystem,w.coordinateUnit,e))return false;
            QSqlQuery old;if(!exec("SELECT x,y,crs,unit FROM wells WHERE id=?",{wid},e,&old))return false;old.next();
            if(!old.value(0).isNull()&&(old.value(0).toDouble()!=w.wellheadX||old.value(1).toDouble()!=w.wellheadY||old.value(2).toString()!=q(w.coordinateSystem)||old.value(3).toString()!=q(w.coordinateUnit))){
                if(!exec("INSERT INTO issues(source_id,code,message,original_text,blocking) VALUES(?,?,?,?,1)",{sourceId,"coordinate_conflict",q(w.wellName)+" 的井坐标与已保存记录不同，未覆盖",QString("%1,%2").arg(w.wellheadX,0,'g',16).arg(w.wellheadY,0,'g',16)},e))return false;
            }else if(!exec("UPDATE wells SET x=?,y=?,crs=?,unit=? WHERE id=?",{w.wellheadX,w.wellheadY,q(w.coordinateSystem),q(w.coordinateUnit),wid},e))return false;
        }
        const bool branchDepth=bore && bore->key!="main";
        QSqlQuery depthRow;
        if(branchDepth){
            if(!exec("SELECT depth_json,drilled_md FROM wellbore_depth_context WHERE well_id=? AND bore_key=?",{wid,q(bore->key)},e,&depthRow))return false;
        }else if(!exec("SELECT depth_json FROM wells WHERE id=?",{wid},e,&depthRow))return false;
        const bool hadDepth=depthRow.next();
        auto merged=hadDepth?object(depthRow.value(0).toString()):QJsonObject{};
        const auto drilledMd=branchDepth && hadDepth?depthRow.value(1):QVariant{};
        depthRow.finish();
        const auto incoming=depthJson(well.defaultDepthInfo);bool depthConflict=false;
        for(auto it=incoming.begin();it!=incoming.end();++it){if(it.value().toString().isEmpty())continue;const auto previous=merged[it.key()].toString();if(previous.isEmpty())merged[it.key()]=it.value();else if(previous!=it.value().toString())depthConflict=true;}
        if(depthConflict){if(!exec("INSERT INTO issues(source_id,code,message,original_text,blocking) VALUES(?,?,?,?,1)",{sourceId,"well_depth_context_conflict",q(w.wellName)+" 的默认深度约定冲突，本批井数据未发布；请核对映射或明确转换",json(incoming)},e))return false;continue;}
        if(branchDepth){
            const auto previousDepth=drilledMd.isNull()?QJsonValue():QJsonValue(drilledMd.toDouble());
            if(std::isfinite(w.totalDrilledDepth) && !recordHeaderObservation(*this,wid,q(bore->key),"drilledMD",sourceId,
                    previousDepth,w.totalDrilledDepth,e))return false;
            if(!exec("INSERT INTO wellbore_depth_context(well_id,bore_key,depth_json,drilled_md) VALUES(?,?,?,?) ON CONFLICT(well_id,bore_key) "
                     "DO UPDATE SET depth_json=excluded.depth_json,drilled_md=coalesce(excluded.drilled_md,wellbore_depth_context.drilled_md)",
                     {wid,q(bore->key),json(merged),number(w.totalDrilledDepth)},e))return false;
        }else if(!exec("UPDATE wells SET depth_json=? WHERE id=?",{json(merged),wid},e))return false;
        for(const auto& log:well.wellbore.logSets){
            auto n=log.samplingAxis.depthValues.size();
            if((!log.samplingAxis.tvdValues.empty()&&log.samplingAxis.tvdValues.size()!=n)||(!log.samplingAxis.tvdssValues.empty()&&log.samplingAxis.tvdssValues.size()!=n)){e="附加深度轴长度不一致";return false;}
            long long sid;if(!insertOwned(WellboreObjectKind::LogSet,"INSERT INTO log_sets(well_id,source_id,name,depth_json,depths,tvd,tvdss,step,sample_count,sheet) VALUES(?,?,?,?,?,?,?,?,?,?)",{wid,sourceId,q(log.logSetName),json(depthJson(log.depthInfo)),pack(log.samplingAxis.depthValues),pack(log.samplingAxis.tvdValues),pack(log.samplingAxis.tvdssValues),number(log.samplingAxis.sampleStep),qlonglong(n),q(log.sourceSheet)},sid))return false;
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
            long long tid;if(!insertOwned(WellboreObjectKind::IntervalTrack,"INSERT INTO tracks(well_id,source_id,name,type,depth_json,sheet) VALUES(?,?,?,?,?,?)",{wid,sourceId,q(track.trackName),q(track.trackType),json(depthJson(track.depthInfo)),q(track.sourceSheet)},tid))return false;
            const QString statement="INSERT INTO intervals(track_id,ordinal,original_id,name,top,bottom,top_tvd,bottom_tvd,top_ss,bottom_ss,facies,top_unc,bottom_unc,not_penetrated,properties,source_row)";
            QVector<QVariantList> columns(16);int order=0;
            for(const auto& v:track.intervals){int c=0;columns[c++]<<tid;columns[c++]<<order++;columns[c++]<<v.intervalId;columns[c++]<<q(v.intervalName);columns[c++]<<number(v.topDepth);columns[c++]<<number(v.bottomDepth);columns[c++]<<number(v.topTvd);columns[c++]<<number(v.bottomTvd);columns[c++]<<number(v.topTvdss);columns[c++]<<number(v.bottomTvdss);columns[c++]<<q(v.faciesType);columns[c++]<<v.topUnconformity;columns[c++]<<v.bottomUnconformity;columns[c++]<<v.bottomNotPenetrated;columns[c++]<<json(measurementsJson(v.properties));columns[c++]<<v.sourceRow;}
            if(!insertRows(statement,columns))return false;
        }
        for(const auto& table:well.wellbore.sampleTables){
            long long tid;if(!insertOwned(WellboreObjectKind::SampleTable,"INSERT INTO sample_tables(well_id,source_id,name,sheet) VALUES(?,?,?,?)",{wid,sourceId,q(table.tableName),q(table.sourceSheet)},tid))return false;
            for(const auto& sample:table.samples){long long sid;if(!insert("INSERT INTO samples(table_id,number,type,source_range,top,bottom) VALUES(?,?,?,?,?,?)",{tid,q(sample.sampleNumber),q(sample.sampleType),q(sample.sourceRange),number(sample.topDepth),number(sample.bottomDepth)},sid))return false;
                const QString statement="INSERT INTO measurements(sample_id,name,unit,value,original_text)";
                QVector<QVariantList> columns(5);
                for(const auto& m:sample.measurements){int c=0;columns[c++]<<sid;columns[c++]<<q(m.measurementName);columns[c++]<<q(m.measurementUnit);columns[c++]<<number(m.numericValue);columns[c++]<<q(m.originalText);}
                if(!insertRows(statement,columns))return false;
            }
        }
        for(const auto& observation:well.wellbore.faciesEvidence){
            if(!validEvidence(observation)){e="Invalid facies evidence record";return false;}
            QJsonObject data{{"topMD",observation.topMeasuredDepth},{"bottomMD",observation.bottomMeasuredDepth},
                {"type",q(observation.evidenceType)},{"code",q(observation.evidenceCode)},
                {"description",q(observation.evidenceDescription)},{"logFaciesTag",q(observation.logFaciesTag)}};
            data["method"]=q(observation.interpretationMethod);
            data["assessment"]=q(observation.localAssessment);
            QJsonArray fingerprints;
            for(const auto& hash:observation.inputSha256){
                if(hash.size()!=64 || hash.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos){e="Invalid facies evidence input SHA-256";return false;}
                fingerprints.append(q(hash).toLower());
            }
            data["inputs"]=fingerprints;
            if(!insertWellObject({wid,sourceId,"facies_evidence",q(observation.evidenceType),json(data)}))return false;
        }
        for(const auto& trajectory:well.wellbore.trajectories){
            QJsonArray points;
            for(const auto& p:trajectory.surveyPoints) {
                QJsonObject point{{"md",QJsonValue::fromVariant(number(p.measuredDepth))},
                                  {"inclination",QJsonValue::fromVariant(number(p.inclinationDegrees))},
                                  {"azimuth",QJsonValue::fromVariant(number(p.azimuthDegrees))}};
                if(std::isfinite(p.verticalDepth))point["verticalDepth"]=p.verticalDepth;
                if(std::isfinite(p.eastOffset))point["eastOffset"]=p.eastOffset;
                if(std::isfinite(p.northOffset))point["northOffset"]=p.northOffset;
                if(std::isfinite(p.projectedX))point["projectedX"]=p.projectedX;
                if(std::isfinite(p.projectedY))point["projectedY"]=p.projectedY;
                if(std::isfinite(p.elevation))point["elevation"]=p.elevation;
                if(!p.horizontalBranch.empty())point["horizontalBranch"]=q(p.horizontalBranch);
                points.append(point);
            }
            if(!insertWellObject({wid,sourceId,"trajectories",q(trajectory.surveyName),
                json(QJsonObject{{"azimuthReference",q(trajectory.azimuthReference)},{"points",points}})}))return false;
        }
        for(const auto& td:well.timeDepthRelations){if(!insertWellObject({wid,sourceId,"time_depth",q(td.relationName),json(timeDepthJson(td))}))return false;}
        for(const auto& mt:well.wellbore.markerTracks){QJsonArray points;for(auto& p:mt.markers)points.append(QJsonObject{{"id",p.markerId},{"name",q(p.markerName)},{"depth",QJsonValue::fromVariant(number(p.depthValue))},{"tvd",QJsonValue::fromVariant(number(p.tvd))},{"tvdss",QJsonValue::fromVariant(number(p.tvdss))},{"row",p.sourceRow}});if(!insertWellObject({wid,sourceId,"markers",q(mt.trackName),json(QJsonObject{{"depth",depthJson(mt.depthInfo)},{"points",points}})}))return false;}
        for(const auto& ct:well.wellbore.corePhotoTracks){QJsonArray images;for(auto& p:ct.photos)images.append(QJsonObject{{"path",q(p.imagePath)},{"top",QJsonValue::fromVariant(number(p.topDepth))},{"bottom",QJsonValue::fromVariant(number(p.bottomDepth))},{"description",q(p.description)}});if(!insertWellObject({wid,sourceId,"core_photos",q(ct.trackName),json(images)}))return false;}
        for(const auto& a:well.attachments)if(!insertWellObject({wid,sourceId,"attachments",q(a.attachmentName),json(QJsonObject{{"path",q(a.filePath)},{"type",q(a.attachmentType)},{"targetType",q(a.targetType)},{"targetId",a.targetId}})}))return false;
    }
    for(const auto& v:file.volumes){QJsonObject g{{"traceCount",double(v.geometry.traceCount)},{"inlineMin",v.geometry.inlineMin},{"inlineMax",v.geometry.inlineMax},{"crosslineMin",v.geometry.crosslineMin},{"crosslineMax",v.geometry.crosslineMax},{"crs",q(v.geometry.coordinateSystem)},{"unit",q(v.geometry.coordinateUnit)}};QJsonObject sampling{{"sampleCount",v.sampling.sampleCount},{"firstTime",QJsonValue::fromVariant(number(v.sampling.firstTime))},{"sampleInterval",QJsonValue::fromVariant(number(v.sampling.sampleInterval))},{"timeUnit",q(v.sampling.timeUnit)},{"timeType",q(v.sampling.timeType)},{"timeReference",q(v.sampling.timeReference)}};
        if(!exec("INSERT INTO volumes(source_id,name,path,format,amplitude_unit,geometry,sampling) VALUES(?,?,?,?,?,?,?)",{sourceId,q(v.volumeName),q(v.dataFile),q(v.fileFormat),q(v.amplitudeUnit),json(g),json(sampling)},e))return false;}
    for(const auto& td:file.unassignedTimeDepth){if(!exec("INSERT INTO well_objects(well_id,source_id,kind,name,payload) VALUES(NULL,?,?,?,?)",{sourceId,"time_depth",q(td.relationName),json(timeDepthJson(td))},e))return false;}
    for(const auto& h:file.horizons){long long hid;if(!insert("INSERT INTO horizons(source_id,name,volume_id,crs,unit,time_unit,time_type,time_reference) VALUES(?,?,?,?,?,?,?,?)",{sourceId,q(h.horizonName),h.parentVolumeId?QVariant(h.parentVolumeId):QVariant(),q(h.coordinateSystem),q(h.coordinateUnit),q(h.timeUnit),q(h.timeType),q(h.timeReference)},hid))return false;
        const QString statement="INSERT INTO horizon_points(horizon_id,seq,inline_no,crossline_no,x,y,z)";
        QVector<QVariantList> columns(7);int seq=0;
        for(const auto& p:h.points){int c=0;columns[c++]<<hid;columns[c++]<<seq++;columns[c++]<<p.inlineNumber;columns[c++]<<p.crosslineNumber;columns[c++]<<number(p.x);columns[c++]<<number(p.y);columns[c++]<<number(p.zTime);}
        if(!insertRows(statement,columns))return false;
    }
    for(const auto& m:file.maps){QJsonArray strata;for(auto& stratum:m.stratigraphicNames)strata.append(q(stratum));if(!exec("INSERT INTO maps(source_id,name,type,area,strata,image_path,source_file,source_location,crs,geo_status,geo_file,description) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",{sourceId,q(m.mapName),q(m.mapType),q(m.areaName),json(strata),q(m.imagePath),q(m.sourceFile),q(m.sourceLocation),q(m.coordinateSystem),m.georeferenceStatus,q(m.georeferenceFile),q(m.description)},e))return false;}
    for(const auto& t:file.sourceTables){
        long long tid;if(!insert("INSERT INTO source_tables(source_id,name,rows,columns) VALUES(?,?,?,?)",{sourceId,q(t.sheetName),t.rowCount,t.columnCount},tid))return false;
        const QString statement="INSERT INTO source_cells(table_id,row_num,col_num,text)";
        QVector<QVariantList> columns(4);
        for(const auto& cell:t.cells){int c=0;columns[c++]<<tid;columns[c++]<<cell.row;columns[c++]<<cell.column;columns[c++]<<q(cell.text);}
        if(!insertRows(statement,columns))return false;
    }
    return saveSeismicInterpretations(sourceId,file.seismicInterpretations,cancelled,e)
        && saveParsedCoordinateSystems(sourceId,file,e);
}
}
