#include "transport_p.h"
#include <QJsonDocument>
#include <algorithm>
#include <set>

namespace paleo::data::vdb {
using namespace wire;
namespace {
std::vector<SoftwareInfo> softwareList(const QJsonValue& data) {
    std::vector<SoftwareInfo> result;
    for (const auto& value:array(data,"Expected software list")) {
        auto o=object(value,"Invalid software entry");
        result.push_back({field(o,"softwareId"),field(o,"softwareName"),field(o,"software",false),field(o,"versionEx",false)});
    }
    return result;
}
template<class T,class Decode>
Page<T> readPage(const QJsonValue& data,int page,int size,Decode decode) {
    auto o=object(data,"Expected paged data");
    Page<T> result;
    result.current=integer(o.value("current"),"Invalid current page");
    result.total=integer(o.value("total"),"Invalid page total");
    check(result.current==page,"Server returned another page");
    const auto rows=array(o.value("records"),"Invalid page records");
    check(rows.size()<=size,"Server exceeded requested page size");
    for (const auto& row:rows) {
        std::optional<T> item=decode(object(row,"Invalid page row"));
        if(item)result.records.push_back(std::move(*item));
        else ++result.excludedRecords;
    }
    return result;
}
void uniqueStrings(const std::vector<std::string>& ids) {
    std::set<std::string> seen;
    for (const auto& id:ids) require(!id.empty() && seen.insert(id).second,"Missing or duplicate identifier");
}
std::vector<DatasetMetadata> readMetadata(const QJsonValue& value) {
    std::vector<DatasetMetadata> result;
    for (const auto& v:array(value,"Invalid metaFeilds")) {
        const auto o=object(v,"Invalid metadata group");
        DatasetMetadata group{field(o,"bot"),field(o,"ptCode",false),{}};
        for (const auto& item:array(o.value("metaDataDtos"),"Invalid metaDataDtos")) {
            const auto m=object(item,"Invalid metadata field");
            const auto required=m.value("required");
            check(required.isBool(),"Invalid metadata required flag");
            group.fields.push_back({field(m,"metaCode"),field(m,"metaName",false),field(m,"metaDataType",false),
                                    jsonText(m.value("metaDataValue")),required.toBool()});
        }
        result.push_back(std::move(group));
    }
    return result;
}
QJsonArray metadataFor(const UploadResource& resource,const Dataset& dataset) {
    std::map<std::string,MetadataField> allowed;
    if (!dataset.botPtsJson.empty()) {
        const auto bots=QJsonDocument::fromJson(QByteArray::fromStdString(dataset.botPtsJson)).object();
        require(bots.isEmpty() || bots.contains(q(resource.bot)),"Object type outside authorized dataset");
    }
    for (const auto& group:dataset.metadata) {
        if (group.bot!=resource.bot) continue;
        for (const auto& item:group.fields) {
            const auto [it,added]=allowed.emplace(item.code,item);
            check(added || (it->second.type==item.type && it->second.required==item.required),
                  "Ambiguous dataset metadata definition");
        }
    }
    QJsonArray list;
    std::set<std::string> supplied;
    for (const auto& input:resource.metadata) {
        const auto found=allowed.find(input.code);
        require(found!=allowed.end() && supplied.insert(input.code).second,"Unregistered or duplicate metadata field");
        const auto& definition=found->second;
        auto value=parseValue(input.valueJson);
        require(!definition.required || (!value.isNull() && !(value.isString() && value.toString().trimmed().isEmpty())),
                "Empty mandatory metadata value");
        QJsonObject o{{"metaCode",q(definition.code)},{"metaDataValue",value},{"required",definition.required}};
        put(o,"metaName",definition.name);put(o,"metaDataType",definition.type);
        list.append(o);
    }
    for (const auto& [code,definition]:allowed)
        require(!definition.required || supplied.contains(code),"Missing mandatory dataset metadata");
    return list;
}
void users(const QJsonValue& item,std::set<std::string>& names,int depth) {
    check(depth<=64,"Organization tree exceeds maximum depth");
    const auto o=object(item,"Invalid department");
    if (!o.value("userList").isNull() && o.contains("userList"))
        for (const auto& user:array(o.value("userList"),"Invalid userList"))
            names.insert(field(object(user,"Invalid user"),"username"));
    if (o.contains("children") && !o.value("children").isNull())
        for (const auto& child:array(o.value("children"),"Invalid departments")) users(child,names,depth+1);
}
}
std::vector<SoftwareInfo> Transport::sources() { return softwareList(impl_->get("/basic/sourceList")); }
namespace {
QUrlQuery lookupPage(int current,int size) {
    paging(current,size);
    QUrlQuery query;
    add(query,"current",std::to_string(current));
    add(query,"size",std::to_string(size));
    return query;
}
ObjectChoice objectChoice(const QJsonObject& row) {
    return {field(row,"id"),field(row,"code"),field(row,"name")};
}
}
Page<ObjectChoice> Transport::workAreas(int current,int size,const std::string& name) {
    auto query=lookupPage(current,size);
    add(query,"bo",name);
    return readPage<ObjectChoice>(impl_->get("/resource/pageBosByArea",query),current,size,objectChoice);
}
Page<ObjectChoice> Transport::objects(const std::string& bot,int current,int size,const std::string& projectId,
                                     const std::string& name) {
    require(!bot.empty(),"Object type is required");
    auto query=lookupPage(current,size);
    add(query,"bot",bot);
    add(query,"projectId",projectId);
    add(query,"bo",name);
    return readPage<ObjectChoice>(impl_->get("/resource/pageBosByBot",query),current,size,objectChoice);
}
Page<ProjectChoice> Transport::projects(int current,int size,const std::string& name,const std::string& userName) {
    auto query=lookupPage(current,size);
    add(query,"projectName",name);
    add(query,"userName",userName);
    return readPage<ProjectChoice>(impl_->get("/projectBoRelInfo/getProjectList",query),current,size,
        [](const QJsonObject& o){return ProjectChoice{field(o,"projectId"),field(o,"projectName"),field(o,"createBy",false)};});
}
std::vector<CrsChoice> Transport::crs(bool codeSearch,int current,int size,const std::string& keyword,
                                     CrsParameterLocation location) {
    auto query=lookupPage(current,size);
    QJsonValue data;
    if(location==CrsParameterLocation::Query) {
        add(query,"isCodeSearch",codeSearch?"true":"false");
        add(query,"keyword",keyword);
        data=impl_->post("/crs/getCrsListByPage",QJsonValue::Undefined,query);
    } else {
        require(location==CrsParameterLocation::JsonBody,"Invalid CRS parameter location");
        QJsonObject body{{"current",current},{"size",size},{"isCodeSearch",codeSearch}};
        put(body,"keyword",keyword);
        data=impl_->post("/crs/getCrsListByPage",body);
    }
    const auto list=array(data,"Expected CRS array");
    check(list.size()<=size,"Server exceeded requested CRS page size");
    std::vector<CrsChoice> results;
    for(const auto& item:list) {
        const auto row=object(item,"Invalid CRS item");
        results.push_back({field(row,"code"),field(row,"description"),field(row,"wkt")});
    }
    return results;
}
std::vector<SoftwareInfo> Transport::relatedSoftware() { return softwareList(impl_->get("/basic/relatedSoftwareList")); }
std::vector<std::string> Transport::receiverUsernames() {
    std::set<std::string> names;
    const auto data=impl_->get("/user/getDeptTree");
    if (data.isArray()) for (const auto& item:data.toArray()) users(item,names,0);
    else users(data,names,0);
    return {names.begin(),names.end()};
}
Page<Package> Transport::packages(int current,int size,const std::string& software,const std::string& creator) {
    paging(current,size);
    QUrlQuery query;
    add(query,"current",std::to_string(current));add(query,"size",std::to_string(size));
    add(query,"software",software);add(query,"creator",creator);
    return readPage<Package>(impl_->get("/exchange/packageNameList",query),current,size,
        [](const QJsonObject& o){return Package{field(o,"id"),field(o,"packageName",false)};});
}
std::vector<Dataset> Transport::datasets(bool upload,const std::string& packageId,const std::string& related) {
    QUrlQuery query;
    add(query,"upload",upload?"true":"false");add(query,"packageId",packageId);add(query,"relatedSoftwareId",related);
    std::vector<Dataset> result;
    std::set<std::string> seen;
    for (const auto& item:array(impl_->get("/resource/modelResources",query),"Invalid dataset list")) {
        const auto o=object(item,"Invalid dataset");
        Dataset d;
        d.typeId=field(o,"typeId");d.typeCode=field(o,"typeCode");
        check(seen.insert(d.typeId).second,"Duplicate authorized dataset ID");
        d.typeName=field(o,"typeName",false); d.typePath=field(o,"typePath",false);
        const auto isTable=integer(o.value("isTable"),"Missing isTable");
        check(isTable<=1,"Invalid isTable"); d.structured=isTable==1;
        if (upload || o.contains("metaFeilds")) d.metadata=readMetadata(o.value("metaFeilds"));
        auto bots=o.value("botPts");
        if (bots.isString()) {
            const auto decoded=QJsonDocument::fromJson(bots.toString().toUtf8());
            check(decoded.isObject(),"Invalid encoded botPts map"); bots=decoded.object();
        }
        if (!bots.isNull() && !bots.isUndefined()) {
            check(bots.isObject(),"Invalid botPts map"); d.botPtsJson=jsonText(bots);
        }
        result.push_back(std::move(d));
    }
    return result;
}
Page<Resource> Transport::resources(const ResourceQuery& f) {
    paging(f.current,f.size);
    require(!f.bot.empty() && !f.typeIds.empty(),"Missing object type or dataset");
    uniqueStrings(f.typeIds);
    QJsonObject o{{"bot",q(f.bot)},{"current",f.current},{"size",f.size},{"types",strings(f.typeIds)}};
    if (!f.bos.empty()) o.insert("bos",strings(f.bos));
    put(o,"projectId",f.projectId);put(o,"packageId",f.packageId);put(o,"startTime",f.startTime);
    put(o,"endTime",f.endTime);put(o,"source",f.source);put(o,"creator",f.creator);put(o,"resourceName",f.resourceName);
    return readPage<Resource>(impl_->post("/exchange/getResourceList",o),f.current,f.size,[&](const QJsonObject& row)->std::optional<Resource>{
        const auto typeId=field(row,"typeId");
        if(std::find(f.typeIds.begin(),f.typeIds.end(),typeId)==f.typeIds.end()){
            check(f.omitOtherDatasets,"Resource outside selected dataset");
            return std::nullopt;
        }
        return Resource{field(row,"resourceId"),typeId,field(row,"typeCode"),field(row,"dataType"),
            field(row,"resourceName",false),field(row,"bo",false),field(row,"bot",false),field(row,"crs",false)};
    });
}
std::vector<DownloadLog> Transport::requestDownload(const std::string& bot,const std::string& typeId,
    const std::vector<DownloadItem>& resources,const std::string& crs) {
    require(!bot.empty() && !typeId.empty() && !resources.empty(),"Missing download selection");
    QJsonArray items;
    std::set<std::string> requested;
    for (const auto& r:resources) {
        require(!r.resourceId.empty() && requested.insert(r.resourceId).second,"Duplicate or missing download resource");
        QJsonObject item{{"resourceId",q(r.resourceId)}};
        put(item,"bo",r.bo);put(item,"bot",r.bot);put(item,"resourceName",r.resourceName);items.append(item);
    }
    QJsonObject request{{"bot",q(bot)},{"typeId",q(typeId)},{"resources",items}};
    put(request,"crs",crs);
    std::vector<DownloadLog> result;
    std::set<std::string> logs;
    for (const auto& v:array(impl_->post("/exchange/downloadResources",request),"Invalid download logs")) {
        const auto o=object(v,"Invalid download log");
        DownloadLog log{field(o,"resourceId"),field(o,"logId")};
        check(requested.erase(log.resourceId)==1 && logs.insert(log.logId).second,"Unmatched or duplicate download log");
        result.push_back(std::move(log));
    }
    check(requested.empty(),"Missing download conversion log");
    return result;
}
std::vector<ExchangeStatus> Transport::statuses(const std::vector<std::string>& logIds) {
    require(!logIds.empty(),"No log IDs");uniqueStrings(logIds);
    std::set<std::string> pending(logIds.begin(),logIds.end());
    std::vector<ExchangeStatus> result;
    for (const auto& value:array(impl_->post("/exchange/getDownloadStatus",strings(logIds)),"Invalid conversion statuses")) {
        const auto o=object(value,"Invalid conversion status");
        ExchangeStatus status{field(o,"id"),field(o,"resourceId"),field(o,"typeId"),field(o,"fileId",false),
                              field(o,"errorType",false),field(o,"errMsg",false)};
        check(pending.erase(status.logId)==1,"Unknown or duplicate conversion log");
        const auto state=field(o,"statusCode");
        if (state=="WAIT") status.state=ExchangeState::Wait;
        else if (state=="PROCESS") status.state=ExchangeState::Process;
        else if (state=="SUCCESS") status.state=ExchangeState::Success;
        else if (state=="FAIL") status.state=ExchangeState::Fail;
        else throw TransportError(TransportFailure::Contract,"Unknown conversion status");
        result.push_back(std::move(status));
    }
    return result;
}
namespace {
QJsonObject prepareSubmission(Transport& transport,const std::vector<UploadResource>& resources,
    const std::vector<std::string>& receivers,const std::string& related,bool requireFiles) {
    require(!resources.empty(),"Empty resource submission");
    require(receivers.empty()==related.empty(),"Direct delivery requires related software and selected users");
    std::string softwareReceiver;
    if (!related.empty()) {
        const auto programs=transport.relatedSoftware();
        const auto matched=std::find_if(programs.begin(),programs.end(),[&](const auto& s){return s.id==related;});
        require(matched!=programs.end(),"Unknown related software");
        softwareReceiver=matched->code;
        uniqueStrings(receivers);
        const auto allowed=transport.receiverUsernames();
        for (const auto& receiver:receivers)
            require(std::binary_search(allowed.begin(),allowed.end(),receiver),"Unknown recipient username");
    }
    const auto models=transport.datasets(true,{},related);
    QJsonArray items;
    std::set<std::string> resourceIds;
    for (const auto& r:resources) {
        require(!r.resourceId.empty() && resourceIds.insert(r.resourceId).second && !r.bo.empty() && !r.bot.empty() &&
                !r.resourceName.empty() && (!requireFiles || !r.fileIds.empty()),"Invalid or duplicate submission resource");
        auto model=std::find_if(models.begin(),models.end(),[&](const auto& d){return d.typeId==r.typeId;});
        require(model!=models.end(),"Dataset not authorized for upload");
        uniqueStrings(r.fileIds);
        QStringList joined;
        for (const auto& id:r.fileIds) {
            require(id.find(',')==std::string::npos,"Ambiguous file ID");
            joined.append(q(id));
        }
        QJsonObject item{{"bo",q(r.bo)},{"bot",q(r.bot)},{"fileIds",joined.join(',')},
                          {"resourceId",q(r.resourceId)},{"resourceName",q(r.resourceName)},{"typeId",q(r.typeId)}};
        auto metadata=metadataFor(r,*model);
        if (!metadata.isEmpty()) item.insert("metadatas",metadata);
        put(item,"workArea",r.workArea);put(item,"epObject",r.epObject);put(item,"epObjectType",r.epObjectType);
        put(item,"crs",r.crs);put(item,"resourceDesc",r.description); items.append(item);
    }
    QJsonObject body{{"resourceList",items}};
    if (!receivers.empty()) body.insert("receivers",strings(receivers));
    put(body,"softwareReceiver",softwareReceiver);
    return body;
}
}
void Transport::validateSubmission(const std::vector<UploadResource>& resources,
    const std::vector<std::string>& receivers,const std::string& related) {
    prepareSubmission(*this,resources,receivers,related,false);
}
std::vector<std::string> Transport::submit(const std::vector<UploadResource>& resources,
    const std::vector<std::string>& receivers,const std::string& related) {
    const auto body=prepareSubmission(*this,resources,receivers,related,true);
    try {
        const auto ids=array(impl_->post("/exchange/saveResourceList",body),"Invalid submission log list");
        check(ids.size()==qsizetype(resources.size()),"Missing submission logs");
        std::vector<std::string> result;
        std::set<std::string> seen;
        for (const auto& id:ids) {
            check(id.isString() && !id.toString().isEmpty(),"Invalid submission log ID");
            auto key=utf(id.toString());check(seen.insert(key).second,"Duplicate submission log ID");
            result.push_back(std::move(key));
        }
        return result;
    } catch (const TransportError& e) {
        // A cancel that lands while the POST is in flight leaves the outcome unknown as well.
        if (e.kind()==TransportFailure::Contract || e.kind()==TransportFailure::Network || e.kind()==TransportFailure::Limit ||
            e.kind()==TransportFailure::Cancelled)
            throw TransportError(TransportFailure::SubmissionUnknown,"Submission outcome unknown; reconcile before retry",e.httpStatus());
        throw;
    }
}
} // namespace paleo::data::vdb
