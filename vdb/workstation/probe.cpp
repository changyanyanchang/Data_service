#include "ipc_p.h"
#include <QJsonArray>
namespace paleo::data::vdb::ipc {
QJsonObject probe(const QJsonObject& data,const ConnectionFactory& create) {
    QString stage="configuration";
    QJsonObject result;
    try {
        auto transport=create({decodeSettings(data),{}});
        stage="helper";transport->authenticate();result.insert("helperVerified",true);
        for(const auto upload:{false,true}){
            stage=upload?"uploadCatalog":"downloadCatalog";
            auto catalog=transport->datasets(upload);
            QJsonArray codes;
            for(const auto& item:catalog)codes.append(QString::fromStdString(item.typeCode));
            result.insert(upload?"upload":"download",codes);
            result.insert(upload?"uploadCatalogRead":"downloadCatalogRead",true);
        }
    } catch(const TransportError& e) {
        result.insert("failedStep",stage);result.insert("errorCode",int(e.kind()));result.insert("reason",QString::fromUtf8(e.what()));
    }
    return result;
}
}
