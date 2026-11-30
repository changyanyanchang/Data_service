#include "mainwindow.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace paleo::data;

void MainWindow::showResultImpact(){
    if(!requireIdle() || !ready())return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("成果影响追踪"));
    dialog.setObjectName("resultImpactDialog");
    dialog.resize(820,500);
    auto* layout=new QVBoxLayout(&dialog);
    auto* form=new QFormLayout;
    auto* kind=new QComboBox;
    kind->setObjectName("impactKind");
    const std::pair<const char*,const char*> kinds[]={
        {"来源文件","source"},{"井","well"},{"曲线","curve"},{"时深关系","time-depth"},
        {"井的首选时深关系","time-depth-preference"},{"时深选用依据","time-depth-preference-evidence"},
        {"井斜轨迹","trajectory"},{"分层道","interval-track"},{"地震层位","horizon"},
        {"对比输入快照","correlation-snapshot"},{"对比解释","interpretation"},
        {"解释模板","interpretation-template"},{"解释分组","interpretation-clustering"},
        {"地层方案","stratigraphic-scheme"},{"子层段成果","subinterval-result"},
        {"地震标志层","markers"},{"VDB 封存文件","vdb-asset"},{"VDB 业务对象","vdb-object"},{"VDB 回传任务","vdb-delivery"}};
    for(const auto& entry:kinds)kind->addItem(QString::fromUtf8(entry.first),QString::fromLatin1(entry.second));
    auto* key=new QLineEdit;
    key->setObjectName("impactKey");
    auto updateKeyHint=[&]{
        const auto type=kind->currentData().toString();
        key->setPlaceholderText(type=="time-depth-preference-evidence"?QStringLiteral("井编号/时深关系编号"): type=="vdb-asset"?QStringLiteral("文件的 SHA-256"):QString());
    };
    auto* version=new QLineEdit;
    version->setPlaceholderText(QStringLiteral("留空查看此对象的全部版本"));
    form->addRow(QStringLiteral("输入类型"),kind);
    form->addRow(QStringLiteral("工区内的对象编号"),key);
    form->addRow(QStringLiteral("输入版本"),version);
    layout->addLayout(form);
    auto* status=new QLabel(QStringLiteral("选择输入并查询直接或间接使用它的成果。"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* rows=new QTableWidget(0,4);
    rows->setObjectName("impactTable");
    rows->setHorizontalHeaderLabels({QStringLiteral("依赖关系"),QStringLiteral("成果类型"),QStringLiteral("对象编号"),QStringLiteral("成果版本")});
    rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rows->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    rows->horizontalHeader()->setStretchLastSection(true);
    rows->verticalHeader()->hide();
    layout->addWidget(rows,1);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    auto* query=buttons->addButton(QStringLiteral("查询影响"),QDialogButtonBox::ActionRole);
    query->setObjectName("queryImpact");
    query->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    auto clear=[&]{
        rows->setRowCount(0);
        status->setText(QStringLiteral("输入已更改，请查询对应成果。"));
        query->setEnabled(!key->text().trimmed().isEmpty());
    };
    connect(key,&QLineEdit::textChanged,&dialog,clear);
    connect(version,&QLineEdit::textChanged,&dialog,clear);
    connect(kind,&QComboBox::currentIndexChanged,&dialog,[&]{key->clear();version->clear();updateKeyHint();clear();});
    auto run=[&]{
        rows->setRowCount(0);
        ResultImpactReport report;
        std::string error;
        const ResultVersionRef input{kind->currentData().toString().toStdString(),
                key->text().trimmed().toStdString(),version->text().trimmed().toStdString()};
        if(!service_.queryResultImpact(input,report,error)){
            status->setText(QStringLiteral("查询失败。%1").arg(QString::fromStdString(error)));
            return;
        }
        QString message=QStringLiteral("已登记的下游成果共 %1 个。").arg(report.affected.size());
        if(report.requiresFullReview)message+=QStringLiteral(" 需扩大复核范围。")+QString::fromStdString(report.reason);
        if(report.hasUnversionedInputs)message+=QStringLiteral(" 部分输入登记到了对象，未记录具体版本。");
        status->setText(message);
        rows->setRowCount(static_cast<int>(report.affected.size()));
        int row=0;
        for(const auto& item:report.affected){
            const auto rawKind=QString::fromStdString(item.result.kind);
            const int index=kind->findData(rawKind);
            const QStringList values{item.distance==1?QStringLiteral("直接使用"):
                QStringLiteral("间接使用（%1 层）").arg(item.distance),
                index<0?rawKind:kind->itemText(index),QString::fromStdString(item.result.key),
                QString::fromStdString(item.result.version)};
            for(int column=0;column<values.size();++column)rows->setItem(row,column,new QTableWidgetItem(values[column]));
            ++row;
        }
    };
    connect(query,&QPushButton::clicked,&dialog,run);
    const long long source=selectedSourceId();
    if(source>0)key->setText(QString::number(source));
    else if(currentWellId()>0){kind->setCurrentIndex(kind->findData("well"));key->setText(QString::number(currentWellId()));}
    query->setEnabled(!key->text().isEmpty());
    if(query->isEnabled())run();
    dialog.exec();
}
