#include "vdb_survey_reference.h"
#include "parsers/vdb_projection.h"
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <map>
#include <optional>

namespace paleo::data::detail {
namespace {
using Names=std::pair<QString,QString>;
QString stringToken(const QString& raw) {
    const auto array=QJsonDocument::fromJson(("["+raw+"]").toUtf8()).array();
    return array.size()==1?array.first().toString():QString();
}
QString label(const VdbRecord& row,std::string_view key) {
    for (const auto& field:row.properties)
        if (field.wireCode==key) return stringToken(q(field.valueJson));
    return {};
}

bool metricEastNorth(const QString& crs) {
    // Standard projected E/N metre frames used by the registered site models.
    static const QRegularExpression epsg(R"(^EPSG:(326|327)(0[1-9]|[1-5][0-9]|60)$)",
                                        QRegularExpression::CaseInsensitiveOption);
    if (crs.compare("EPSG:3857",Qt::CaseInsensitive)==0 || epsg.match(crs).hasMatch()) return true;
    if (!crs.startsWith("PROJCS[",Qt::CaseInsensitive) && !crs.startsWith("PROJCRS[",Qt::CaseInsensitive)) return false;
    // Inspect only root-level clauses. A base geographic CRS may have its own
    // axes and angular unit. Ambiguous WKT is preserved without conversion.
    static const QRegularExpression axis(R"rx(^AXIS\s*\[\s*"[^"]+"\s*,\s*(EAST|NORTH)\b)rx",QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression metre(R"rx(^(?:LENGTHUNIT|UNIT)\s*\[\s*"(?:metre|meter|m)"\s*,\s*1(?:\.0+)?\s*[,\]])rx",QRegularExpression::CaseInsensitiveOption);
    int level=0;bool quoted=false,metric=false;qsizetype start=0;QStringList axes;
    for (qsizetype i=0;i<crs.size();++i) {
        const auto c=crs[i];
        if (c=='"') {quoted=!quoted;continue;}
        if (quoted) continue;
        if(level==1 && (c==','||c==']')) {
            const auto clause=crs.mid(start,i-start).trimmed();
            if(clause.startsWith("AXIS",Qt::CaseInsensitive)){
                // A local axis unit can override a root unit in WKT2. Leave
                // such declarations for the registered projection adapter.
                if(clause.contains("UNIT",Qt::CaseInsensitive))return false;
                axes.append(axis.match(clause).captured(1).toUpper());
            }
            if(metre.match(clause).hasMatch()) metric=true;
            start=i+1;
        }
        if(c=='[' && level++==0)start=i+1;
        if(c==']' && (--level<0 || (!level && i+1!=crs.size())))return false;
    }
    return !level && !quoted && metric && axes==QStringList{"EAST","NORTH"};
}

struct Head {
    long long revision;
    int member;
    long long row;
    QString x,y;
};

bool lookupHead(ProjectStore& st,const VdbResourceInput& input,const WellboreRef& bore,const Names& names,
                std::optional<Head>& result,std::string& error) {
    QSqlQuery rows;
    if(!st.exec(R"(
      SELECT rev.id,m.seq,owner.member_index,rev.crs FROM vdb_geo_revision rev
      JOIN vdb_geo_object obj ON obj.current_rev=rev.id JOIN vdb_exchange_binding hb ON hb.id=obj.binding
      JOIN vdb_exchange_binding target ON target.id=? AND target.environment=hb.environment
        AND target.project=hb.project AND target.area=hb.area
      JOIN vdb_geo_member m ON m.revision_id=rev.id JOIN wellbore_published_members owner ON owner.source_id=m.source_id
      WHERE json_extract(hb.down_model,'$.code')='VDB_1' AND owner.well_id=? AND owner.bore_key=?
      ORDER BY rev.id DESC,m.seq,owner.member_index)",{q(input.bindingId),bore.wellId,q(bore.key)},error,&rows))return false;
    int matches=0;
    while(rows.next()) {
        const auto crs=s(rows.value(3).toString());
        if(crs.empty() || !sameVdbDeclaredCrs(input.crs,crs))continue;
        Head head{rows.value(0).toLongLong(),rows.value(1).toInt(),rows.value(2).toLongLong(),{},{}};
        bool changed=false;
        if(!vdbProjectionChanged(st,head.revision,changed,error))return false;
        if(changed)continue;
        QSqlQuery props;
        if(!st.exec("SELECT wire_code,value_json FROM vdb_geo_property WHERE revision_id=? AND member_seq=? AND row_seq=?",
           {head.revision,head.member,head.row},error,&props))return false;
        QMap<QString,QString> values;
        while(props.next())values.insert(props.value(0).toString(),props.value(1).toString());
        const auto declared=stringToken(values.value("Horizontal_coordinate_system"));
        const auto unit=stringToken(values.value("Coord_Units")).trimmed().toLower();
        if(names!=Names{stringToken(values.value("Well_Name")),stringToken(values.value("Wellbore_Name"))} ||
           (unit!="m" && unit!="metre" && unit!="meter" && unit!="米") ||
           !sameVdbDeclaredCrs(s(declared),input.crs) || !metricEastNorth(declared) || !metricEastNorth(q(input.crs)))continue;
        head.x=values.value("X");head.y=values.value("Y");
        if(head.x.isEmpty() || head.x=="null" || head.y.isEmpty() || head.y=="null")continue;
        ++matches;
        result=head;
    }
    if(matches>1)result.reset(); // Multiple current header resources do not uniquely identify an observation.
    return true;
}
}

void rebuildVdbSurveyProjection(VdbDecodedFile& file,const CancelCheck& cancelled) {
    file.model.wells.clear();
    projectVdbRecords(*vdbDatasetByCode("VDB_4"),file,cancelled);
}

bool resolveVdbSurveyCoordinates(ProjectStore& st,const VdbResourceInput& input,const VdbFileInput& member,
                                 VdbDecodedFile& file,long long revision,int memberIndex,
                                 bool& derived,std::string& error,const CancelCheck& cancelled) {
    if(input.crs.empty() || file.records.empty())return true;
    QSqlQuery schema;
    if(!st.exec("SELECT 1 FROM sqlite_master WHERE type='table' AND name='wellbore_published_members'",{},error,&schema))return false;
    if(!schema.next())return true; // New or older projects without a published bound wellhead.
    schema.finish();
    std::map<Names,std::optional<Head>> heads;
    for(size_t i=0;i<file.model.wells.size();++i){
        const auto& well=file.model.wells[i];
        const Names names{q(well.wellInfo.wellName),q(well.wellbore.wellboreName)};
        if(!lookupHead(st,input,member.owners.at(i),names,heads[names],error))return false;
    }
    try {
        bool used=false;
        for(size_t i=0;i<file.records.size();++i){
            if(cancelled && cancelled()){error="VdbCancelled";return false;}
            auto& row=file.records[i];
            const auto& head=heads.at({label(row,"Well_Name"),label(row,"Wellbore_Name")});
            if(!head)continue;
            const auto x=applyVdbSurveyAxis(row,"DX","Coord_X",s(head->x));
            const auto y=applyVdbSurveyAxis(row,"DY","Coord_Y",s(head->y));
            if(x==SurveyAxisResult::NoOffset && y==SurveyAxisResult::NoOffset)continue;
            derived=derived || x==SurveyAxisResult::Derived || y==SurveyAxisResult::Derived;
            if(!used && !st.exec("CREATE TABLE IF NOT EXISTS vdb_geo_survey_origin("
                "revision INTEGER NOT NULL REFERENCES vdb_geo_revision(id),member INTEGER NOT NULL,row_seq INTEGER NOT NULL,"
                "head_revision INTEGER NOT NULL REFERENCES vdb_geo_revision(id),head_member INTEGER NOT NULL,head_row INTEGER NOT NULL,"
                "PRIMARY KEY(revision,member,row_seq)) WITHOUT ROWID",{},error))return false;
            used=true;
            if(!st.exec("INSERT INTO vdb_geo_survey_origin VALUES(?,?,?,?,?,?)",
                {revision,memberIndex,qlonglong(i),head->revision,head->member,head->row},error))return false;
        }
        if(used)rebuildVdbSurveyProjection(file,cancelled);
        return true;
    } catch(const std::exception& e){error=e.what();return false;}
}
}
