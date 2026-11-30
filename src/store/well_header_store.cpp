#include "well_header_store.h"
#include <QJsonDocument>
#include <array>

namespace paleo::data::detail {
bool fitsDepthHundredths(double value) {
    return std::isfinite(value) && QString::number(value,'f',2).toDouble()==value;
}
namespace {
template<class T> struct Member {
    const char* name;
    T WellHeaderDetails::*member;
};
constexpr Member<double> numbers[]{
    {"longitude",&WellHeaderDetails::longitude}, {"latitude",&WellHeaderDetails::latitude},
    {"projectedX",&WellHeaderDetails::projectedX}, {"projectedY",&WellHeaderDetails::projectedY},
    {"surfaceElevation",&WellHeaderDetails::surfaceElevation}, {"kellyBushingElevation",&WellHeaderDetails::kellyBushingElevation},
    {"plannedVerticalDepth",&WellHeaderDetails::plannedVerticalDepth}
};
constexpr Member<std::string> texts[]{
    {"declaredCrs",&WellHeaderDetails::declaredCrs}, {"declaredCoordinateUnit",&WellHeaderDetails::declaredCoordinateUnit},
    {"geographicCrs",&WellHeaderDetails::geographicCrs}, {"geographicUnit",&WellHeaderDetails::geographicUnit},
    {"projectedCrs",&WellHeaderDetails::projectedCrs}, {"projectedUnit",&WellHeaderDetails::projectedUnit},
    {"surfaceElevationUnit",&WellHeaderDetails::surfaceElevationUnit}, {"kellyBushingUnit",&WellHeaderDetails::kellyBushingUnit},
    {"plannedVerticalDepthUnit",&WellHeaderDetails::plannedVerticalDepthUnit}, {"verticalReference",&WellHeaderDetails::verticalReference},
    {"wellCategory",&WellHeaderDetails::wellCategory}, {"spudDate",&WellHeaderDetails::spudDate},
    {"drilledDate",&WellHeaderDetails::drilledDate}, {"symbol",&WellHeaderDetails::symbol}
};
bool schema(const ProjectStore& store,bool& present,std::string& error) {
    QSqlQuery row;
    if (!store.exec("SELECT value FROM ds_meta WHERE key='well_header_schema'",{},error,&row)) return false;
    present=row.next();
    if (present && row.value(0).toString()!="1") { error="Unsupported well header schema"; return false; }
    return true;
}
bool observationTable(const ProjectStore& store,bool& present,std::string& error){
    QSqlQuery row;
    if(!store.exec("SELECT 1 FROM sqlite_schema WHERE type='table' AND name='well_header_field_sources'",{},error,&row))return false;
    present=row.next();return true;
}
bool protect(ProjectStore& store,long long id,const QString& bore,const QString& key,std::string& error){
    return store.exec("UPDATE well_header_field_sources SET protected=1 WHERE well_id=? AND bore=? AND field=? AND protected=0",
        {id,bore,key},error);
}
}
bool protectManualWellChanges(ProjectStore& store,long long id,const WellInfo& incoming,std::string& error){
    bool present=false;
    if(!observationTable(store,present,error))return false;
    if(!present)return true;
    QSqlQuery row;
    if(!store.exec("SELECT field_name,well_type,remark,total_depth FROM wells WHERE id=?",{id},error,&row)||!row.next())return false;
    const std::array<QString,3> next{q(incoming.fieldName),q(incoming.wellType),q(incoming.remark)};
    const std::array<QString,3> keys{"fieldName","wellType","remark"};
    for(size_t i=0;i<next.size();++i)
        if(row.value(int(i)).toString()!=next[i] && !protect(store,id,QStringLiteral(""),keys[i],error))return false;
    if(number(incoming.totalDrilledDepth)!=row.value(3) && !(std::isnan(incoming.totalDrilledDepth)&&row.value(3).isNull()))
        return protect(store,id,"main","drilledMD",error);
    return true;
}
bool recordHeaderObservation(ProjectStore& store,long long id,const QString& bore,const QString& field,long long sourceId,
                             const QJsonValue& old,const QJsonValue& incoming,std::string& error){
    bool installed=false;
    if(!observationTable(store,installed,error))return false;
    if(!installed && !store.exec("CREATE TABLE well_header_field_sources(well_id INTEGER NOT NULL REFERENCES wells(id) ON DELETE CASCADE,"
        "bore TEXT NOT NULL,field TEXT NOT NULL,source_id INTEGER NOT NULL REFERENCES sources(id),value TEXT NOT NULL,"
        "protected INTEGER NOT NULL,PRIMARY KEY(well_id,bore,field,source_id)) WITHOUT ROWID",{},error))return false;
    QSqlQuery history;
    const auto oldText=json(QJsonArray{old});
    if(!store.exec("SELECT max(f.value=?),max(f.protected),max(s.active) FROM well_header_field_sources f JOIN sources s ON s.id=f.source_id "
                   "WHERE f.well_id=? AND f.bore=? AND f.field=?",{oldText,id,bore,field},error,&history)||!history.next())return false;
    const bool existing=!old.isNull() && !old.isUndefined();
    const bool matched=history.value(0).toBool(),protectedField=history.value(1).toBool(),active=history.value(2).toBool();
    history.finish();
    if(incoming!=old && (protectedField || (existing && (!matched || active)))){error="Conflicting well header observation: "+s(field);return false;}
    // A previously present value which no earlier import established is local
    // baseline data, even when a new resource happens to report the same value.
    const bool protectedBaseline=existing && !matched;
    return store.exec("INSERT INTO well_header_field_sources(well_id,bore,field,source_id,value,protected) VALUES(?,?,?,?,?,?) "
        "ON CONFLICT(well_id,bore,field,source_id) DO UPDATE SET protected=max(protected,excluded.protected) WHERE value=excluded.value",
        {id,bore,field,sourceId,json(QJsonArray{incoming}),int(protectedBaseline)},error);
}
bool mergeBoundWellFields(ProjectStore& store,long long id,const WellInfo& source,bool mainBore,long long sourceId,std::string& error) {
    if(std::isinf(source.totalDrilledDepth)){error="Invalid infinite drilled depth";return false;}
    QSqlQuery row;
    if(!store.exec("SELECT field_name,well_type,remark,total_depth FROM wells WHERE id=?",{id},error,&row))return false;
    if(!row.next()){error="Unknown parent well";return false;}
    std::array<QString,3> values{row.value(0).toString(),row.value(1).toString(),row.value(2).toString()};
    auto depth=row.value(3);
    row.finish();
    bool changed=false;
    const std::array<QString,3> supplied{q(source.fieldName),q(source.wellType),q(source.remark)};
    const std::array<QString,3> keys{"fieldName","wellType","remark"};
    for(size_t i=0;i<values.size();++i){
        if(supplied[i].isEmpty())continue;
        if(!recordHeaderObservation(store,id,QStringLiteral(""),keys[i],sourceId,
            values[i].isEmpty()?QJsonValue():QJsonValue(values[i]),supplied[i],error))return false;
        if(supplied[i]==values[i])continue;
        values[i]=supplied[i];changed=true;
    }
    if(mainBore && std::isfinite(source.totalDrilledDepth)){
        const auto previousDepth=depth.isNull()?QJsonValue():QJsonValue(depth.toDouble());
        if(!recordHeaderObservation(store,id,"main","drilledMD",sourceId,previousDepth,source.totalDrilledDepth,error))return false;
        if(depth.isNull() || depth.toDouble()!=source.totalDrilledDepth){depth=source.totalDrilledDepth;changed=true;}
    }
    return !changed || store.exec("UPDATE wells SET field_name=?,well_type=?,remark=?,total_depth=? WHERE id=?",
        {values[0],values[1],values[2],depth,id},error);
}
bool wellHeaderColumn(const ProjectStore& store,QString& expression,std::string& error) {
    bool present=false;
    if (!schema(store,present,error)) return false;
    expression=present?"(SELECT payload FROM well_header_details WHERE well_id=wells.id)":"NULL";
    return true;
}
bool readWellHeader(const QVariant& payload,std::optional<WellHeaderDetails>& result,std::string& error) {
    result.reset();
    if (payload.isNull()) return true;
    const auto doc=QJsonDocument::fromJson(payload.toByteArray());
    if (!doc.isObject()) { error="Invalid stored well header"; return false; }
    const auto object=doc.object();
    WellHeaderDetails values;
    for (const auto& field:numbers) {
        const auto value=object.value(field.name);
        if (value.isUndefined()) continue;
        if (!value.isDouble()) { error="Invalid well header number: "+std::string(field.name); return false; }
        values.*field.member=value.toDouble();
    }
    for (const auto& field:texts) {
        const auto value=object.value(field.name);
        if (value.isUndefined()) continue;
        if (!value.isString()) { error="Invalid well header text: "+std::string(field.name); return false; }
        values.*field.member=s(value.toString());
    }
    result=std::move(values);
    return true;
}
bool storeWellHeader(ProjectStore& store,long long id,const std::optional<WellHeaderDetails>& details,
                     bool mergeObservations,std::string& error,long long sourceId) {
    if (!details) return true;
    QJsonObject incoming;
    for (const auto& field:numbers) {
        const double value=(*details).*field.member;
        if (std::isinf(value)) { error="Invalid infinite well header value"; return false; }
        if (std::isfinite(value)) incoming[field.name]=value;
    }
    for (const auto& field:texts) {
        const auto& value=(*details).*field.member;
        if (!value.empty()) incoming[field.name]=q(value);
    }
    bool present=false;
    if (!schema(store,present,error)) return false;
    if (!present && (!store.exec("CREATE TABLE well_header_details(well_id INTEGER PRIMARY KEY REFERENCES wells(id) "
        "ON DELETE CASCADE,payload TEXT NOT NULL)",{},error)
        || !store.exec("INSERT INTO ds_meta VALUES('well_header_schema','1')",{},error))) return false;
    QSqlQuery existing;
    if (!store.exec("SELECT payload FROM well_header_details WHERE well_id=?",{id},error,&existing)) return false;
    QJsonObject saved;
    const bool had=existing.next();
    if (had) {
        const auto doc=QJsonDocument::fromJson(existing.value(0).toByteArray());
        if (!doc.isObject()) { error="Invalid stored well header"; return false; }
        saved=doc.object();
    }
    existing.finish();
    const auto depth=incoming.value("plannedVerticalDepth");
    const auto unit=incoming.value("plannedVerticalDepthUnit");
    const auto effectiveUnit=unit.isUndefined() && mergeObservations?saved.value("plannedVerticalDepthUnit"):unit;
    const auto effectiveDepth=depth.isUndefined() && mergeObservations?saved.value("plannedVerticalDepth"):depth;
    if(effectiveUnit.toString()=="m" && effectiveDepth.isDouble()
        && (saved.value("plannedVerticalDepth")!=effectiveDepth || saved.value("plannedVerticalDepthUnit")!=effectiveUnit)
        && !fitsDepthHundredths(effectiveDepth.toDouble())){
        error="Planned vertical depth in metres exceeds the two decimal places of A01 row 23";
        return false;
    }
    auto result=mergeObservations?saved:QJsonObject{};
    for (auto it=incoming.begin();it!=incoming.end();++it) {
        if(sourceId){
            if(!recordHeaderObservation(store,id,QStringLiteral(""),it.key(),sourceId,result.value(it.key()),it.value(),error))return false;
        } else if (mergeObservations && result.contains(it.key()) && result.value(it.key())!=it.value()) {
            error="Conflicting well header observation: "+s(it.key());
            return false;
        }
        result[it.key()]=it.value();
    }
    if(!mergeObservations && had && result!=saved){
        bool tracked=false;if(!observationTable(store,tracked,error))return false;
        if(tracked){
            QStringList fields=saved.keys();
            for(const auto& key:result.keys())if(!fields.contains(key))fields.append(key);
            for(const auto& key:fields)
                if(saved.value(key)!=result.value(key) && !protect(store,id,QStringLiteral(""),key,error))return false;
        }
    }
    return (had && result==saved) || store.exec("INSERT INTO well_header_details(well_id,payload) VALUES(?,?) "
        "ON CONFLICT(well_id) DO UPDATE SET payload=excluded.payload",{id,json(result)},error);
}
}
