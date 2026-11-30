#include "local_model_catalog.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <optional>
#include <stdexcept>

using namespace paleo::data;

LocalVdbModel readLocalVdbModel(const QString& path, const std::string& software,
                                const std::string& version, const QString& typeId, const QString& typeCode) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        throw std::runtime_error("无法读取随工作站安装的本地模型登记表。");
    const auto catalog = QJsonDocument::fromJson(file.readAll()).object();
    const auto project = catalog.value("projectId").toString();
    const auto fixture = catalog.value("fixtureVersion").toString();
    if (catalog.value("formatVersion").toInt() != 1 || project.isEmpty() || fixture.isEmpty() ||
        catalog.value("software").toString().toStdString() != software ||
        catalog.value("softwareVersion").toString().toStdString() != version)
        throw std::runtime_error("本地模型登记表与当前软件身份或版本不符。");
    std::optional<LocalVdbModel> found;
    for (const auto& item : catalog.value("models").toArray()) {
        const auto m = item.toObject();
        if (m.value("typeId").toString() != typeId || m.value("typeCode").toString() != typeCode) continue;
        if (found || !m.value("download").isBool() || !m.value("upload").isBool())
            throw std::runtime_error("本地模型登记不唯一或收发方向有误。");
        LocalVdbModel model;
        model.projectId = project;
        model.reference = QStringLiteral("local VDB fixture %1 / %2 / %3").arg(fixture, typeCode, typeId);
        model.download = m.value("download").toBool();
        model.upload = m.value("upload").toBool();
        auto& profile = model.profile;
        profile.typeCode = typeCode.toStdString();
        const auto layout = m.value("layout").toString();
        const auto format = m.value("format").toString();
        const auto* dataset = vdbDatasetByCode(profile.typeCode);
        if (!dataset) throw std::runtime_error("工区数据目录中没有该模型。");
        for (auto direction : {VdbDirection::Download, VdbDirection::Upload}) {
            if (!(direction == VdbDirection::Download ? model.download : model.upload)) continue;
            const auto declared = vdbDatasetDirection(*dataset, direction).declaredFormat;
            const bool matches = (declared == VdbFileFormat::Json && format == "json") ||
                ((declared == VdbFileFormat::Las || declared == VdbFileFormat::OriginalLas) && format == "las") ||
                ((declared == VdbFileFormat::SegY || declared == VdbFileFormat::OriginalSegY) && format == "sgy");
            if (!matches) throw std::runtime_error("本地登记的文件格式或方向与项目交换标准不符。");
        }
        if (format == "json" && layout == "RecordArray") {
            profile.layout = VdbJsonLayout::RecordArray;
            profile.layoutEvidence = model.reference.toStdString();
            profile.datePattern = m.value("datePattern").toString().toStdString();
        } else if (!layout.isEmpty() || (format != "las" && format != "sgy")) {
            throw std::runtime_error("本地模型缺少受支持的文件格式或布局。");
        }
        profile.offsetReference = m.value("offsetReference").toString().toStdString();
        profile.offsetReferenceEvidence = m.value("offsetReferenceEvidence").toString().toStdString();
        if ((!profile.offsetReference.empty() || !profile.offsetReferenceEvidence.empty()) &&
            (profile.typeCode != "VDB_4" || profile.offsetReference != "wellhead" ||
             profile.offsetReferenceEvidence.empty()))
            throw std::runtime_error("本地井斜偏移缺少配套登记依据。");
        found = std::move(model);
    }
    if (!found) throw std::runtime_error("当前授权的数据集与本地登记表中的 ID 和编码不匹配。");
    return *found;
}
