#include "../demo/mainwindow.h"
#include "paleo_data/service.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

#include <exception>
#include <iostream>
#include <stdexcept>

using namespace paleo::data;

namespace {
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
T* control(QWidget& owner, const char* name) {
    auto* value = owner.findChild<T*>(name);
    require(value != nullptr, std::string("Missing control: ") + name);
    return value;
}

QString seed(const QString& directory) {
    DataService service;
    std::string error;
    require(service.createProject(directory.toStdString(), "成果关系", error), error);
    WellInfo well;
    well.wellName = "SYN-IMPACT";
    long long id = 0;
    require(service.createWell(well, id, error), error);
    const ResultVersionRef input{"well", std::to_string(id), "rev-1"};
    const ResultVersionRef derived{"local-interpretation", "解释甲", "A"};
    const ResultVersionRef summary{"local-review", "报告乙", "B"};
    require(service.registerResultDependencies(derived, {input}, error), error);
    require(service.registerResultDependencies(summary, {derived}, error), error);
    service.closeProject();
    return QString::number(id);
}

QStringList result(const QTableWidget& rows, const QString& key) {
    for (int row = 0; row < rows.rowCount(); ++row) {
        QStringList fields;
        for (int column = 0; column < rows.columnCount(); ++column) {
            const auto* cell = rows.item(row, column);
            require(cell != nullptr, "Incomplete result row");
            fields.append(cell->text());
        }
        if (fields.value(2) == key) return fields;
    }
    return {};
}

void checkDialog(QDialog& dialog, const QString& well) {
    auto* kind = control<QComboBox>(dialog, "impactKind");
    auto* key = control<QLineEdit>(dialog, "impactKey");
    auto* rows = control<QTableWidget>(dialog, "impactTable");
    auto* query = control<QPushButton>(dialog, "queryImpact");
    auto* form = dialog.findChild<QFormLayout*>();
    require(form && form->rowCount() == 3, "Expected an input type, object key and version");
    auto* version = qobject_cast<QLineEdit*>(form->itemAt(2, QFormLayout::FieldRole)->widget());
    require(version, "Missing input version field");

    const int wellIndex = kind->findData("well");
    require(wellIndex >= 0, "Cannot select wells");
    kind->setCurrentIndex(wellIndex);
    key->setText(well);
    version->setText("rev-1");
    require(query->isEnabled(), "Populated query is disabled");
    query->click();
    require(rows->rowCount() == 2, "Did not show both persisted results");
    require(result(*rows, "解释甲") == QStringList{"直接使用", "local-interpretation", "解释甲", "A"}, "Wrong direct result");
    require(result(*rows, "报告乙") == QStringList{"间接使用（2 层）", "local-review", "报告乙", "B"}, "Wrong indirect result");

    version->setText("rev-2");
    require(rows->rowCount() == 0, "Changing the revision left stale results on screen");
    query->click();
    require(rows->rowCount() == 0, "Unrelated revision reused the old results");
    version->clear();
    query->click();
    require(rows->rowCount() == 2, "Querying all versions failed");

    key->setText("unknown-well");
    require(rows->rowCount() == 0, "Changing the key left stale results on screen");
    key->setText(well);
    version->setText("rev-1");
    query->click();
    require(rows->rowCount() == 2, "Restoring the original input failed");
    const int curveIndex = kind->findData("curve");
    require(curveIndex >= 0, "Cannot select curves");
    kind->setCurrentIndex(curveIndex);
    require(rows->rowCount() == 0 && key->text().isEmpty() && version->text().isEmpty() && !query->isEnabled(),
            "Switching input type retained data or enabled an empty query");
}

void openAndQuery(const QString& project, const QString& well) {
    MainWindow window;
    require(window.openProjectPath(project, false), "Could not open project in the main window");
    window.show();
    auto* action = control<QAction>(window, "resultImpact");
    QToolButton* toolbarButton = nullptr;
    for (auto* button : window.findChildren<QToolButton*>())
        if (button->defaultAction() == action) toolbarButton = button;
    require(toolbarButton && toolbarButton->isEnabled(), "Missing or disabled impact toolbar button");

    bool opened = false;
    std::exception_ptr failure;
    // The real toolbar opens a nested modal loop. Check the visible controls in
    // that loop, then close the dialog before reporting any assertion failure.
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        try {
            require(dialog && dialog->objectName() == "resultImpactDialog", "Wrong modal dialog");
            opened = true;
            checkDialog(*dialog, well);
        } catch (...) {
            failure = std::current_exception();
        }
        if (dialog) dialog->reject();
    });
    toolbarButton->click();
    if (failure) std::rethrow_exception(failure);
    require(opened, "Clicking the toolbar did not open the impact dialog");
}
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    try {
        QTemporaryDir directory;
        require(directory.isValid(), "Could not create test workspace");
        const auto project = directory.filePath("工区");
        const auto well = seed(project);
        openAndQuery(project, well);
        openAndQuery(project, well);
        std::cout << "Toolbar query, direct and transitive results, input changes and project reopen verified\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
