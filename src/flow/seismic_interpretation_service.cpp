#include "store/seismic_interpretation_store.h"
#include <QSqlError>

namespace paleo::data {
using namespace detail;
bool DataService::listSourceSeismicInterpretations(long long sourceId, long long afterId, int limit,
    std::vector<SeismicInterpretationInfo>& result, std::string& error) const {
    error.clear();result.clear();
    if(sourceId<=0 || afterId<0 || limit<1 || limit>512){error="Invalid seismic interpretation page";return false;}
    bool present=false;
    auto& store=impl_->store;
    if(!hasSeismicInterpretations(store,present,error))return false;
    if(!present)return true;
    QSqlQuery row;
    if(!store.exec("SELECT id,kind,dimension,domain,name,survey,crs,xy_unit,z_unit,z_reference,point_count "
                   "FROM seismic_interpretations WHERE source_id=? AND id>? ORDER BY id LIMIT ?",
                   {sourceId,afterId,limit},error,&row))return false;
    while(row.next()){
        SeismicInterpretationInfo item;
        item.id=row.value(0).toLongLong();item.sourceId=sourceId;item.pointCount=row.value(10).toLongLong();
        auto& d=item.description;
        d.kind=SeismicInterpretationKind(row.value(1).toInt());
        d.dimension=SeismicDimension(row.value(2).toInt());
        d.domain=SeismicVerticalDomain(row.value(3).toInt());
        d.name=s(row.value(4).toString());d.surveyName=s(row.value(5).toString());
        d.coordinateSystem=s(row.value(6).toString());d.coordinateUnit=s(row.value(7).toString());
        d.verticalUnit=s(row.value(8).toString());d.verticalReference=s(row.value(9).toString());
        result.push_back(std::move(item));
    }
    if(row.lastError().isValid()){result.clear();error=s(row.lastError().text());return false;}
    return true;
}
bool DataService::readSeismicInterpretationPoints(long long id,long long offset,int limit,
    std::vector<SeismicInterpretationPoint>& result,std::string& error) const {
    error.clear();result.clear();
    if(id<=0 || offset<0 || limit<1 || limit>5000){error="Invalid seismic point window";return false;}
    bool present=false;
    auto& store=impl_->store;
    if(!hasSeismicInterpretations(store,present,error))return false;
    if(!present){error="Unknown seismic interpretation";return false;}
    QSqlQuery row;
    if(!store.exec("SELECT 1 FROM seismic_interpretations WHERE id=?",{id},error,&row))return false;
    if(!row.next()){error="Unknown seismic interpretation";return false;}
    row.finish();
    if(!store.exec("SELECT line,cdp,inline_label,crossline_label,stick,x,y,longitude,latitude,z_time,z_depth "
                   "FROM seismic_interpretation_points WHERE parent_id=? AND seq>=? ORDER BY seq LIMIT ?",
                   {id,offset,limit},error,&row))return false;
    while(row.next())result.push_back({s(row.value(0).toString()),s(row.value(1).toString()),s(row.value(2).toString()),
        s(row.value(3).toString()),s(row.value(4).toString()),value(row.value(5)),value(row.value(6)),value(row.value(7)),
        value(row.value(8)),value(row.value(9)),value(row.value(10))});
    if(row.lastError().isValid()){result.clear();error=s(row.lastError().text());return false;}
    return true;
}
}
