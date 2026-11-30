#include "project_codec_p.h"
#include "../transport_p.h"
#include <QJsonArray>

namespace paleo::data::vdb {
using namespace ipc;
using namespace wire;
namespace {
QJsonObject softwareItem(const SoftwareInfo& s){
    return {{"id",q(s.id)},{"name",q(s.name)},{"code",q(s.code)},{"version",q(s.version)}};
}
QJsonObject lookupRequest(const TransportSettings& settings,int page,int size){
    return {{"settings",encodeSettings(settings)},{"page",page},{"size",size}};
}
template<class T,class Decode>
Page<T> decodeLookupPage(const QJsonObject& data,Decode decode){
    Page<T> page;
    page.current=integer(data.value("current"),"Invalid lookup page");
    page.total=integer(data.value("total"),"Invalid lookup total");
    for(const auto& item:array(data.value("items"),"Invalid lookup items"))
        page.records.push_back(decode(object(item,"Invalid lookup item")));
    return page;
}
ObjectChoice decodeObjectChoice(const QJsonObject& row){
    return {field(row,"id"),field(row,"code"),field(row,"name")};
}
}
QJsonObject ipc::browse(const QString& op,const QJsonObject& data,const ConnectionFactory& create){
    auto settings=decodeSettings(data.value("settings").toObject());
    auto owned=create({settings,{}});auto& t=*owned;t.authenticate();
    QJsonArray list;QJsonObject result;
    if(op=="datasets"){
        for(const auto& d:t.datasets(data.value("upload").toBool(),field(data,"packageId",false),field(data,"related",false))){
            QJsonArray groups;
            for(const auto& group:d.metadata){
                QJsonArray fields;
                for(const auto& f:group.fields)fields.append(QJsonObject{{"code",q(f.code)},{"name",q(f.name)},{"type",q(f.type)},
                    {"valueJson",q(f.valueJson)},{"required",f.required}});
                groups.append(QJsonObject{{"bot",q(group.bot)},{"ptCode",q(group.platformTypeCode)},{"fields",fields}});
            }
            list.append(QJsonObject{{"typeId",q(d.typeId)},{"typeCode",q(d.typeCode)},{"name",q(d.typeName)},
                {"path",q(d.typePath)},{"botPts",q(d.botPtsJson)},{"metadata",groups}});
        }
    }else if(op=="sources" || op=="relatedSoftware"){
        for(const auto& s:(op=="sources"?t.sources():t.relatedSoftware()))list.append(softwareItem(s));
    }else if(op=="packages"){
        auto page=t.packages(data.value("page").toInt(),data.value("size").toInt(),field(data,"source",false));
        result.insert("current",page.current);result.insert("total",page.total);
        for(const auto& p:page.records)list.append(QJsonObject{{"id",q(p.id)},{"name",q(p.name)}});
    }else if(op=="workAreas" || op=="objects"){
        const auto current=data.value("page").toInt(), size=data.value("size").toInt();
        const auto name=field(data,"name",false);
        const auto page=op=="workAreas" ? t.workAreas(current,size,name) :
            t.objects(field(data,"bot"),current,size,field(data,"projectId",false),name);
        result.insert("current",page.current);result.insert("total",page.total);
        for(const auto& entry:page.records)
            list.append(QJsonObject{{"id",q(entry.id)},{"code",q(entry.code)},{"name",q(entry.name)}});
    }else if(op=="projects"){
        const auto page=t.projects(data.value("page").toInt(),data.value("size").toInt(),
                                   field(data,"name",false),field(data,"userName",false));
        result.insert("current",page.current);result.insert("total",page.total);
        for(const auto& entry:page.records)
            list.append(QJsonObject{{"id",q(entry.id)},{"name",q(entry.name)},{"creator",q(entry.creator)}});
    }else if(op=="crs"){
        const auto parameters=field(data,"parameters");
        require((parameters=="query" || parameters=="body") && data.value("codeSearch").isBool(),
                "Invalid CRS lookup mode");
        const auto location=parameters=="query"?CrsParameterLocation::Query:CrsParameterLocation::JsonBody;
        for(const auto& entry:t.crs(data.value("codeSearch").toBool(),data.value("page").toInt(),
                                    data.value("size").toInt(),field(data,"keyword",false),location))
            list.append(QJsonObject{{"code",q(entry.code)},{"description",q(entry.description)},{"wkt",q(entry.wkt)}});
    }else if(op=="localUser"){
        const auto user=t.localUser();
        return {{"software",q(user.software)},{"version",q(user.softwareVersion)},{"login",q(user.loginName)}};
    }else if(op=="receivers"){
        list=wire::strings(t.receiverUsernames());
    }else throw TransportError(TransportFailure::InvalidArgument,"Unknown catalog operation");
    result.insert("items",list);return result;
}
std::vector<DatasetChoice> WorkstationClient::availableDatasets(const TransportSettings& s,bool upload,
    const std::string& packageId,const std::string& related) const {
    auto data=call(channel_,"datasets",{{"settings",encodeSettings(s)},{"upload",upload},{"packageId",q(packageId)},{"related",q(related)}},600000);
    std::vector<DatasetChoice> result;
    for(const auto& item:data.value("items").toArray()){
        const auto o=item.toObject();
        DatasetChoice choice{field(o,"typeId"),field(o,"typeCode"),field(o,"name",false),field(o,"path",false),{},field(o,"botPts",false)};
        for(const auto& entry:o.value("metadata").toArray()){
            const auto group=entry.toObject();DatasetMetadata m{field(group,"bot"),field(group,"ptCode",false),{}};
            for(const auto& value:group.value("fields").toArray()){
                auto f=value.toObject();m.fields.push_back({field(f,"code"),field(f,"name",false),field(f,"type",false),
                    field(f,"valueJson",false),f.value("required").toBool()});
            }
            choice.metadata.push_back(std::move(m));
        }
        result.push_back(std::move(choice));
    }
    return result;
}
std::vector<SoftwareInfo> WorkstationClient::availableSoftware(const TransportSettings& s,bool related) const {
    auto data=call(channel_,related?"relatedSoftware":"sources",{{"settings",encodeSettings(s)}},600000);
    std::vector<SoftwareInfo> result;
    for(const auto& item:data.value("items").toArray()){
        const auto o=item.toObject();result.push_back({field(o,"id"),field(o,"name"),field(o,"code",false),field(o,"version",false)});
    }
    return result;
}
Page<Package> WorkstationClient::availablePackages(const TransportSettings& s,int page,int size,const std::string& source) const {
    auto data=call(channel_,"packages",{{"settings",encodeSettings(s)},{"page",page},{"size",size},{"source",q(source)}},600000);
    Page<Package> result;result.current=integer(data.value("current"),"Invalid page");result.total=integer(data.value("total"),"Invalid total");
    for(const auto& item:data.value("items").toArray()){
        const auto o=item.toObject();result.records.push_back({field(o,"id"),field(o,"name",false)});
    }
    return result;
}
std::vector<std::string> WorkstationClient::availableReceivers(const TransportSettings& s) const {
    auto data=call(channel_,"receivers",{{"settings",encodeSettings(s)}},600000);
    std::vector<std::string> out;
    for(const auto& v:data.value("items").toArray())out.push_back(utf(v.toString()));return out;
}
Page<ObjectChoice> WorkstationClient::availableWorkAreas(const TransportSettings& s,int current,int size,
                                                        const std::string& name) const {
    auto request=lookupRequest(s,current,size);
    put(request,"name",name);
    return decodeLookupPage<ObjectChoice>(call(channel_,"workAreas",request,600000),decodeObjectChoice);
}
Page<ObjectChoice> WorkstationClient::availableObjects(const TransportSettings& s,const std::string& bot,int current,
                                                      int size,const std::string& projectId,const std::string& name) const {
    auto request=lookupRequest(s,current,size);
    request.insert("bot",q(bot));put(request,"projectId",projectId);put(request,"name",name);
    return decodeLookupPage<ObjectChoice>(call(channel_,"objects",request,600000),decodeObjectChoice);
}
Page<ProjectChoice> WorkstationClient::availableProjects(const TransportSettings& s,int current,int size,
                                                         const std::string& name,const std::string& userName) const {
    auto request=lookupRequest(s,current,size);
    put(request,"name",name);put(request,"userName",userName);
    return decodeLookupPage<ProjectChoice>(call(channel_,"projects",request,600000),[](const QJsonObject& row){
        return ProjectChoice{field(row,"id"),field(row,"name"),field(row,"creator",false)};
    });
}
std::vector<CrsChoice> WorkstationClient::availableCrs(const TransportSettings& s,bool codeSearch,int current,
                                                     int size,const std::string& keyword,CrsParameterLocation location) const {
    require(location==CrsParameterLocation::Query || location==CrsParameterLocation::JsonBody,"Invalid CRS parameter location");
    auto request=lookupRequest(s,current,size);
    request.insert("codeSearch",codeSearch);
    request.insert("parameters",location==CrsParameterLocation::Query?"query":"body");
    put(request,"keyword",keyword);
    const auto data=call(channel_,"crs",request,600000);
    std::vector<CrsChoice> result;
    for(const auto& value:array(data.value("items"),"Invalid CRS response")){
        const auto row=object(value,"Invalid CRS item");
        result.push_back({field(row,"code"),field(row,"description"),field(row,"wkt")});
    }
    return result;
}
WorkstationUser WorkstationClient::localUser(const TransportSettings& s) const {
    const auto row=call(channel_,"localUser",{{"settings",encodeSettings(s)}},600000);
    return {field(row,"software"),field(row,"version"),field(row,"login")};
}
}
