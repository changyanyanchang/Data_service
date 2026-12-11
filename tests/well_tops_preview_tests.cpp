#include "../demo/mainwindow.h"
#include "../demo/well_tops_preview.h"
#include "paleo_data/service.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QFile>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableView>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void checkModel(QDialog& dialog) {
    const auto* view = dialog.findChild<QTableView*>("wellTopsTable");
    require(view && view->editTriggers() == QAbstractItemView::NoEditTriggers, "read-only preview");
    const auto* model = view->model();
    require(model->rowCount() == 8 && model->columnCount() == 4, "8 x 4 shape");
    const QStringList headers{"井名", "层名", "MD", "TOP_TVD"};
    for (int c = 0; c < 4; ++c)
        require(model->headerData(c, Qt::Horizontal) == headers[c], "column labels");
    for (int r = 0; r < 8; ++r) {
        require(model->index(r, 0).data() == "SYN", "well");
        require(model->index(r, 1).data() == QString("层%1").arg(r), "layer order");
        require(model->index(r, 2).data().toString() == QString::number(10 - r), "source order");
    }
    require(model->index(0, 3).data() == "null" && model->index(1, 3).data() == "—", "null vs missing");
    require(model->index(2, 3).data() == "-0.25" && model->index(3, 3).data() == "0", "decimal and zero");
    require(model->index(4, 3).data() == "001.25", "preserve source strings");
}
}
int main(int argc, char** argv) {
    QApplication app(argc, argv);
    try {
        QTemporaryDir dir;
        require(dir.isValid(), "temporary directory");
        QJsonArray rows;
        for (int i = 0; i < 8; ++i) {
            QJsonObject row{{"Well_Name","SYN"},{"Strata_Name",QString("层%1").arg(i)},{"MD",10-i}};
            if (i != 1) row.insert("TOP_TVD", QJsonValue::Null);
            if (i == 2) row.insert("TOP_TVD", -0.25);
            if (i == 3) row.insert("TOP_TVD", 0);
            if (i == 4) row.insert("TOP_TVD", "001.25");
            rows.append(row);
        }
        const auto bytes = QJsonDocument(rows).toJson();
        QFile file(dir.filePath("原文件.json"));
        require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "write source");
        file.close();
        MainWindow window;
        QString error;
        auto* direct = window.openWellTopsFile(file.fileName(), error);
        require(direct, "direct JSON entry");
        checkModel(*direct);
        auto* tabs = direct->findChild<QTabWidget*>();
        tabs->setCurrentIndex(1);
        require(tabs->findChild<QPlainTextEdit*>()->toPlainText().toUtf8() == bytes, "raw retained");
        delete direct;
        const auto envelope = QJsonDocument(QJsonObject{{"typeCode","VDB_3"},{"resourceName","远端.json"},{"sourceRows",rows}}).toJson();
        paleo::data::DataService service;
        std::string issue;
        const auto project = dir.filePath("工区");
        require(service.createProject(project.toStdString(), "test", issue), "create project");
        paleo::data::ParsedFile parsed; parsed.kind="vdb_source_json"; parsed.status="review"; parsed.documentText=envelope.toStdString();
        long long source=0;
        const auto p=file.fileName().toStdString();
        require(service.importPreparedFile(p,p,p,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString(),parsed,source,issue), "archive source");
        service.closeProject();
        require(window.openProjectPath(project,false), "reopen");
        window.showDataManager();
        auto* pages=window.findChild<QTabWidget*>("contentTabs");
        auto* sources=window.findChild<QTableWidget*>("sourceTable");
        pages->setCurrentIndex(3); sources->selectRow(0);
        for (const QString label : {QStringLiteral("查看正文"),QStringLiteral("打开原文件")}) {
            QPushButton* match=nullptr;
            for(auto* b:pages->currentWidget()->findChildren<QPushButton*>())
                if(b->text()==label) match=b;
            require(match,"source action");
            match->click();
            auto* dlg=window.findChild<QDialog*>("wellTopsPreview");
            require(dlg && dlg->windowTitle().contains("远端.json"), "source preview and resource name");
            checkModel(*dlg);
            delete dlg;
        }
        for (const QByteArray invalid : {QByteArray("broken"),QByteArray(R"([{"depth":1}])"),
                QByteArray(R"({"typeCode":"VDB_4","sourceRows":[]})"),QByteArray(R"([{"Well_Name":"A","MD":1,"Strata_Name":"X"},3])")})
            require(!wellTopsPreview(nullptr,invalid,"other.json"),"unrelated or malformed JSON");
        std::cout << "OK: direct file, source reopen, column order, original values and raw JSON\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
