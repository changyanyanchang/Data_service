#include "well_tops_preview.h"

#include <QAbstractTableModel>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTableView>
#include <QTabWidget>
#include <QVBoxLayout>
#include <array>
#include <utility>

namespace {
struct Column { const char* key; const char* title; };
constexpr std::array<Column, 4> columns{{
    {"Well_Name", "井名"}, {"Strata_Name", "层名"}, {"MD", "MD"}, {"TOP_TVD", "TOP_TVD"}
}};

class WellTopsModel final : public QAbstractTableModel {
public:
    WellTopsModel(QJsonArray rows, QObject* parent)
        : QAbstractTableModel(parent), rows_(std::move(rows)) {}

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(rows_.size());
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(columns.size());
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (orientation == Qt::Horizontal && section >= 0 && section < columnCount()) {
            if (role == Qt::DisplayRole) return QString::fromUtf8(columns[section].title);
            if (role == Qt::ToolTipRole) return QString::fromLatin1(columns[section].key);
        }
        return QAbstractTableModel::headerData(section, orientation, role);
    }
    QVariant data(const QModelIndex& cell, int role) const override {
        if (!cell.isValid() || cell.row() >= rowCount() || cell.column() >= columnCount()) return {};
        const auto value = rows_.at(cell.row()).toObject().value(columns[cell.column()].key);
        if (role == Qt::TextAlignmentRole && cell.column() >= 2)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role == Qt::ToolTipRole && value.isUndefined()) return QStringLiteral("原件缺少此字段");
        if (role != Qt::DisplayRole) return {};
        if (value.isUndefined()) return QStringLiteral("—");
        if (value.isNull()) return QStringLiteral("null");
        if (value.isString()) return value.toString();
        // Use Qt's JSON writer for the original numeric precision and value type.
        const auto encoded = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(encoded.mid(1, encoded.size() - 2));
    }
private:
    QJsonArray rows_;
};

bool matchesRows(const QJsonArray& rows, bool typed) {
    if (rows.isEmpty()) return typed;
    bool hasSignature = false;
    for (const auto& item : rows) {
        if (!item.isObject()) return false;
        const auto row = item.toObject();
        if (typed) continue;
        if (!row.contains("Well_Name") && !row.contains("Strata_Name")) return false;
        if (row.contains("Well_Name") && row.contains("Strata_Name") &&
            (row.contains("MD") || row.contains("TOP_TVD"))) hasSignature = true;
    }
    return typed || hasSignature;
}
}

QByteArray readWellTopsFile(const QString& path, QString& error) {
    error.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return {};
    }
    constexpr qint64 maxBytes = 32 * 1024 * 1024;
    const auto bytes = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError) error = file.errorString();
    else if (bytes.size() > maxBytes) error = QStringLiteral("文件超过井分层预览大小上限（32 MiB）。");
    else if (bytes.isEmpty()) error = QStringLiteral("文件为空。");
    else return bytes;
    return {};
}

QDialog* wellTopsPreview(QWidget* parent, const QByteArray& bytes, const QString& fileName) {
    const auto doc = QJsonDocument::fromJson(bytes);
    const auto meta = doc.object();
    const bool typed = meta.value("typeCode").toString() == QStringLiteral("VDB_3");
    if (!doc.isArray() && !(typed && meta.value("sourceRows").isArray())) return nullptr;
    const auto rows = typed ? meta.value("sourceRows").toArray() : doc.array();
    if (!matchesRows(rows, typed)) return nullptr;

    const auto name = QFileInfo(meta.value("resourceName").toString(fileName)).fileName();
    auto* dialog = new QDialog(parent);
    dialog->setObjectName(QStringLiteral("wellTopsPreview"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("井分层预览 — %1").arg(name));
    auto* layout = new QVBoxLayout(dialog);
    auto* heading = new QLabel(dialog);
    heading->setTextFormat(Qt::PlainText);
    heading->setText(QStringLiteral("%1　·　%2 条井分层").arg(name).arg(rows.size()));
    auto font = heading->font();
    font.setBold(true);
    heading->setFont(font);
    layout->addWidget(heading);

    auto* tabs = new QTabWidget(dialog);
    layout->addWidget(tabs, 1);
    auto* table = new QTableView(tabs);
    table->setObjectName(QStringLiteral("wellTopsTable"));
    table->setModel(new WellTopsModel(rows, table));
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setWordWrap(false);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    tabs->addTab(table, QStringLiteral("井分层"));
    auto* raw = new QPlainTextEdit(tabs);
    raw->setReadOnly(true);
    tabs->addTab(raw, QStringLiteral("原始 JSON"));
    QObject::connect(tabs, &QTabWidget::currentChanged, raw, [raw, bytes](int index) {
        if (index == 1 && raw->document()->isEmpty()) raw->setPlainText(QString::fromUtf8(bytes));
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->resize(760, 170 + table->verticalHeader()->defaultSectionSize() *
                             qBound(4, table->model()->rowCount(), 12));
    return dialog;
}
