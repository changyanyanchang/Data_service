#include "store/vdb_project_store.h"
#include <algorithm>

namespace paleo::data {
using namespace detail;
bool VdbProject::revision(long long id,VdbRevision& out,std::string& error)const {
    out={};error.clear();auto& st=service_.impl_->store;QSqlQuery query;
    if(!checkVdbSchema(st,error)||!st.exec(
        "SELECT o.id,o.current_rev,o.binding,o.remote_id,r.name,r.bo,r.bot,r.crs,r.origin,r.package_id,r.scene_batch,r.remote_version "
        "FROM vdb_geo_revision r JOIN vdb_geo_object o ON o.id=r.object_id WHERE r.id=?",{id},error,&query))return false;
    if(!query.next()){error="VdbRevisionNotFound";return false;}
    VdbRevision r;r.revisionId=id;r.objectId=query.value(0).toLongLong();r.currentRevisionId=query.value(1).toLongLong();
    r.bindingId=s(query.value(2).toString());r.resourceId=s(query.value(3).toString());r.resourceName=s(query.value(4).toString());
    r.bo=s(query.value(5).toString());r.bot=s(query.value(6).toString());r.crs=s(query.value(7).toString());
    r.origin=s(query.value(8).toString());r.packageId=s(query.value(9).toString());r.sceneBatchId=s(query.value(10).toString());
    r.remoteVersion=s(query.value(11).toString());
    query.finish();
    if(!st.exec("SELECT member,file_id,log_id,hash,path,bytes,format,owners,source_id,row_count,generated_name FROM vdb_geo_member WHERE revision_id=? ORDER BY seq",{id},error,&query))return false;
    while(query.next()){
        VdbRevisionMember m;m.member=s(query.value(0).toString());m.originalFileId=s(query.value(1).toString());
        m.logId=s(query.value(2).toString());m.sha256=s(query.value(3).toString());m.storedPath=s(query.value(4).toString());
        m.bytes=query.value(5).toLongLong();m.format=VdbFileFormat(query.value(6).toInt());
        if(!vdbReadOwners(query.value(7).toString(),m.owners)){error="VdbCorruptOwnerBinding";return false;}
        m.sourceId=query.value(8).toLongLong();m.recordCount=query.value(9).toLongLong();m.generatedMemberName=query.value(10).toBool();r.members.push_back(std::move(m));
    }
    out=std::move(r);return true;
}
bool VdbProject::records(long long id,int member,long long first,int count,std::vector<VdbRecord>& out,std::string& error)const{
    out.clear();error.clear();auto& st=service_.impl_->store;
    if(id<=0||member<0||first<0||count<1||count>512){error="VdbInvalidRecordWindow";return false;}
    QSqlQuery row;
    if(!checkVdbSchema(st,error)||!st.exec("SELECT row_count FROM vdb_geo_member WHERE revision_id=? AND seq=?",{id,member},error,&row))return false;
    if(!row.next()){error="VdbRevisionMemberNotFound";return false;}
    const auto size=row.value(0).toLongLong();row.finish();
    if(first>=size)return true;
    const auto take=std::min<long long>(count,size-first);
    if(!st.exec("SELECT row_seq,project_row,wire_code,value_json FROM vdb_geo_property WHERE revision_id=? AND member_seq=? AND row_seq>=? AND row_seq<? ORDER BY row_seq,wire_code",
                {id,member,first,first+take},error,&row))return false;
    std::vector<VdbRecord> result(static_cast<size_t>(take));
    while(row.next()){
        result[static_cast<size_t>(row.value(0).toLongLong()-first)].properties.push_back(
            {row.value(1).toInt(),s(row.value(2).toString()),s(row.value(3).toString())});
    }
    out=std::move(result);return true;
}
}
