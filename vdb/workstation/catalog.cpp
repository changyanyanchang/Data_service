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
}
