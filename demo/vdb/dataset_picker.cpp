#include "dataset_picker.h"
#include <QStandardItemModel>

using namespace paleo::data;
using namespace paleo::data::vdb;

namespace {
QString grantDetails(const DatasetChoice& choice){
    const auto text=[](const std::string& s){return QString::fromStdString(s);};
    const auto scope=choice.botPtsJson.empty()?QStringLiteral("平台未提供"):text(choice.botPtsJson);
    QStringList required,optional;
    for(const auto& group:choice.metadata){
        for(const auto& field:group.fields){
            QStringList path{text(group.bot)};
            if(!group.platformTypeCode.empty())path<<text(group.platformTypeCode);
            path<<text(field.code);
            auto label=path.join(" / ");
            if(!field.name.empty())label+=" · "+text(field.name);
            if(!field.type.empty())label+=" ("+text(field.type)+")";
            (field.required?required:optional).append(label);
        }
    }
    QStringList lines{QStringLiteral("平台数据集 ID  ")+text(choice.typeId),
                      QStringLiteral("对象范围 (botPts)  ")+scope,
                      QStringLiteral("必填元数据  ")+(required.isEmpty()?QStringLiteral("本目录未列出"):required.join("；"))};
    if(!optional.isEmpty())lines<<QStringLiteral("选填元数据  ")+optional.join("；");
    return lines.join('\n');
}
}

VdbDatasetPicker::VdbDatasetPicker(VdbDirection direction):direction_(direction) {}

QString VdbDatasetPicker::replaceCatalog(const std::vector<DatasetChoice>& choices){
    clear();
    addItem(QString{});
    auto* entries=qobject_cast<QStandardItemModel*>(model());
    int usable=0;
    for(const auto& choice:choices){
        const auto* group=vdbDatasetByCode(choice.typeCode);
        const bool enabled=group && vdbDatasetDirection(*group,direction_).status==VdbMappingStatus::ModelDefined;
        auto label=QString::fromStdString(choice.name)+" · "+QString::fromStdString(choice.typeCode);
        if(!enabled)label+=group?QStringLiteral("（本方向待确认）"):QStringLiteral("（项目未收录）");
        addItem(label,QStringList{QString::fromStdString(choice.typeId),QString::fromStdString(choice.typeCode)});
        auto* item=entries->item(count()-1);
        item->setToolTip(grantDetails(choice));
        item->setEnabled(enabled);
        if(enabled)++usable;
    }
    const QString summary=QString("平台授权 %1 项，项目可用 %2 项").arg(choices.size()).arg(usable);
    setItemText(0,summary);
    setCurrentIndex(0);
    return summary;
}

QStringList VdbDatasetPicker::selectedIdentity() const {
    const auto index=model()->index(currentIndex(),modelColumn());
    if(currentIndex()<=0 || !(index.flags() & Qt::ItemIsEnabled))return {};
    return currentData().toStringList();
}

QString VdbDatasetPicker::selectedDetails() const {
    return currentData(Qt::ToolTipRole).toString();
}
