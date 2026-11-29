#include "seismic_interpretation_store.h"
#include <QSqlError>

namespace paleo::data::detail {
bool hasSeismicInterpretations(const ProjectStore& store, bool& present, std::string& error) {
    QSqlQuery version;
    if (!store.exec("SELECT value FROM ds_meta WHERE key='seismic_interpretation_schema'",{},error,&version)) return false;
    present=version.next();
    if (present && version.value(0).toString()!="1") { error="Unsupported seismic interpretation schema"; return false; }
    return true;
}
bool ProjectStore::saveSeismicInterpretations(long long sourceId, const std::vector<SeismicInterpretation>& values,
                                             const CancelCheck& cancelled, std::string& error) {
    if (values.empty()) return true;
    bool present=false;
    if (!hasSeismicInterpretations(*this,present,error)) return false;
    if (!present) {
        const QStringList statements{
            "CREATE TABLE seismic_interpretations(id INTEGER PRIMARY KEY AUTOINCREMENT,source_id INTEGER NOT NULL REFERENCES sources(id),"
            "kind INTEGER NOT NULL CHECK(kind IN (0,1,2)),dimension INTEGER NOT NULL CHECK(dimension IN (0,1,2)),"
            "domain INTEGER NOT NULL CHECK(domain IN (0,1,2)),name TEXT,survey TEXT,crs TEXT,xy_unit TEXT,z_unit TEXT,z_reference TEXT,"
            "point_count INTEGER NOT NULL)",
            "CREATE INDEX seismic_interpretations_source ON seismic_interpretations(source_id,id)",
            "CREATE TABLE seismic_interpretation_points(parent_id INTEGER NOT NULL REFERENCES seismic_interpretations(id) "
            "ON DELETE CASCADE,seq INTEGER NOT NULL,line TEXT,cdp TEXT,inline_label TEXT,crossline_label TEXT,stick TEXT,"
            "x REAL,y REAL,longitude REAL,latitude REAL,z_time REAL,z_depth REAL,PRIMARY KEY(parent_id,seq)) WITHOUT ROWID",
            "INSERT INTO ds_meta VALUES('seismic_interpretation_schema','1')"
        };
        for (const auto& statement:statements) if (!exec(statement,{},error)) return false;
    }
    QSqlQuery point(db);
    if (!point.prepare("INSERT INTO seismic_interpretation_points VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)")) {
        error=s(point.lastError().text());return false;
    }
    for(const auto& item:values){
        if(cancelled && cancelled()){error="cancelled";return false;}
        QSqlQuery added;
        if(!exec("INSERT INTO seismic_interpretations(source_id,kind,dimension,domain,name,survey,crs,xy_unit,z_unit,z_reference,point_count) "
                 "VALUES(?,?,?,?,?,?,?,?,?,?,?)",{sourceId,int(item.kind),int(item.dimension),int(item.domain),
                 q(item.name),q(item.surveyName),q(item.coordinateSystem),q(item.coordinateUnit),q(item.verticalUnit),
                 q(item.verticalReference),qlonglong(item.points.size())},error,&added))return false;
        const auto id=added.lastInsertId().toLongLong();
        for(size_t i=0;i<item.points.size();++i){
            if((i%256)==0 && cancelled && cancelled()){error="cancelled";return false;}
            const auto& p=item.points[i];
            if((item.domain!=SeismicVerticalDomain::Time && std::isfinite(p.zTime))
                || (item.domain!=SeismicVerticalDomain::Depth && std::isfinite(p.zDepth))){
                error="Seismic pick vertical domain mismatch";return false;
            }
            if((item.dimension==SeismicDimension::Line2D && (!p.inlineLabel.empty() || !p.crosslineLabel.empty()))
                || (item.dimension==SeismicDimension::Survey3D && (!p.lineName.empty() || !p.cdp.empty()))){
                error="Seismic pick dimension mismatch";return false;
            }
            const QVariantList fields{id,qlonglong(i),q(p.lineName),q(p.cdp),q(p.inlineLabel),q(p.crosslineLabel),q(p.stickLabel),
                                      number(p.x),number(p.y),number(p.longitude),number(p.latitude),number(p.zTime),number(p.zDepth)};
            for(qsizetype k=0;k<fields.size();++k)point.bindValue(int(k),fields[k]);
            if(!point.exec()){error=s(point.lastError().text());return false;}
        }
    }
    return true;
}
}
