#pragma once
#include "paleo_data/service.h"
#include "paleo_data/vdb_project.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace group_checks {
using namespace paleo::data;
inline void check(bool ok,const std::string& detail){if(!ok)throw std::runtime_error(detail);}
inline QString text(const QJsonObject& o,const char* key){return o.value(key).toVariant().toString();}
inline std::string str(const QJsonObject& o,const char* key){return text(o,key).toStdString();}
inline bool same(double got,const QJsonValue& expected){
    return expected.isDouble()?got==expected.toDouble():std::isnan(got);
}
inline QJsonValue token(const std::string& json){
    QJsonParseError error;const auto wrap=QJsonDocument::fromJson("["+QByteArray::fromStdString(json)+"]",&error).array();
    check(error.error==QJsonParseError::NoError && wrap.size()==1,"Broken stored property token");return wrap[0];
}
inline long long ownedObject(DataService& db,const WellboreRef& owner,long long source,WellboreObjectKind kind){
    std::vector<WellboreObjectRef> all;std::string error;
    check(db.listWellboreObjects(owner,kind,0,128,all,error),error);
    std::erase_if(all,[&](const auto& v){return v.sourceId!=source;});
    check(all.size()==1,"Wrong number of native objects for the bound source and wellbore");return all.front().id;
}
inline QJsonObject interpretation(DataService& db,const std::string& code,long long source,const QJsonArray& rows,const std::vector<VdbRecord>& records){
    std::vector<SeismicInterpretationInfo> all;std::string error;
    check(db.listSourceSeismicInterpretations(source,0,16,all,error),error);
    check(all.size()==1 && all.front().pointCount==rows.size(),"Interpretation object/point count mismatch");
    const auto& meta=all.front().description;
    const bool boundary=code=="VDB_308",depth=code=="VDB_314",line=code=="VDB_303"||code=="VDB_315";
    const bool fault=code=="VDB_301"||code=="VDB_303";
    const auto first=rows.first().toObject();
    check(meta.kind==(boundary?SeismicInterpretationKind::FaultBoundary:fault?SeismicInterpretationKind::Fault:SeismicInterpretationKind::Horizon)
        && meta.dimension==(boundary?SeismicDimension::Unknown:line?SeismicDimension::Line2D:SeismicDimension::Survey3D)
        && meta.domain==(boundary?SeismicVerticalDomain::Unknown:depth?SeismicVerticalDomain::Depth:SeismicVerticalDomain::Time)
        && meta.name==str(first,fault||boundary?"Fault_Name":"Strata_Name") && meta.surveyName==str(first,"Survey_Name"),"Scientific interpretation identity or domain mismatch");
    std::vector<SeismicInterpretationPoint> points;
    check(db.readSeismicInterpretationPoints(all.front().id,0,128,points,error),error);
    check(points.size()==size_t(rows.size()),"Interpretation point page truncated");
    for(int i=0;i<rows.size();++i){
        const auto row=rows[i].toObject();const auto& p=points.at(i);
        check(same(p.x,row["X"])&&same(p.y,row["Y"])&&same(p.longitude,row["Longitude"])&&same(p.latitude,row["Latitude"]),"Coordinate axis/value changed");
        check(std::isnan(p.zDepth) && ((boundary||depth)?std::isnan(p.zTime):same(p.zTime,row["Z"])),"Unknown/conflicting Z materialized in wrong vertical domain");
        // A numeric source label keeps its original spelling (e.g. 1.0).
        // JSON manifest parsing normalizes that token, whereas quoted labels
        // including leading zeroes must still compare byte-for-byte.
        if(row["Index"].isDouble()){
            const auto& values=records.at(i).properties;
            const auto found=std::find_if(values.begin(),values.end(),[](const auto& prop){return prop.wireCode=="Index";});
            check(found!=values.end()&&p.stickLabel==found->valueJson&&token(p.stickLabel)==row["Index"],"Numeric stick identity changed");
        }
        else check(p.stickLabel==str(row,"Index"),"Stick identity changed");
        if(line)check(p.lineName==str(row,"Line_Name")&&p.cdp==str(row,"Trace"),"2D line/CDP label changed");
        if(!line&&!boundary)check(p.inlineLabel==str(row,"Inline")&&p.crosslineLabel==str(row,"Crossline"),"3D grid label changed");
    }
    return {{"name",QString::fromStdString(meta.name)},{"domain",boundary?"unknown":depth?"depth-unresolved-Z":"time"},
        {"dimension",boundary?"unknown":line?"2D":"3D"},{"pointCount",qsizetype(points.size())},{"firstX",points.front().x},
        {"firstZTime",points.front().zTime},{"sourceZ",first["Z"]},{"firstInline",QString::fromStdString(points.front().inlineLabel)},
        {"firstTrace",QString::fromStdString(points.front().cdp)},{"firstStick",QString::fromStdString(points.front().stickLabel)}};
}
inline QJsonObject verify(DataService& db,const QJsonObject& g,const VdbRevisionMember& m,const std::vector<WellboreRef>& owners,
                          const std::vector<VdbRecord>& records){
    const auto code=str(g,"typeCode");const auto rows=g["rows"].toArray();
    check(m.sourceId>0 && m.bytes>0 && m.owners.size()==owners.size(),"Invalid published member");
    for(size_t i=0;i<owners.size();++i)check(m.owners[i].wellId==owners[i].wellId && m.owners[i].key==owners[i].key,"Wellbore attribution changed");
    std::string error;
    if(code=="VDB_2067"){
        std::vector<DataEntry> volumes;check(db.listData("volumes",0,volumes,error),error);
        std::erase_if(volumes,[&](const auto& v){return v.sourceId!=m.sourceId;});
        check(volumes.size()==1,"SEG-Y volume missing");SeismicVolume volume;check(db.readVolume(volumes[0].id,volume,error),error);
        check(volume.geometry.traceCount==4 && volume.sampling.sampleCount==4 && volume.traces.empty(),"SEG-Y volume geometry");
        for(int i=0;i<4;++i){SeismicTraceResult trace;check(db.readSeismicTrace(volumes[0].id,i,{},trace,error),error);
            const float n=float(i+1);
            check(trace.traceNumber==i+1 && trace.inlineNumber==10+i/2 && trace.crosslineNumber==20+i%2
                && trace.x==500000+25*(i%2) && trace.y==3319000+25*(i/2) && trace.sampleInterval==2 && trace.timeUnit=="ms"
                && trace.amplitudes==std::vector<float>{-n,0,n+0.25f,n+0.5f},"Stored SEG-Y grid or samples changed");}
        return {{"traces",4},{"samplesPerTrace",4},{"sampleIntervalMs",2},{"lastAmplitude",4.5}};
    }
    if(code=="VDB_5"){
        const auto id=ownedObject(db,owners.at(0),m.sourceId,WellboreObjectKind::LogSet);LogSet raw,clean;
        check(db.readLogSet(id,false,raw,error)&&db.readLogSet(id,true,clean,error),error);
        check(raw.depthInfo.depthUnit=="FT" && raw.samplingAxis.depthValues==std::vector<double>{-1,0,1}
            && raw.logCurves.at(0).sampleValues==std::vector<double>{-999.25,-999,45.5}
            && std::isnan(clean.logCurves.at(0).sampleValues.at(0)) && clean.logCurves.at(0).sampleValues.at(1)==-999,"LAS source null/ft/readings changed");
        return {{"wellbore",QString::fromStdString(owners.at(0).key)},{"unit","FT"},{"nullMarker",-999.25},{"validNegative",-999},{"lastGR",45.5}};
    }
    check(!rows.empty(),"No expected native source values");
    if(owners.empty())return interpretation(db,code,m.sourceId,rows,records);
    const auto row=rows.first().toObject();const auto& owner=owners.at(0);
    if(code=="VDB_1"){
        WellInfo w;check(db.readWellInfo(owner.wellId,w,error,false),error);
        check(w.wellName==str(row,"Well_Name")&&w.uwi==str(row,"UWI")&&w.wellType==str(row,"Well_Path_Type")&&w.headerDetails,"Well header identity");
        const auto& h=*w.headerDetails;
        check(same(h.longitude,row["Longitude"])&&same(h.latitude,row["Latitude"])&&same(h.projectedX,row["X"])&&same(h.projectedY,row["Y"])
            && same(h.surfaceElevation,row["Surface_Elevation"])&&same(h.kellyBushingElevation,row["KB"])&&h.spudDate==str(row,"Spud_Date")
            &&h.declaredCrs==str(row,"Horizontal_coordinate_system"),"Well header coordinates, date or reference changed");
        DepthInfo info;double md=Missing;check(db.readWellboreDepthInfo(owner,info,md,error),error);
        check(same(md,row["Drilled_MD"]),"Drilled depth belongs to wrong bore");
        return {{"uwi",QString::fromStdString(w.uwi)},{"bore",QString::fromStdString(owner.key)},{"md",md},{"longitude",h.longitude},{"kb",h.kellyBushingElevation}};
    }
    if(code=="VDB_4" || code=="VDB_16"){
        const auto id=ownedObject(db,owner,m.sourceId,WellboreObjectKind::WellObject);
        if(code=="VDB_4"){
            TrajectorySurvey v;check(db.readTrajectory(id,v,error),error);check(v.surveyPoints.size()==size_t(rows.size()),"Trajectory points");
            for(int i=0;i<rows.size();++i){const auto r=rows[i].toObject();const auto& p=v.surveyPoints[i];
                check(same(p.measuredDepth,r["MD"])&&same(p.inclinationDegrees,r["INCL"])&&same(p.azimuthDegrees,r["AZIM"])&&same(p.verticalDepth,r["TVD"])
                     &&same(p.eastOffset,r["DX"])&&same(p.northOffset,r["DY"])&&same(p.projectedX,r["Coord_X"])
                     &&same(p.projectedY,r["Coord_Y"])&&same(p.elevation,r["Z"]),"Survey axis/value mismatch");}
            const auto& p=v.surveyPoints.front();return {{"md",p.measuredDepth},{"incl",p.inclinationDegrees},{"tvd",p.verticalDepth},{"count",qsizetype(v.surveyPoints.size())}};
        }
        TimeDepthTable v;check(db.readTimeDepth(id,v,error),error);
        check(v.depthTimePairs.size()==size_t(rows.size())&&v.depthInfo.depthType=="MD"&&v.depthInfo.depthUnit=="m"&&v.positionDepthInfo.depthType=="TVDSS"
            &&v.timeUnit=="ms"&&v.timeType=="TWT"&&v.timeReference.empty()&&v.timeSign.empty(),"Time/depth metadata mismatch");
        for(int i=0;i<rows.size();++i){const auto r=rows[i].toObject();const auto& p=v.depthTimePairs[i];
            check(same(p.depthValue,r["MD"])&&same(p.timeValue,r["TWT"])&&same(p.z,r["TVDSS"])&&same(p.verticalDepth,r["TVD"]),"Time/depth point changed");}
        const auto& p=v.depthTimePairs.front();return {{"md",p.depthValue},{"twtMs",p.timeValue},{"tvdss",p.z},{"tvd",p.verticalDepth}};
    }
    if(code=="VDB_3"||code=="VDB_8"||code=="VDB_10"||code=="VDB_15"||code=="VDB_17"){
        const auto id=ownedObject(db,owner,m.sourceId,WellboreObjectKind::IntervalTrack);IntervalTrack track;std::vector<IntervalRecord> values;
        check(db.readIntervalTrackInfo(id,track,error)&&db.readIntervals(id,Missing,Missing,values,error),error);
        check(values.size()==size_t(rows.size()) && track.depthInfo.depthType=="MD","Interval count or domain mismatch");
        const auto name=code=="VDB_8"?"Layer_Name":code=="VDB_15"?"Lithology":code=="VDB_17"?"Facies_Name":"Strata_Name";
        for(const auto& entry:values){const auto& p=entry.value;check(p.sourceRow>0&&p.sourceRow<=rows.size(),"Missing interval provenance");
            const auto r=rows[p.sourceRow-1].toObject();
            check(same(p.topDepth,r[code=="VDB_3"?"MD":"Top_MD"])&&same(p.bottomDepth,r["Bottom_MD"])
                &&same(p.topTvd,r[code=="VDB_3"?"TOP_TVD":"Top_TVD"])&&same(p.bottomTvd,r["Bottom_TVD"])
                &&p.intervalName==str(r,name),"Interval name/depth mismatch");}
        const auto& p=values.front().value;return {{"track",QString::fromStdString(track.trackName)},{"name",QString::fromStdString(p.intervalName)},{"top",p.topDepth},{"bottom",p.bottomDepth}};
    }
    check(code=="VDB_6"||code=="VDB_7"||code=="VDB_11"||code=="VDB_18"||code=="VDB_2034","Unknown sample group");
    const auto id=ownedObject(db,owner,m.sourceId,WellboreObjectKind::SampleTable);
    SampleTable table;check(db.readSampleTable(id,table,error),error);check(table.samples.size()==size_t(rows.size()),"Sample count mismatch");
    QJsonObject measures;
    for(int i=0;i<rows.size();++i){
        const auto& p=table.samples[i];const auto r=rows[i].toObject();
        check(p.sampleNumber==str(r,"Sample_No") && same(p.topDepth,r[r.contains("Top_MD")?"Top_MD":"MD"])
            && same(p.bottomDepth,r[r.contains("Bottom_MD")?"Bottom_MD":"MD"]),"Sample identity or depth location mismatch");
        for(const auto& obs:p.measurements){
            const auto key=QString::fromStdString(obs.measurementName);
            check(r.contains(key),"Unknown native sample measurement "+obs.measurementName);
            if(r[key].isDouble())check(obs.numericValue==r[key].toDouble(),"Native sample number changed");
            else check(std::isnan(obs.numericValue),"Native sample was coerced to a number");
            if(r[key].isString()&&!r[key].toString().isEmpty())check(QString::fromStdString(obs.originalText)==r[key].toString(),"Sample text changed");
            else check(token(obs.originalText)==r[key],"Sample original token changed");
            if(i==0)measures.insert(key,r[key]);
        }
        const auto* dataset=vdbDatasetByCode(code);
        for(auto field=r.begin();field!=r.end();++field){
            const auto* mapped=vdbStandardFieldByCode(*dataset,field.key().toStdString());
            if(mapped&&mapped->projectRow&&field.key()!="Well_Name")
                check(std::any_of(p.measurements.begin(),p.measurements.end(),[&](const auto& v){return v.measurementName==field.key().toStdString();}),"Missing mapped sample measurement");
        }
    }
    check(!measures.isEmpty(),"Empty native measurements");
    return {{"table",QString::fromStdString(table.tableName)},{"top",table.samples[0].topDepth},{"measurements",measures}};
}
}
