#include "vdb_project_store.h"
#include <QJsonDocument>
#include <QRegularExpression>

namespace paleo::data::detail {
namespace {
constexpr auto schemaVersion = "1";
bool ensurePublicationEvidence(const ProjectStore& st,std::string& error) {
    // Older projects have only member sequence numbers. Never backfill a proof
    // for a historical transaction whose callbacks cannot be observed.
    return st.exec("CREATE TABLE IF NOT EXISTS vdb_exchange_publication_journal("
        "revision INTEGER PRIMARY KEY REFERENCES vdb_geo_revision(id),generation TEXT NOT NULL,"
        "sequence INTEGER NOT NULL,clean INTEGER NOT NULL CHECK(clean IN(0,1)),"
        "stable_crs INTEGER NOT NULL CHECK(stable_crs IN(0,1)),lease_renewals INTEGER NOT NULL CHECK(lease_renewals>=0),"
        "UNIQUE(generation,sequence))",
        {},error);
}
bool projectCoordinates(const ProjectStore& st,QStringList& result,std::string& error) {
    QSqlQuery row;
    if(!st.exec("SELECT coalesce((SELECT value FROM ds_meta WHERE key='project_crs'),''),"
                "coalesce((SELECT value FROM ds_meta WHERE key='project_crs_unit'),'')",{},error,&row)
       || !row.next())return false;
    result={row.value(0).toString(),row.value(1).toString()};
    return true;
}
bool available(const ProjectStore& st, QString& version, std::string& error) {
    QSqlQuery q;
    if (!st.exec("SELECT value FROM ds_meta WHERE key='vdb_exchange_schema'",{},error,&q)) return false;
    version = q.next() ? q.value(0).toString() : QString();
    return true;
}
bool decodeModel(const QString& text, VdbCodecProfile& m) {
    QJsonParseError e;
    const auto doc=QJsonDocument::fromJson(text.toUtf8(),&e);
    if(e.error!=QJsonParseError::NoError || !doc.isObject()) return false;
    const auto j=doc.object();
    const auto layout=j["layout"].toInt(-1);
    const auto rows=j["rows"].toInteger(-1), bytes=j["bytes"].toInteger(-1);
    if(layout<0 || layout>int(VdbJsonLayout::NamedRecordArray) || rows<=0 || bytes<=0) return false;
    m={}; m.typeCode=s(j["code"].toString()); m.layout=VdbJsonLayout(layout);
    m.arrayMember=s(j["member"].toString()); m.layoutEvidence=s(j["evidence"].toString());
    m.maxRecords=size_t(rows); m.maxJsonBytes=std::uint64_t(bytes);
    const auto lasBytes=j["lasBytes"].toInteger(qint64(m.maxLasBytes));
    if(lasBytes<=0) return false;
    m.maxLasBytes=std::uint64_t(lasBytes);
    m.boundLasWellName=s(j["lasWell"].toString());
    m.datePattern=s(j["datePattern"].toString());
    m.offsetReference=s(j["offsetReference"].toString());
    m.offsetReferenceEvidence=s(j["offsetReferenceEvidence"].toString());
    for(const auto& f:j["required"].toArray()) m.requiredWireCodes.push_back(s(f.toString()));
    return true;
}
}
QString vdbModelJson(const VdbCodecProfile& m) {
    QJsonArray required;
    for(const auto& key:m.requiredWireCodes) required.append(q(key));
    QJsonObject model{{"code",q(m.typeCode)},{"layout",int(m.layout)},{"member",q(m.arrayMember)},
        {"evidence",q(m.layoutEvidence)},{"rows",qint64(m.maxRecords)},{"bytes",qint64(m.maxJsonBytes)},
        {"required",required},{"lasBytes",qint64(m.maxLasBytes)},{"lasWell",q(m.boundLasWellName)},
        {"datePattern",q(m.datePattern)}};
    if(!m.offsetReference.empty()){
        model["offsetReference"]=q(m.offsetReference);
        model["offsetReferenceEvidence"]=q(m.offsetReferenceEvidence);
    }
    return json(model);
}
QString vdbOwnersJson(const std::vector<WellboreRef>& owners) {
    QJsonArray a;
    for(const auto& owner:owners) a.append(QJsonObject{{"well",QString::number(owner.wellId)},{"bore",q(owner.key)}});
    return json(a);
}
bool vdbProjectionChanged(const ProjectStore& st,long long revision,bool& changed,std::string& error){
    // Another VDB resource may publish to the same well. Its bounded publication
    // transaction can invalidate coarse source/store views without editing this
    // member (e.g. first well header or adding independently owned samples).
    // Exempt coarse notifications only for a witnessed pure VDB publication.
    // Mixed, missing or retired evidence cannot override concrete object edits.
    if(!ensurePublicationEvidence(st,error))return false;
    QSqlQuery row;
    if(!st.exec(R"(
        SELECT 1 FROM vdb_geo_member m LEFT JOIN pds_model_state h ON h.singleton=1
        WHERE m.revision_id=? AND m.source_id IS NOT NULL AND (
            h.singleton IS NULL OR h.unmanaged<>0 OR h.generation<>m.projection_generation
            OR m.projection_sequence<=0 OR h.sequence<m.projection_sequence
            OR NOT EXISTS (SELECT 1 FROM pds_model_items birth WHERE birth.sequence=m.projection_sequence
                           AND birth.kind='vdb_revision' AND birth.object_id=m.revision_id)
            OR EXISTS (SELECT 1 FROM vdb_exchange_publication_journal birth
                       WHERE birth.revision=m.revision_id AND birth.clean=0)
            OR NOT EXISTS (SELECT 1 FROM sources s WHERE s.id=m.source_id AND s.active=1)
            OR EXISTS (
                SELECT 1 FROM pds_model_items i WHERE i.sequence>m.projection_sequence
                AND (i.source_id=m.source_id OR (i.kind='source' AND i.object_id=m.source_id) OR i.kind='store')
                -- Registering lineage alone writes no geological values. Any
                -- physical edit in the same transaction keeps its own item.
                AND (i.kind<>'store' OR coalesce(json_extract(i.metadata,'$.provenanceOnly'),0)=0)
                AND (i.kind NOT IN ('source','store') OR NOT EXISTS (
                    SELECT 1 FROM vdb_exchange_publication_journal peer
                    JOIN pds_model_items pub ON pub.sequence=peer.sequence AND pub.kind='vdb_revision'
                         AND pub.object_id=peer.revision
                    WHERE peer.clean=1 AND peer.stable_crs=1 AND peer.generation=h.generation AND peer.sequence=i.sequence
                ))
            )
        ) LIMIT 1)",{revision},error,&row))return false;
    changed=row.next(); return true;
}
bool finalizeVdbProjection(ProjectStore& st,long long revision,bool clean,std::uint64_t leaseRenewals,std::string& error) {
    QStringList before,after;
    if(!ensurePublicationEvidence(st,error) || !projectCoordinates(st,before,error)
       || !st.updateProjectCoordinateSystem(error) || !projectCoordinates(st,after,error))return false;
    QSqlQuery inserted;
    if(!st.exec("INSERT INTO vdb_exchange_publication_journal(revision,generation,sequence,clean,stable_crs,lease_renewals) "
                "SELECT ?,generation,sequence+1,?,?,? FROM pds_model_state WHERE singleton=1 AND unmanaged=0",
                {revision,int(clean),int(before==after),qlonglong(leaseRenewals)},error,&inserted))return false;
    if(inserted.numRowsAffected()==1)return true;
    error="VdbPublicationJournalUnavailable";
    return false;
}
bool vdbReadOwners(const QString& encoded,std::vector<WellboreRef>& out) {
    const auto d=QJsonDocument::fromJson(encoded.toUtf8());
    if(!d.isArray()) return false;
    out.clear();
    for(const auto& value:d.array()){
        const auto o=value.toObject();
        WellboreRef owner{o["well"].toString().toLongLong(),s(o["bore"].toString())};
        if(owner.wellId<=0 || owner.key.empty()) return false;
        out.push_back(std::move(owner));
    }
    return true;
}
bool sameVdbDeclaredCrs(const std::string& first,const std::string& second) {
    if(first==second)return true;
    // Some producers declare "EPSG:code" in the actual file for the WKT requested
    // on the wire. Accept only the root's own explicit authority, never an ID
    // attached to a nested datum, spheroid or base geographic coordinate system.
    static const QRegularExpression code(R"(^EPSG:([0-9]+)$)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression authority(
        R"rx(^(?:AUTHORITY|ID)\s*(?:\[|\()\s*"EPSG"\s*,\s*(?:"([0-9]+)"|([0-9]+))\s*(?:\]|\))$)rx",
        QRegularExpression::CaseInsensitiveOption);
    const auto left=q(first).trimmed(),right=q(second).trimmed();
    if(left==right)return true;
    const auto l=code.match(left),r=code.match(right);
    if(l.hasMatch()==r.hasMatch())return l.hasMatch() && l.captured(1)==r.captured(1);
    const auto& wkt=l.hasMatch()?right:left;
    const auto expected=l.hasMatch()?l.captured(1):r.captured(1);
    int depth=0;bool quoted=false;qsizetype start=0;
    QString declared;
    for(qsizetype i=0;i<wkt.size();++i){
        const auto ch=wkt[i];
        if(ch=='"'){quoted=!quoted;continue;}
        if(quoted)continue;
        const bool close=ch==']'||ch==')';
        if(depth==1 && (ch==','||close)){
            const auto id=authority.match(wkt.mid(start,i-start).trimmed());
            if(id.hasMatch()){
                if(!declared.isEmpty())return false;
                declared=id.captured(1).isEmpty()?id.captured(2):id.captured(1);
            }
            start=i+1;
        }
        if(ch=='['||ch=='('){if(depth++==0)start=i+1;}
        else if(close && (--depth<0 || (depth==0 && i+1!=wkt.size())))return false;
    }
    return !quoted && depth==0 && declared==expected;
}
bool checkVdbSchema(const ProjectStore& st,std::string& error) {
    QString version;
    if(!available(st,version,error)) return false;
    if(version==schemaVersion) return true;
    error=version.isEmpty()?"VdbSchemaUnavailable":"VdbSchemaUnsupported";
    return false;
}
bool ensureVdbSchema(ProjectStore& st,std::string& error) {
    if(st.readOnly || !st.db.isOpen()){error="VdbWritableProjectRequired";return false;}
    QString version;
    if(!available(st,version,error)) return false;
    if(!version.isEmpty()) return checkVdbSchema(st,error);
    Transaction tx(st,error);
    if(!tx.active) return false;
    const QStringList ddl={
        "CREATE TABLE IF NOT EXISTS vdb_exchange_binding(id TEXT PRIMARY KEY,environment TEXT NOT NULL,software TEXT NOT NULL,software_ver TEXT NOT NULL,project TEXT NOT NULL,area TEXT NOT NULL,type_id TEXT NOT NULL,evidence TEXT NOT NULL,manifest TEXT NOT NULL,down_model TEXT NOT NULL,up_model TEXT NOT NULL,down_ok INTEGER NOT NULL,up_ok INTEGER NOT NULL,catalog TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS vdb_geo_object(id INTEGER PRIMARY KEY,binding TEXT NOT NULL REFERENCES vdb_exchange_binding(id),remote_id TEXT NOT NULL,current_rev INTEGER,accepted_remote INTEGER,UNIQUE(binding,remote_id))",
        "CREATE TABLE IF NOT EXISTS vdb_geo_revision(id INTEGER PRIMARY KEY,object_id INTEGER NOT NULL REFERENCES vdb_geo_object(id),parent_id INTEGER REFERENCES vdb_geo_revision(id),origin TEXT NOT NULL,version_key TEXT NOT NULL,name TEXT NOT NULL,bo TEXT NOT NULL,bot TEXT NOT NULL,crs TEXT NOT NULL,package_id TEXT NOT NULL,scene_batch TEXT NOT NULL,remote_version TEXT NOT NULL,UNIQUE(object_id,origin,version_key))",
        "CREATE TABLE IF NOT EXISTS vdb_geo_member(revision_id INTEGER NOT NULL REFERENCES vdb_geo_revision(id),seq INTEGER NOT NULL,member TEXT NOT NULL,file_id TEXT NOT NULL,log_id TEXT NOT NULL,hash TEXT NOT NULL,path TEXT NOT NULL,bytes INTEGER NOT NULL,format INTEGER NOT NULL,owners TEXT NOT NULL,source_id INTEGER REFERENCES sources(id),row_count INTEGER NOT NULL,generated_name INTEGER NOT NULL DEFAULT 0,projection_generation TEXT NOT NULL,projection_sequence INTEGER NOT NULL,PRIMARY KEY(revision_id,seq),UNIQUE(revision_id,member))",
        "CREATE TABLE IF NOT EXISTS vdb_geo_property(revision_id INTEGER NOT NULL,member_seq INTEGER NOT NULL,row_seq INTEGER NOT NULL,wire_code TEXT NOT NULL,project_row INTEGER NOT NULL,value_json TEXT NOT NULL,PRIMARY KEY(revision_id,member_seq,row_seq,wire_code),FOREIGN KEY(revision_id,member_seq) REFERENCES vdb_geo_member(revision_id,seq)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_job(id INTEGER PRIMARY KEY,command TEXT UNIQUE NOT NULL,revision INTEGER NOT NULL REFERENCES vdb_geo_revision(id),target TEXT NOT NULL,stage INTEGER NOT NULL,owner TEXT,generation INTEGER NOT NULL DEFAULT 0,lease_end INTEGER NOT NULL DEFAULT 0,log_id TEXT,evidence TEXT,error TEXT)",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_send_file(job INTEGER NOT NULL REFERENCES vdb_exchange_job(id),seq INTEGER NOT NULL,name TEXT NOT NULL,path TEXT NOT NULL,hash TEXT NOT NULL,bytes INTEGER NOT NULL,file_id TEXT,PRIMARY KEY(job,seq)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_scan(id TEXT PRIMARY KEY,binding TEXT NOT NULL REFERENCES vdb_exchange_binding(id),scope TEXT NOT NULL,page INTEGER NOT NULL,done INTEGER NOT NULL DEFAULT 0)",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_inbox(id INTEGER PRIMARY KEY,scan_id TEXT NOT NULL REFERENCES vdb_exchange_scan(id),binding TEXT NOT NULL,resource TEXT NOT NULL,name TEXT NOT NULL,type_id TEXT NOT NULL,bo TEXT NOT NULL,bot TEXT NOT NULL,crs TEXT NOT NULL,format TEXT NOT NULL,package_id TEXT NOT NULL,stage TEXT NOT NULL,log_id TEXT,file_id TEXT,local_path TEXT,sha TEXT,revision INTEGER REFERENCES vdb_geo_revision(id),error TEXT,owner TEXT,generation INTEGER NOT NULL DEFAULT 0,lease_end INTEGER NOT NULL DEFAULT 0,disposition TEXT,attempts INTEGER NOT NULL DEFAULT 0,next_attempt INTEGER NOT NULL DEFAULT 0,UNIQUE(scan_id,resource,type_id))",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_receive_review(id INTEGER PRIMARY KEY,task INTEGER NOT NULL REFERENCES vdb_exchange_inbox(id),generation INTEGER NOT NULL,diagnostic TEXT NOT NULL,evidence TEXT NOT NULL,log_id TEXT NOT NULL,resume_stage TEXT NOT NULL,reviewed_at INTEGER NOT NULL DEFAULT(unixepoch()))",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_part_task(job INTEGER NOT NULL,seq INTEGER NOT NULL,file_id TEXT NOT NULL,part_bytes INTEGER NOT NULL,contract TEXT NOT NULL,PRIMARY KEY(job,seq),FOREIGN KEY(job,seq) REFERENCES vdb_exchange_send_file(job,seq)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_batch_log(batch TEXT NOT NULL,log_id TEXT NOT NULL,PRIMARY KEY(batch,log_id)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_batch_member(batch TEXT NOT NULL,job INTEGER UNIQUE NOT NULL REFERENCES vdb_exchange_job(id),PRIMARY KEY(batch,job)) WITHOUT ROWID",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_review(revision INTEGER PRIMARY KEY REFERENCES vdb_geo_revision(id),baseline INTEGER REFERENCES vdb_geo_revision(id),stage TEXT NOT NULL,evidence TEXT)",
        "CREATE TABLE IF NOT EXISTS vdb_exchange_owned_asset(path TEXT PRIMARY KEY,identity TEXT NOT NULL,bytes INTEGER NOT NULL,created INTEGER NOT NULL)",
        "CREATE INDEX IF NOT EXISTS vdb_geo_member_asset ON vdb_geo_member(path)",
        "CREATE INDEX IF NOT EXISTS vdb_exchange_frozen_asset ON vdb_exchange_send_file(path)",
        "CREATE INDEX IF NOT EXISTS vdb_exchange_received_asset ON vdb_exchange_inbox(local_path)",
        "CREATE INDEX IF NOT EXISTS vdb_exchange_collect_after ON vdb_exchange_owned_asset(created,path)",
        "INSERT OR IGNORE INTO ds_meta(key,value) VALUES('vdb_exchange_schema','1')"};
    for(const auto& sql:ddl) if(!st.exec(sql,{},error)) return false;
    return tx.commit(error);
}
bool loadVdbBinding(const ProjectStore& st,const std::string& id,VdbBinding& out,std::string& error) {
    out={}; QSqlQuery row;
    if(!checkVdbSchema(st,error) || !st.exec("SELECT environment,software,software_ver,project,area,type_id,evidence,manifest,down_model,up_model,down_ok,up_ok,catalog FROM vdb_exchange_binding WHERE id=?",{q(id)},error,&row)) return false;
    if(!row.next()){error="VdbBindingNotFound";return false;}
    if(s(row.value(12).toString())!=VdbFieldCatalogVersion){error="VdbCatalogVersionMismatch";return false;}
    VdbBinding b; b.id=id; b.environment=s(row.value(0).toString()); b.software=s(row.value(1).toString());
    b.softwareVersion=s(row.value(2).toString()); b.projectId=s(row.value(3).toString()); b.workArea=s(row.value(4).toString());
    b.typeId=s(row.value(5).toString()); b.registrationReference=s(row.value(6).toString()); b.memberManifestReference=s(row.value(7).toString());
    if(!decodeModel(row.value(8).toString(),b.downloadModel) || !decodeModel(row.value(9).toString(),b.uploadModel)){
        error="VdbStoredModelInvalid";return false;
    }
    b.downloadEnabled=row.value(10).toBool(); b.uploadEnabled=row.value(11).toBool();
    out=std::move(b); return true;
}
}
