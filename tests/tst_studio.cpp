#include "core/binding.h"
#include "core/can_channels.h"
#include "core/frame_templates.h"
#include "core/modbus_map.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "core/runtime_policy.h"
#include "core/tcp_targets.h"
#include "core/widget_pack.h"
#include "designer/can_signal_editor.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "designer/modbus_point_import_dialog.h"
#include "designer/point_table_model.h"
#include "designer/project_logic_workspace.h"
#include "designer/property_editor.h"
#include "designer/widget_palette.h"
#include "player/player_window.h"
#include "runtime/app_dialog.h"
#include "runtime/data_recorder.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/fault_recorder.h"
#include "runtime/fault_recorder_view.h"
#include "runtime/history_store.h"
#include "runtime/point_simulator.h"
#include "runtime/recipe_manager.h"
#include "runtime/recipe_manager_view.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/ui_helpers.h"
#include "studio/ai_assistant_panel.h"
#include "studio/ai_service.h"
#include "studio/designer_page.h"
#include "studio/export_service.h"
#include "studio/main_window.h"
#include "studio/preview_page.h"
#include "studio/project_data_page.h"
#include "studio/project_recovery.h"
#include "studio/update_controller.h"

#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/RealtimePlotWidget.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QMimeData>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QSortFilterProxyModel>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QClipboard>
#include <QtGui/QDropEvent>
#include <QtTest/QAbstractItemModelTester>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSlider>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QTreeWidget>

#include <cstdio>
#include <memory>

using namespace fhmi;

namespace {

constexpr auto classicDbc = "BO_ 256 Drive: 8 ECU\n SG_ Speed : 0|8@1+ (1,0) [0|255] \"\" ECU\n";
constexpr auto fdDbc = "BO_ 256 Diagnostics: 12 ECU\n SG_ Code : 64|8@1+ (1,0) [0|255] \"\" ECU\n";

bool writeFixture(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QJsonObject card(const QJsonObject &props)
{
    return {{"id", "can"}, {"type", "CanConfigCard"}, {"properties", props}};
}

QTreeWidgetItem *groupNode(QTreeWidget *tree, const QString &name)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto *node = tree->topLevelItem(i);
        if (node->data(0, Qt::UserRole).toStringList() == QStringList{"group", name})
            return node;
    }
    return nullptr;
}

void inModbusDialog(QWidget *host, const QString &name, std::function<void(AppDialog *)> inspect)
{
    QTimer::singleShot(0, host, [host, name, inspect] {
        auto *dialog = host->window()->findChild<AppDialog *>(name);
        QVERIFY(dialog);
        QTimer::singleShot(6000, dialog, &QDialog::reject);
        inspect(dialog);
    });
}

void chooseMapFile(QWidget *parent, const QString &path, const QString &filter = {})
{
    QTimer::singleShot(0, parent, [path, filter] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        QTimer::singleShot(4000, dialog, &QDialog::reject);
        if (!filter.isEmpty())
            dialog->selectNameFilter(filter);
        const QFileInfo file(path);
        dialog->setDirectory(file.absolutePath());
        dialog->selectFile(file.fileName());
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
    });
}
} // namespace

class TestStudio : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settings;

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // Arm the timeout before a test callback looks up the dialog. A failed lookup
        // must also unwind exec(), including for Fluent dialogs embedded in a window.
        if (event->type() == QEvent::ShowToParent) {
            if (auto *dialog = qobject_cast<QDialog *>(watched); dialog && dialog->isModal())
                QTimer::singleShot(15000, dialog, &QDialog::reject);
        }
        return QObject::eventFilter(watched, event);
    }

  private slots:
    void initTestCase()
    {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
        qApp->installEventFilter(this);
        QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI Tests"));
        QVERIFY(m_settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        EndpointOverrides::setBaseDirForTest(m_settings.path());
        QStandardPaths::setTestModeEnabled(true);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        UpdateController::setCheckAtStartup(false);
        Q_INIT_RESOURCE(fluentqtwidgets);
    }

    void projectPointDecimalsCanBeEditedAndUndone()
    {
        QTemporaryDir dir;
        Project project;
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Pressure"}, {"expression", "12.3"}},
                                               QJsonObject{{"name", "Batch"}, {"initialValue", "0012"}}}}};
        const auto path = dir.filePath("precision.uidp");
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));

        DesignerPage designer;
        designer.resize(1280, 840);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *workspace = designer.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        workspace->open("points", "Pressure");
        auto *places = workspace->findChild<FluentQt::ComboBox *>("pointDecimals");
        QVERIFY(places && !places->isHidden());
        QCOMPARE(places->currentData().toInt(), -1);
        places->setCurrentIndex(places->findData(2));
        const auto currentPoint = [&] { return findDataPoint(designer.snapshot().logic, "Pressure"); };
        QCOMPARE(currentPoint().value("decimals").toInt(-1), 2);
        places->setCurrentIndex(places->findData(-1));
        QVERIFY(!currentPoint().contains("decimals"));
        designer.undo();
        QCOMPARE(places->currentData().toInt(), 2);
        QVERIFY2(designer.snapshot().saveForEditing(path, &error), qPrintable(error));
        QVERIFY2(Project::load(path, &project, &error), qPrintable(error));
        QCOMPARE(dataPointDecimals(findDataPoint(project.logic, "Pressure")), 2);
        workspace->open("points", "Batch");
        QVERIFY(places->isHidden());
    }

    void projectDataFloatingFieldRepairAndSave()
    {
        QTemporaryDir dir;
        Project project;
        const auto tabs = [](const QString &id, QJsonObject child) {
            child.insert("tabIndex", 1);
            return QJsonObject{{"id", id}, {"type", "TabWidget"},
                {"geometry", QJsonObject{{"x", 0}, {"y", 0}, {"w", 520}, {"h", 390}}},
                {"properties", QJsonObject{{"tabNames", "First\nSecond"}, {"currentTab", 0}}},
                {"children", QJsonArray{child}}};
        };
        project.widgets = {tabs("outer", tabs("inner", {{"id", "toggleSwitch1"}, {"type", "ToggleSwitch"},
            {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "HMI.B4b4"}}}}))};
        QJsonArray points;
        for (int i = 0; i < 60; ++i)
            points.append(QJsonObject{{"name", QStringLiteral("IO.%1").arg(i)}, {"initialValue", i},
                                      {"group", i % 2 ? "B" : "A"}});
        project.logic = {{"points", points}};
        const auto path = dir.filePath("repair.uidp");
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));
        MainWindow main;
        main.resize(1500, 900);
        main.show();
        main.openProject(path);
        auto *designer = main.designer();
        auto *data = main.findChild<ProjectDataPage *>("data");
        QVERIFY(data);
        auto *workspace = data->workspace();
        QCOMPARE(main.currentRouteKey(), "design");
        QCOMPARE(main.stackedWidget()->indexOf(data), main.stackedWidget()->indexOf(designer) + 1);
        QCOMPARE(main.stackedWidget()->indexOf(main.preview()), main.stackedWidget()->indexOf(data) + 1);
        designer->findChild<QPushButton *>("projectLogicButton")->click();
        QTRY_COMPARE(main.currentRouteKey(), "data");
        QVERIFY(main.switchTo("preview"));
        QTRY_COMPARE(main.currentRouteKey(), "preview");
        designer->findChild<PropertyEditor *>()->editProjectLogic();
        QTRY_COMPARE(main.currentRouteKey(), "data");

        auto *table = workspace->findChild<FluentQt::TableView *>("projectDataPoints");
        QCOMPARE(table->horizontalHeader()->sectionResizeMode(PointTableModel::Source), QHeaderView::Stretch);
        QCOMPARE(table->columnWidth(PointTableModel::Mode), 112);
        QTRY_VERIFY(table->columnWidth(PointTableModel::Source) >= 120 && table->horizontalScrollBar()->maximum() == 0);
        QAbstractItemModelTester source(static_cast<QSortFilterProxyModel *>(table->model())->sourceModel(),
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);
        QAbstractItemModelTester proxy(table->model(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto *groups = workspace->findChild<QTreeWidget *>("pointGroups");
        auto *search = workspace->findChild<QLineEdit *>("pointSearch");
        auto *unit = workspace->findChild<QLineEdit *>("pointUnit");
        workspace->open("points", "IO.0");
        unit->setText("V");
        groups->setCurrentItem(groupNode(groups, "B"));
        QCOMPARE(table->model()->rowCount(), 30);
        workspace->open("points", "IO.1");
        unit->setText("mA");
        const auto beforeFloat = designer->snapshot().toJson();
        auto *toggle = workspace->findChild<QPushButton *>("toggleProjectLogicWindow");
        toggle->click();
        QTRY_COMPARE(main.currentRouteKey(), "design");
        QCOMPARE(data->objectName(), "data");
        QPointer<FluentQt::FluentWidget> floating = qobject_cast<FluentQt::FluentWidget *>(workspace->window());
        QVERIFY(floating && floating->parent() == nullptr && floating->isVisible() && !floating->isModal());
        QCOMPARE(floating->objectName(), "projectLogicFloatingWindow");
        floating->showMinimized();
        designer->findChild<PropertyEditor *>()->editProjectLogic();
        QVERIFY(!floating->isMinimized());
        QCOMPARE(workspace->window(), floating.data());
        QVERIFY(main.switchTo("data"));
        data->findChild<QPushButton *>("showProjectLogicWindow")->click();
        QCOMPARE(workspace->window(), floating.data());
        QCOMPARE(table->selectionModel()->selectedRows().first().data(Qt::UserRole).toString(), "IO.1");
        QTRY_COMPARE(QApplication::activeWindow(), floating.data());
        unit->setFocus();
        QTRY_VERIFY(unit->hasFocus());
        unit->selectAll();
        QTest::keyClicks(unit, "millivolt");
        const auto after = designer->snapshot().toJson();
        QVERIFY(after != beforeFloat);
        QSignalSpy revisions(designer, &DesignerPage::projectRevised);
        QTest::keyClick(unit, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(designer->snapshot().toJson(), beforeFloat);
        QCOMPARE(revisions.size(), 1);
        QTest::keyClick(unit, Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(designer->snapshot().toJson(), after);
        QCOMPARE(revisions.size(), 2);
        QTest::keyClick(unit, Qt::Key_Z, Qt::ControlModifier);
        QTest::keyClick(unit, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(designer->snapshot().toJson(), after);
        QCOMPARE(revisions.size(), 4);
        QSignalSpy saved(designer, &DesignerPage::notify);
        QTest::keyClick(unit, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(saved.size(), 1);
        QVERIFY(!designer->isModified());
        Project reloaded;
        QVERIFY2(Project::loadForEditing(path, &reloaded, &error), qPrintable(error));
        QCOMPARE(reloaded.toJson(), after);

        search->setText("IO.");
        table->selectRow(8);
        table->selectionModel()->select(table->model()->index(12, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        table->verticalScrollBar()->setValue(5);
        const int scroll = table->verticalScrollBar()->value();
        const auto selected = table->selectionModel()->selectedRows();
        QVERIFY(floating->close());
        QTRY_VERIFY(floating.isNull());
        QCOMPARE(data->workspace(), workspace);
        QVERIFY(data->isAncestorOf(workspace));
        QTRY_COMPARE(main.currentRouteKey(), "data");
        QTRY_COMPARE(QApplication::activeWindow(), &main);
        QCOMPARE(table->selectionModel()->selectedRows(), selected);
        QCOMPARE(table->verticalScrollBar()->value(), scroll);
        QCOMPARE(search->text(), "IO.");
        QCOMPARE(groups->currentItem(), groupNode(groups, "B"));

        toggle->click();
        floating = qobject_cast<FluentQt::FluentWidget *>(workspace->window());
        QVERIFY(floating);
        workspace->open("points", "IO.3");
        unit->setText("deg");
        QTimer::singleShot(0, &main, [&] {
            auto *confirm = main.findChild<FluentQt::MessageBox *>();
            QVERIFY(confirm);
            confirm->cancelButton()->click();
        });
        QVERIFY(!main.close());
        QVERIFY(floating && floating->isVisible() && floating->isAncestorOf(workspace));
        workspace->findChild<QPushButton *>("projectIssuesToggle")->click();
        auto *issues = workspace->findChild<QTreeWidget *>("projectIssues");
        QCOMPARE(issues->topLevelItemCount(), 1);
        QVERIFY(issues->currentItem()->text(1).contains("HMI.B4b4"));
        workspace->findChild<QPushButton *>("revealIssueWidget")->click();
        QTRY_COMPARE(main.currentRouteKey(), "design");
        QTRY_COMPARE(QApplication::activeWindow(), &main);
        auto *scene = designer->findChild<DesignScene *>();
        QCOMPARE(scene->selectedCanvasItems().size(), 1);
        QCOMPARE(scene->selectedCanvasItems().first()->widgetId(), "toggleSwitch1");
        for (const auto &id : {"outer", "inner"}) {
            QCOMPARE(scene->findItem(id)->editorPage(), 1);
            QCOMPARE(scene->findItem(id)->propertyValue("currentTab").toInt(-1), 0);
        }
        QVERIFY(scene->findItem("toggleSwitch1")->isVisible());
        designer->findChild<PropertyEditor *>()->editProjectLogic();
        const auto beforeRepair = designer->snapshot().toJson();
        workspace->findChild<QPushButton *>("createMissingPoint")->click();
        QCOMPARE(issues->topLevelItemCount(), 0);
        QCOMPARE(table->selectionModel()->selectedRows().first().data(Qt::UserRole).toString(), "HMI.B4b4");
        QCOMPARE(workspace->findChild<QLineEdit *>("pointName")->text(), "HMI.B4b4");
        const auto repaired = designer->snapshot().toJson();
        QVERIFY2(Project::validate(repaired, &error), qPrintable(error));
        designer->undo();
        QCOMPARE(designer->snapshot().toJson(), beforeRepair);
        QCOMPARE(issues->topLevelItemCount(), 1);
        designer->redo();
        QCOMPARE(designer->snapshot().toJson(), repaired);
        QVERIFY(designer->save());
        QVERIFY2(Project::load(path, &reloaded, &error), qPrintable(error));
        QCOMPARE(reloaded.toJson(), repaired);
        workspace->open("points", "HMI.B4b4");
        auto *group = workspace->findChild<FluentQt::EditableComboBox *>("pointGroup");
        QVERIFY(group);
        QTRY_COMPARE(QApplication::activeWindow(), floating.data());
        group->setFocus();
        QTRY_VERIFY(group->hasFocus());
        group->selectAll();
        QTest::keyClicks(group, "Maintenance");
        QTest::keyClick(group, Qt::Key_S, Qt::ControlModifier);
        QVERIFY2(Project::load(path, &reloaded, &error), qPrintable(error));
        QCOMPARE(dataPointGroup(findDataPoint(reloaded.logic, "HMI.B4b4")), QStringLiteral("Maintenance"));
        QVERIFY(main.close());
        QVERIFY(floating.isNull());
    }

    void teardownWithFocusedDesignerAndDetachedWorkspace()
    {
        auto designer = std::make_unique<DesignerPage>();
        ProjectDataPage data(designer.get(), nullptr);
        data.detach();
        auto *workspace = data.workspace();
        QPointer<QWidget> floating = workspace->window();
        QVERIFY(floating != &data);

        designer->show();
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(designer.get());)
        auto *field = designer->findChild<WidgetPalette *>()->findChild<QLineEdit *>();
        QVERIFY(field);
        field->setFocus();
        designer->applyProjectEdit([](Project &project) {
            project.logic.insert("points", QJsonArray{QJsonObject{{"name", "Speed"}, {"initialValue", 0}}});
        }, "point.Speed");
        auto *table = workspace->findChild<QTableView *>("projectDataPoints");
        QCOMPARE(table->model()->rowCount(), 1);
        QTRY_VERIFY(field->hasFocus());
        designer.reset();

        workspace->refresh();
        QCOMPARE(table->model()->rowCount(), 0);
        workspace->findChild<QPushButton *>("addPoint")->click();
        QCOMPARE(table->model()->rowCount(), 0);
        QSignalSpy showData(&data, &ProjectDataPage::showDataRequested);
        data.shutdown();
        QVERIFY(floating.isNull());
        QCOMPARE(workspace->parentWidget(), &data);
        QCOMPARE(showData.count(), 0);
    }

    void pointGroupsBatchAndReferenceDeletion()
    {
        QTemporaryDir dir;
        Project p;
        p.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "IO.B2b5"}, {"initialValue", 1}, {"group", "PLC"}},
            QJsonObject{{"name", "IO.B2b8"}, {"initialValue", 2}},
            QJsonObject{{"name", "Point009"}, {"expression", "T['IO.B2b5'] + 1"}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "high"}, {"condition", "T['IO.B2b5'] > 5"}}}}};
        p.widgets = {QJsonObject{{"id", "readout"}, {"type", "NumericDisplay"},
            {"binding", QJsonObject{{"parseMode", ParseMode::DataPoint}, {"key", "IO.B2b5"}}}}};
        QString error;
        const auto path = dir.filePath("groups.uidp");
        QVERIFY2(p.save(path, &error), qPrintable(error));
        DesignerPage designer;
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        auto *tree = w->findChild<QTreeWidget *>("pointGroups");
        auto *table = w->findChild<QTableView *>("projectDataPoints");
        QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("全部 (3)"));
        const auto action = [w](const char *name) { return w->findChild<QPushButton *>(name); };
        const auto groupDialog = [&](const char *button, const QString &name) {
            QTimer::singleShot(0, w, [&] {
                auto *edit = w->window()->findChild<FluentQt::EditableComboBox *>("groupDialogValue");
                QVERIFY(edit);
                edit->setCurrentText(name);
                w->window()->findChild<AppDialog *>()->yesButton()->click();
            });
            action(button)->click();
        };
        groupDialog("newPointGroup", "New group");
        QVERIFY(dataPointGroups(designer.snapshot().logic).contains("New group"));
        QCOMPARE(table->model()->rowCount(), 0);
        groupDialog("renamePointGroup", "Empty");
        QCOMPARE(tree->currentItem(), groupNode(tree, "Empty"));
        tree->setCurrentItem(groupNode(tree, "PLC"));
        const auto preMerge = designer.snapshot().toJson();
        groupDialog("renamePointGroup", "Empty");
        QCOMPARE(dataPointGroup(findDataPoint(designer.snapshot().logic, "IO.B2b5")), "Empty");
        QVERIFY(!groupNode(tree, "PLC"));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), preMerge);
        designer.redo();
        tree->setCurrentItem(groupNode(tree, "Empty"));
        action("deletePointGroup")->click();
        QVERIFY(dataPointGroup(findDataPoint(designer.snapshot().logic, "IO.B2b5")).isEmpty());
        QVERIFY(!groupNode(tree, "Empty"));
        tree->setCurrentItem(tree->topLevelItem(0));
        w->open("points", "IO.B2b5");
        table->selectionModel()->select(table->model()->index(2, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 2);
        const auto original = designer.snapshot().toJson();
        action("clonePoints")->click();
        const auto clones = designer.snapshot();
        QVERIFY(dataPointNames(clones.logic).contains("IO.B2b6"));
        QVERIFY(dataPointNames(clones.logic).contains("Point010"));
        QCOMPARE(table->selectionModel()->selectedRows().size(), 2);
        groupDialog("assignPointGroup", "Cloned");
        QCOMPARE(dataPointGroup(findDataPoint(designer.snapshot().logic, "Point010")), "Cloned");
        QCOMPARE(dataPointGroup(findDataPoint(designer.snapshot().logic, "IO.B2b6")), "Cloned");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), clones.toJson());
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        const auto remove = [&](bool replace, bool includeFormula = false) {
            w->open("points", "IO.B2b5");
            if (includeFormula)
                table->selectionModel()->select(table->model()->index(2, 0),
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
            QTimer::singleShot(0, w, [&] {
                auto *dialog = w->window()->findChild<AppDialog *>("pointDeletionImpact");
                QVERIFY(dialog);
                const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
                auto *refs = dialog->findChild<QTableWidget *>("pointDeletionImpactReferences");
                QCOMPARE(refs->rowCount(), includeFormula ? 2 : 3);
                if (replace) {
                    auto *target = dialog->findChild<FluentQt::ComboBox *>("replacementPoint");
                    QCOMPARE(target->findText("IO.B2b5"), -1);
                    if (includeFormula)
                        QCOMPARE(target->findText("Point009"), -1);
                    target->setCurrentText("IO.B2b8");
                    dialog->yesButton()->click();
                } else {
                    dialog->findChild<QPushButton *>("deleteKeepReferences")->click();
                }
            });
            action("deletePoints")->click();
        };
        remove(true);
        const auto replaced = designer.snapshot();
        QCOMPARE(dataPointNames(replaced.logic).count("IO.B2b8"), 1);
        QVERIFY(findDataPoint(replaced.logic, "IO.B2b5").isEmpty());
        QCOMPARE(collectDataPointReferences(replaced, "IO.B2b8").size(), 3);
        QVERIFY2(Project::validate(replaced.toJson(), &error), qPrintable(error));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        remove(false);
        QCOMPARE(collectProjectIssues(designer.snapshot()).size(), 3);
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        remove(true, true);
        const auto batch = designer.snapshot();
        QCOMPARE(dataPointNames(batch.logic), QStringList{"IO.B2b8"});
        QCOMPARE(collectDataPointReferences(batch, "IO.B2b8").size(), 2);
        QVERIFY2(Project::validate(batch.toJson(), &error), qPrintable(error));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
    }

    void topologyBatchReferencesAndRevisions()
    {
        QTemporaryDir dir;
        Project p;
        const auto tcp = QJsonObject{{"id", "tcp"}, {"type", "TcpConfigCard"},
            {"properties", QJsonObject{{"tcpTargets", QJsonArray{
                QJsonObject{{"name", "Station"}, {"host", "PLC.Example"}, {"port", 502}}}}}}};
        const QString endpoint = "plc.example:502";
        p.widgets = {tcp, card({{"canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}, {"name", "Drive"}}}}}),
            QJsonObject{{"id", "trace"}, {"type", "RealtimeChart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::DataPoint}, {"_curve_0_key", "Speed"}}}}};
        const QJsonObject speed{{"name", "Speed"}, {"binding", QJsonObject{{"sourceCardId", "tcp"}, {"key", "rpm"}}}};
        p.logic = {{"points", QJsonArray{speed, QJsonObject{{"name", "Offset"}, {"initialValue", 1}},
            QJsonObject{{"name", "Sum"}, {"expression", "T['Speed'] + T['Offset']"}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "Fast"}, {"condition", "T['Sum'] > 3"}}}},
            {"rules", QJsonArray{QJsonObject{{"id", "r"}, {"name", "Reset"}, {"trigger", "startup"},
                {"actions", QJsonArray{QJsonObject{{"kind", "setParameter"}, {"target", "Offset"}, {"expression", "0"}}}}}}}};
        const auto path = dir.filePath("topology.uidp");
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1360, 840);
        designer.show();
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(&designer);)
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        auto *view = w->findChild<QTableView *>("projectDataPoints");
        auto *tree = w->findChild<QTreeWidget *>("pointGroups");
        auto *search = w->findChild<QLineEdit *>("pointSearch");
        auto *mode = w->findChild<FluentQt::ComboBox *>("pointNavigationMode");
        mode->setCurrentIndex(1);
        const auto selectNode = [&](const QStringList &key) {
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->data(0, Qt::UserRole).toStringList() == key) {
                    tree->setCurrentItem(*it);
                    return;
                }
            QFAIL(qPrintable(key.join('/')));
        };
        selectNode({"card", "tcp", endpoint});
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(view->model()->index(0, 1).data().toString(), "Speed");
        selectNode({"card", "can", "CAN0"});
        QCOMPARE(view->model()->rowCount(), 0);
        w->findChild<QPushButton *>("addPoint")->click();
        const auto created = findDataPoint(designer.snapshot().logic, "Point1").value("binding").toObject();
        QCOMPARE(created.value("sourceCardId").toString(), "can");
        QCOMPARE(created.value("sourceEndpoint").toString(), "CAN0");
        designer.undo();

        selectNode({"all"});
        search->setText("RPM");
        QCOMPARE(view->model()->rowCount(), 1);
        search->clear();
        view->selectRow(0);
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        const auto beforeBatch = designer.snapshot().toJson();
        w->findChild<QLineEdit *>("batchUnit")->setText("Hz");
        w->findChild<QSpinBox *>("batchStaleAfterMs")->setValue(250);
        w->findChild<QPushButton *>("applyPointBatch")->click();
        QCOMPARE(findDataPoint(designer.snapshot().logic, "Speed").value("staleAfterMs").toInt(), 250);
        const auto offset = findDataPoint(designer.snapshot().logic, "Offset");
        QCOMPARE(offset.value("unit").toString(), "Hz");
        QVERIFY(!offset.contains("staleAfterMs"));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), beforeBatch);

        // Use the table's real MIME payload to move both selected points to a business group.
        mode->setCurrentIndex(0);
        designer.applyProjectEdit([](Project &p) { p.logic.insert("dataPointGroups", QJsonArray{"Plant"}); });
        view->selectionModel()->select(view->model()->index(0, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        const auto beforeDrop = designer.snapshot().toJson();
        std::unique_ptr<QMimeData> mime(view->model()->mimeData(view->selectionModel()->selectedIndexes()));
        const auto payload = QJsonDocument::fromJson(mime->data(PointTableModel::MimeType)).array();
        QCOMPARE(payload.size(), 2);
        QVERIFY(payload.contains("Speed") && payload.contains("Offset"));
        auto *target = groupNode(tree, "Plant");
        QVERIFY(target);
        tree->doItemsLayout();
        QTRY_COMPARE(tree->itemAt(tree->visualItemRect(target).center()), target);
        const auto position = tree->visualItemRect(target).center();
        QDragEnterEvent enter(QPointF(position), Qt::CopyAction, mime.get(), Qt::LeftButton, {});
        QApplication::sendEvent(tree->viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(position, Qt::CopyAction, mime.get(), Qt::LeftButton, {});
        QApplication::sendEvent(tree->viewport(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(dataPointGroup(findDataPoint(designer.snapshot().logic, "Speed")), "Plant");
        QCOMPARE(dataPointGroup(findDataPoint(designer.snapshot().logic, "Offset")), "Plant");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), beforeDrop);

        auto *links = w->findChild<QListWidget *>("pointReferences");
        const auto follow = [&](const QString &contains) {
            const auto items = links->findItems(contains, Qt::MatchContains);
            QVERIFY(!items.isEmpty());
            emit links->itemClicked(items.first());
        };
        w->open("points", "Speed");
        follow("Sum");
        QCOMPARE(w->findChild<QLineEdit *>("pointName")->text(), "Sum");
        auto *trialPanel = w->findChild<QWidget *>("pointExpressionTrial");
        auto *trial = trialPanel->findChild<QTableWidget *>("expressionTrialInputs");
        QCOMPARE(trial->rowCount(), 2);
        for (int i = 0; i < trial->rowCount(); ++i)
            trial->item(i, 1)->setText("4");
        QVERIFY(trialPanel->findChild<QLabel *>("expressionTrialResult")->text().endsWith("8"));
        follow("Fast");
        auto *segments = w->findChild<FluentQt::SegmentedWidget *>("projectLogicTabs");
        QCOMPARE(segments->currentItem(), "alarms");
        QCOMPARE(w->findChild<QLineEdit *>("alarmId")->text(), "Fast");
        w->open("points", "Offset");
        follow("Reset");
        QCOMPARE(segments->currentItem(), "rules");
        QCOMPARE(w->findChild<QTableWidget *>("projectAutomationRules")->currentRow(), 0);
        w->open("points", "Speed");
        follow("trace");
        QCOMPARE(designer.findChild<DesignScene *>()->selectedCanvasItems().first()->widgetId(), "trace");

        designer.findChild<PropertyEditor *>()->editProjectLogic();
        w->open("points", "Offset");
        auto *unit = w->findChild<QLineEdit *>("pointUnit");
        unit->setFocus();
        QTRY_VERIFY(unit->hasFocus());
        auto patched = designer.snapshot();
        auto points = patched.logic.value("points").toArray();
        points.append(QJsonObject{{"name", "AI"}, {"initialValue", 7}});
        patched.logic.insert("points", points);
        emit designer.findChild<AiAssistantPanel *>()->applyProjectRequested(patched, {});
        QCOMPARE(view->model()->rowCount(), 4);
        QVERIFY(unit->hasFocus());
        QCOMPARE(w->findChild<QLineEdit *>("pointName")->text(), "Offset");
        designer.undo();
        QCOMPARE(view->model()->rowCount(), 3);
        QVERIFY(unit->hasFocus());
    }

    void templateTransactionsAndPropertyKeyRemoval()
    {
        QTemporaryDir dir;
        Project p;
        const QString id = "wire";
        p.frameTemplates.insert(id, FrameTemplates::Entry{"Packet", {"hex", {{"header", "AA"}, {"footer", "FF"},
            {"fields", QJsonArray{QJsonValue(QJsonArray{"rpm", 1, 1, "uint8"})}}}}, {}}.toJson());
        p.serial.insert(FrameTemplates::ReceiveId, id);
        p.widgets = {QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"}},
            QJsonObject{{"id", "display"}, {"type", "NumericDisplay"}, {"binding", QJsonObject{{"key", "rpm"}}}}};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "Speed"}, {"binding", QJsonObject{{"key", "rpm"}}}}}}};
        const auto path = dir.filePath("frames.uidp");
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        QVERIFY(designer.openProject(path));
        auto *manage = designer.findChild<QPushButton *>("project.receiveTemplate.manage");
        QVERIFY(manage);
        manage->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        QVERIFY(w);
        QCOMPARE(w->findChild<FluentQt::SegmentedWidget *>("projectLogicTabs")->currentItem(), "frames");
        auto *library = w->findChild<QTableWidget *>("projectFrameTemplates");
        QCOMPARE(library->item(library->currentRow(), 0)->data(Qt::UserRole).toString(), id);
        const auto before = designer.snapshot().toJson();
        QTimer::singleShot(0, w, [&] {
            auto *frame = w->window()->findChild<AppDialog *>("receiveFrameFormatEditor");
            QVERIFY(frame);
            const auto close = qScopeGuard([frame] { if (frame->isVisible()) frame->reject(); });
            auto *fields = frame->findChild<QTableWidget *>("receiveFrameFields");
            QVERIFY(fields);
            const auto rpm = fields->findItems("rpm", Qt::MatchExactly);
            QVERIFY(!rpm.isEmpty());
            fields->setCurrentCell(rpm.first()->row(), 0);
            QPushButton *edit = nullptr;
            for (auto *button : frame->findChildren<QPushButton *>())
                if (button->text() == QStringLiteral("编辑所选") && button->isVisible()) edit = button;
            QVERIFY(edit);
            QTimer::singleShot(0, w, [&] {
                auto *field = w->window()->findChild<AppDialog *>("receiveFieldEditor");
                QVERIFY(field);
                field->findChild<QLineEdit *>("receiveFieldName")->setText("speed");
                field->yesButton()->click();
            });
            edit->click();
            QTimer::singleShot(0, w, [&] {
                auto *impact = w->window()->findChild<AppDialog *>("frameTemplateImpact");
                QVERIFY(impact);
                impact->yesButton()->click();
            });
            frame->yesButton()->click();
        });
        w->findChild<QPushButton *>("editProjectFrameTemplate")->click();
        auto changed = designer.snapshot();
        QCOMPARE(findDataPoint(changed.logic, "Speed").value("binding").toObject().value("key").toString(), "speed");
        auto *scene = designer.findChild<DesignScene *>();
        QCOMPARE(scene->findItem("display")->binding().value("key").toString(), "speed");
        QCOMPARE(changed.receiveFormat().settings.value("fields").toArray().first().toArray().first().toString(), "speed");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), before);
        designer.redo();
        QCOMPARE(designer.snapshot().toJson(), changed.toJson());

        QTimer::singleShot(0, w, [&] {
            auto *frame = w->window()->findChild<AppDialog *>("receiveFrameFormatEditor");
            QVERIFY(frame);
            frame->findChild<QLineEdit *>("frameTemplateName")->setText("Spare");
            frame->yesButton()->click();
        });
        w->findChild<QPushButton *>("addProjectFrameTemplate")->click();
        QCOMPARE(library->rowCount(), 2);
        const auto added = designer.snapshot().toJson();
        w->findChild<QPushButton *>("removeProjectFrameTemplate")->click();
        QCOMPARE(designer.snapshot().toJson(), changed.toJson());
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), added);
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), changed.toJson());

        const auto endpoints = [&](bool add) {
            designer.applyProjectEdit([&](Project &latest) {
                for (auto entry : latest.widgets) {
                    auto widget = entry.toObject();
                    if (widget.value("id") != "display") continue;
                    auto props = widget.value("properties").toObject();
                    props.insert("sourceEndpoint", add ? QJsonValue("OldSource") : QJsonValue(QJsonValue::Undefined));
                    props.insert("commandEndpoint", add ? QJsonValue("OldCommand") : QJsonValue(QJsonValue::Undefined));
                    widget.insert("properties", props);
                    entry = widget;
                }
            });
        };
        endpoints(true);
        QCOMPARE(scene->findItem("display")->properties().value("commandEndpoint").toString(), "OldCommand");
        const auto withEndpoints = designer.snapshot().toJson();
        endpoints(false);
        for (const auto &key : {"sourceEndpoint", "commandEndpoint"})
            QVERIFY(!scene->findItem("display")->properties().contains(key));
        QCOMPARE(designer.snapshot().toJson(), changed.toJson());
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), withEndpoints);
    }

    void issueNavigationAndFilteredRules()
    {
        QTemporaryDir dir;
        Project project;
        auto rule = [](const QString &name, const QString &condition) {
            return QJsonObject{{"name", name}, {"trigger", "conditionRising"}, {"condition", condition},
                {"actions", QJsonArray{QJsonObject{{"kind", "setParameter"}, {"target", "A"}, {"expression", "0"}}}}};
        };
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "A"}, {"initialValue", true}},
            QJsonObject{{"name", "Fault"}, {"expression", "T['missing']"}, {"group", "Logic"}}}},
            {"alarms", QJsonArray{QJsonObject{{"id", "Trip"}, {"condition", "T['missing']"}, {"level", 3}}}},
            {"rules", QJsonArray{rule("First", "True"), rule("Second", "T['missing']")}}};
        QString error;
        const auto path = dir.filePath("issues.uidp");
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1360, 840);
        designer.show();
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(&designer);)
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        auto *tabs = w->findChild<FluentQt::SegmentedWidget *>("projectLogicTabs");
        auto *issues = w->findChild<QTreeWidget *>("projectIssues");
        w->findChild<QPushButton *>("projectIssuesToggle")->click();
        auto *query = w->findChild<QLineEdit *>("pointSearch");
        query->setText("No match");
        const auto followIssue = [&](const QString &owner) {
            auto rows = issues->findItems(owner, Qt::MatchExactly);
            QVERIFY(!rows.isEmpty());
            issues->setCurrentItem(rows.first());
            emit issues->itemClicked(rows.first(), 1);
        };
        followIssue("Fault");
        QVERIFY(query->text().isEmpty());
        auto *expression = w->findChild<QLineEdit *>("pointExpression");
        QTRY_VERIFY(expression->hasFocus());
        expression->setText("T['A']");
        w->open("alarms");
        auto *alarmSearch = w->findChild<QLineEdit *>("alarmSearch");
        alarmSearch->setText("No match");
        w->findChild<FluentQt::ComboBox *>("alarmFilterLevel")->setCurrentIndex(1);
        w->open("points");
        followIssue("Trip");
        QCOMPARE(tabs->currentItem(), "alarms");
        QVERIFY(alarmSearch->text().isEmpty());
        auto *condition = w->findChild<QLineEdit *>("alarmCondition");
        QTRY_VERIFY(condition->hasFocus());
        condition->setText("T['A']");
        QCOMPARE(issues->topLevelItemCount(), 1);
        alarmSearch->setText("Trip");
        w->open("alarms", "Trip");
        QCOMPARE(alarmSearch->text(), "Trip");
        w->open("points");
        QTimer::singleShot(0, w, [&] {
            auto *dialog = w->window()->findChild<AppDialog *>("automationRuleDialog");
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
            auto *field = dialog->findChild<QLineEdit *>("automationRuleCondition");
            QVERIFY(field);
            QTRY_VERIFY(field->hasFocus());
            field->setText("T['A']");
            designer.applyProjectEdit([](Project &latest) {
                editLogicEntry(latest, "rules", "name", "Second", [](QJsonObject &r) { r.insert("custom", 12); });
            });
            dialog->yesButton()->click();
        });
        followIssue("Second");
        QCOMPARE(tabs->currentItem(), "rules");
        QCOMPARE(issues->topLevelItemCount(), 0);
        QCOMPARE(designer.snapshot().logic.value("rules").toArray().last().toObject().value("custom").toInt(), 12);
        QVERIFY2(Project::validate(designer.snapshot().toJson(), &error), qPrintable(error));

        auto *search = w->findChild<QLineEdit *>("ruleSearch");
        auto *table = w->findChild<FluentQt::TableWidget *>("projectAutomationRules");
        search->setText("Second");
        w->open("rules", "Second");
        QCOMPARE(search->text(), "Second");
        QCOMPARE(table->rowCount(), 1);
        table->setCurrentCell(0, 1);
        const auto before = designer.snapshot().toJson();
        static_cast<QCheckBox *>(editorTableCell(table, 0, 0))->setChecked(false);
        auto rules = designer.snapshot().logic.value("rules").toArray();
        QVERIFY(rules.first().toObject().value("enabled").toBool(true));
        QVERIFY(!rules.last().toObject().value("enabled").toBool(true));
        w->findChild<QPushButton *>("moveRuleUp")->click();
        QCOMPARE(designer.snapshot().logic.value("rules").toArray().first().toObject().value("name").toString(), "Second");
        designer.undo();
        QCOMPARE(designer.snapshot().logic.value("rules").toArray(), rules);
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), before);
        w->findChild<QPushButton *>("removeAutomationRule")->click();
        QCOMPARE(table->rowCount(), 0);
        QCOMPARE(designer.snapshot().logic.value("rules").toArray().first().toObject().value("name").toString(), "First");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), before);
    }

    void openPreviewSampleAndSaveAsWhileDetached()
    {
        QTemporaryDir original, moved;
        Project project;
        project.widgets = {QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"}},
                           QJsonObject{{"id", "image"}, {"type", "ImageDisplay"}, {"properties", QJsonObject{{"imagePath", "panel.png"}}}}};
        const auto path = original.filePath("test.uidp");
        const auto next = moved.filePath("moved.uidp");
        QString error;
        QVERIFY2(project.save(path, &error), qPrintable(error));
        MainWindow main;
        main.resize(1280, 800);
        main.show();
        auto *designer = main.designer();
        main.openProject(path);
        auto *data = main.findChild<ProjectDataPage *>("data");
        data->open();
        auto *w = data->workspace();
        data->detach();
        QPointer<QWidget> floating = w->window();
        const QJsonObject binding{{"parseMode", ParseMode::KeyValue}, {"key", "value"}, {"sourceCardId", "port"}};
        emit main.preview()->receivePointRequested(binding, "Sample");
        QTimer::singleShot(0, &main, [&] {
            auto *dialog = main.findChild<AppDialog *>("projectDataSourceDialog");
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
            dialog->yesButton()->click();
        });
        auto *table = w->findChild<QTableView *>("projectDataPoints");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        w->open("points", "Sample");
        QCOMPARE(findDataPoint(designer->snapshot().logic, "Sample").value("binding").toObject(), binding);
        QSignalSpy revisions(designer, &DesignerPage::projectRevised);
        QTimer::singleShot(0, &main, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QTimer::singleShot(4000, dialog, &QDialog::reject);
            dialog->setDirectory(QFileInfo(next).dir());
            dialog->selectFile(QFileInfo(next).fileName());
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        });
        QVERIFY(designer->saveAs());
        QVERIFY(revisions.size() >= 1);
        const auto relocated = designer->snapshot();
        QCOMPARE(relocated.assetBaseDir(), QFileInfo(next).absolutePath());
        Project disk;
        QVERIFY2(Project::load(next, &disk, &error), qPrintable(error));
        QCOMPARE(relocated.toJson(), disk.toJson());
        const auto imagePath = designer->findChild<DesignScene *>()->findItem("image")->propertyValue("imagePath").toString();
        QCOMPARE(QDir::cleanPath(QDir(relocated.assetBaseDir()).absoluteFilePath(imagePath)), original.filePath("panel.png"));
        QCOMPARE(w->window(), floating.data());
        QCOMPARE(table->selectionModel()->selectedRows().first().data(Qt::UserRole).toString(), "Sample");
        main.openProject(path);
        QCOMPARE(table->model()->rowCount(), 0);
        QCOMPARE(w->window(), floating.data());
        main.openProject(next);
        QCOMPARE(table->model()->rowCount(), 1);
        QVERIFY(main.close());
        QVERIFY(floating.isNull());
    }

    void saveAsAndPasteRebaseNestedModbusMaps()
    {
        QTemporaryDir source, destination;
        QVERIFY(QDir(source.path()).mkpath("maps"));
        const auto fixture = QFINDTESTDATA("data/device.mbmap.json");
        QVERIFY(QFile::copy(fixture, source.filePath("maps/card.mbmap.json")));
        QVERIFY(QFile::copy(fixture, source.filePath("maps/device.mbmap.json")));
        const QJsonArray targets{QJsonObject{{"host", "localhost"}, {"port", 502}, {"modbusMapFile", "maps/device.mbmap.json"}},
                                 QJsonObject{{"host", "localhost"}, {"port", 503}}};
        QJsonObject props{{"modbusMapFile", "maps/card.mbmap.json"}, {"tcpTargets", targets}};
        Project project;
        project.widgets = {QJsonObject{{"type","GroupBox"}, {"id","group"}, {"children",QJsonArray{
            QJsonObject{{"type","TcpConfigCard"}, {"id","plc"}, {"properties",props}}}}}};
        QString error;
        const auto original = source.filePath("panel.uidp");
        const auto moved = destination.filePath("moved.uidp");
        QVERIFY2(project.save(original, &error), qPrintable(error));
        DesignerPage designer;
        QVERIFY(designer.openProject(original));
        designer.findChild<DesignScene *>()->findItem("group")->setSelected(true);
        designer.copy();
        chooseMapFile(&designer, moved);
        QVERIFY(designer.saveAs());
        const auto verifyPaths = [&](const QJsonObject &card) {
            const QDir base(destination.path());
            QCOMPARE(card.value("modbusMapFile").toString(), base.relativeFilePath(source.filePath("maps/card.mbmap.json")));
            const auto rows = card.value("tcpTargets").toArray();
            QCOMPARE(rows.first().toObject().value("modbusMapFile").toString(), base.relativeFilePath(source.filePath("maps/device.mbmap.json")));
            QCOMPARE(rows.last(), targets.last());
        };
        const auto live = designer.findChild<DesignScene *>()->findItem("plc")->properties();
        verifyPaths(live);
        Project disk;
        QVERIFY2(Project::load(moved, &disk, &error), qPrintable(error));
        QCOMPARE(disk.toJson(), designer.snapshot().toJson());
        designer.findChild<DesignScene *>()->clearSelection();
        designer.paste();
        int cards = 0;
        visitWidgets(designer.snapshot().widgets, [&](const QJsonObject &widget) {
            if (widget.value("type").toString() == u"TcpConfigCard") {
                ++cards;
                verifyPaths(widget.value("properties").toObject());
            }
            return true;
        });
        QCOMPARE(cards, 2);
    }

    void exportBundlesDbcsAndModbusMaps()
    {
        QTemporaryDir source, output;
        QVERIFY(source.isValid() && output.isValid());
        QVERIFY(QDir(source.path()).mkpath("bus0"));
        QVERIFY(QDir(source.path()).mkpath("bus1"));
        QVERIFY(writeFixture(source.filePath("bus0/network.dbc"), classicDbc));
        QVERIFY(writeFixture(source.filePath("default.dbc"), classicDbc));
        const QJsonArray channels{
            QJsonObject{{"id", "CAN0"}, {"dbcFile", "bus0/network.dbc"}},
            QJsonObject{{"id", "CAN1"}, {"dbcFile", "bus1/network.dbc"}, {"canFd", true}},
            QJsonObject{{"id", "CAN2"}, {"channel", "vcan2"}}};
        Project project;
        project.filePath = source.filePath("panel.uidp");
        project.appName = QStringLiteral("Multichannel export");
        project.widgets = {QJsonObject{{"type", "GroupBox"}, {"id", "group"}, {"children", QJsonArray{
            card({{"defaultAdapter", CanAdapter::Virtual}, {"dbcFile", "default.dbc"}, {"canChannels", channels}})}}}};
        const auto fixture = QFINDTESTDATA("data/device.mbmap.json");
        QVERIFY(QFile::copy(fixture, source.filePath("bus0/device.mbmap.json")));
        for (const auto *type : {"TcpConfigCard", "SerialConfigCard", "UdpConfigCard", "MqttConfigCard"}) {
            QJsonObject properties{{"modbusMapFile", "bus0/device.mbmap.json"}};
            if (QLatin1String(type) == u"TcpConfigCard")
                properties.insert("tcpTargets", QJsonArray{
                    QJsonObject{{"host", "localhost"}, {"port", 502}, {"modbusMapFile", "bus1/device.mbmap.json"}},
                    QJsonObject{{"host", "localhost"}, {"port", 503}}});
            project.widgets.append(QJsonObject{{"type", type}, {"id", type}, {"properties", properties}});
        }
        const auto original = project.toJson();
        QString error;
        QVERIFY(ExportService::exportApplication(project, output.path(), &error).isEmpty());
        QVERIFY2(error.contains("network.dbc"), qPrintable(error));
        QVERIFY(!QFileInfo::exists(ExportService::targetPath(project, output.path()) + QStringLiteral(".partial")));
        QVERIFY(writeFixture(source.filePath("bus1/network.dbc"), fdDbc));
        QVERIFY(ExportService::exportApplication(project, output.path(), &error).isEmpty());
        QVERIFY2(error.contains("device.mbmap.json"), qPrintable(error));
        ModbusMap overrideMap;
        overrideMap.device.maxGapRegisters = 8;
        QVERIFY(overrideMap.save(source.filePath("bus1/device.mbmap.json")));
        const QString exportedPath = ExportService::exportApplication(project, output.path(), &error);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(error));
        QCOMPARE(project.toJson(), original);
#ifdef Q_OS_MACOS
        const QDir resources(exportedPath + "/Contents/Resources");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), output.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
#else
        const QDir resources(exportedPath);
#endif
        Project exported;
        QVERIFY2(Project::load(resources.filePath("project.uidp"), &exported, &error), qPrintable(error));
        QCOMPARE(exported.toJson().value("version").toString(), QStringLiteral("1.4"));
        const auto group = exported.widgets.first().toObject().value("children").toArray();
        const auto props = group.first().toObject().value("properties").toObject();
        const auto bundled = configuredCanChannels(props);
        QCOMPARE(bundled.size(), 3);
        QVERIFY(bundled.at(0).dbcFile != bundled.at(1).dbcFile);
        QVERIFY(bundled.at(2).dbcFile.isEmpty());
        QCOMPARE(bundled.at(2).channel, QStringLiteral("vcan2"));
        for (const auto &channel : bundled) {
            const auto path = effectiveCanChannelDbc(props, channel);
            QVERIFY(path.startsWith("assets/"));
            QFile file(resources.filePath(path));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray(channel.id == u"CAN1" ? fdDbc : classicDbc));
        }
        const auto checkMap = [&](const QString &path, int gap) {
            QVERIFY(path.startsWith("assets/") && path.endsWith(".mbmap.json"));
            const auto map = ModbusMap::load(resources.filePath(path), &error);
            QVERIFY2(map, qPrintable(error));
            QCOMPARE(map->device.maxGapRegisters, gap);
        };
        for (qsizetype i = 1; i < exported.widgets.size(); ++i) {
            const auto row = exported.widgets.at(i).toObject().value("properties").toObject();
            checkMap(row.value("modbusMapFile").toString(), 0);
            if (i == 1) {
                checkMap(modbusMapFileForEndpoint(row, "localhost:502"), 8);
                checkMap(modbusMapFileForEndpoint(row, "localhost:503"), 0);
            }
        }
    }

    void designerUsesSelectedChannelDbcAndFd()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFixture(dir.filePath("drive.dbc"), classicDbc));
        QVERIFY(writeFixture(dir.filePath("diagnostics.dbc"), fdDbc));
        const auto channels = [](bool fd) {
            return QJsonArray{QJsonObject{{"id", "CAN0"}},
                              QJsonObject{{"id", "CAN1"}, {"name", "Diagnostics"}, {"dbcFile", "diagnostics.dbc"},
                                          {"canFd", fd}}};
        };
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        const QJsonObject base{{"defaultAdapter", CanAdapter::Virtual}, {"dbcFile", "drive.dbc"}};
        auto props = base;
        props.insert("canChannels", channels(true));
        project.widgets = {card(props)};
        QCOMPARE(designerCanSources(project.widgets, {"can", {}}).size(), 2);
        const auto explicitSources = designerCanSources(project.widgets, {"can", "CAN1"});
        QCOMPARE(explicitSources.size(), 1);
        QCOMPARE(explicitSources.first().properties.value("dbcFile").toString(), QStringLiteral("diagnostics.dbc"));
        QCOMPARE(explicitSources.first().channelLabel, QStringLiteral("CAN1 · Diagnostics"));
        const auto binding = [](const char *endpoint) {
            return QJsonObject{{"parseMode", ParseMode::CanSignal}, {"sourceCardId", "can"},
                               {"sourceEndpoint", endpoint}, {"canId", "100"}, {"canStartBit", 64}, {"canBitLength", 8}};
        };
        QVERIFY(canSignalProblem(&project, project.widgets, binding("CAN1")).isEmpty());
        QVERIFY(!canSignalProblem(&project, project.widgets, binding("CAN0")).isEmpty());

        const std::unique_ptr<CanvasItem> item(CanvasItem::fromJson({
            {"id", "send"}, {"type", "PushButton"}, {"properties", QJsonObject{{"commandMode", "CAN"},
                {"commandTargetId", "can"}, {"commandEndpoint", "CAN1"}, {"canId", "Diagnostics"},
                {"command", "Code=42"}}}}, project.assetBaseDir()));
        QVERIFY(item);
        PropertyEditor editor;
        editor.setProject(&project);
        editor.resize(740, 760);
        editor.show();
        const auto preview = [&]() -> AppDialog * {
            editor.showItem(item.get());
            auto *action = editor.findChild<QPushButton *>("sendPreview");
            if (!action)
                return nullptr;
            action->click();
            return editor.findChild<AppDialog *>("commandPreviewDialog");
        };
        QPointer dialog(preview());
        QVERIFY(dialog);
        auto *text = dialog->findChild<QPlainTextEdit *>("commandPreviewOutput");
        QVERIFY(text);
        QVERIFY2(text->toPlainText().contains(QStringLiteral("can · CAN1 · 0x100 · CAN FD")), qPrintable(text->toPlainText()));
        dialog->yesButton()->click();
        QTRY_VERIFY(!dialog);

        props.insert("canChannels", channels(false));
        project.widgets = {card(props)};
        QVERIFY(canSignalProblem(&project, project.widgets, binding("CAN1")).contains("CAN FD"));
        dialog = preview();
        QVERIFY(dialog);
        text = dialog->findChild<QPlainTextEdit *>("commandPreviewOutput");
        QVERIFY(text && text->toPlainText().contains(QStringLiteral("请在 CAN 卡片上勾选 CAN FD")));
        dialog->yesButton()->click();
        QTRY_VERIFY(!dialog);
    }

    void cardMigrationPreset_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<bool>("fromMenu");
        QTest::newRow("migrate") << QStringLiteral("appDialogAccept") << false;
        QTest::newRow("defer") << QStringLiteral("applyCardOnly") << false;
        QTest::newRow("cancel") << QStringLiteral("cancelButton") << false;
        QTest::newRow("menu-migrate") << QStringLiteral("appDialogAccept") << true;
        QTest::newRow("menu-defer") << QStringLiteral("applyCardOnly") << true;
        QTest::newRow("menu-cancel") << QStringLiteral("cancelButton") << true;
    }

    void cardMigrationPreset()
    {
        QFETCH(QString, action);
        QFETCH(bool, fromMenu);
        QTemporaryDir dir;
        const auto path = dir.filePath("card.uidp");
        Project p;
        p.widgets = {card({{"defaultAdapter", CanAdapter::Virtual}}),
            QJsonObject{{"id", "chart"}, {"type", "RealtimeChart"}, {"properties", QJsonObject{
                {"_curve_0_parseMode", ParseMode::CanField}, {"_curve_0_key", "Drive.Speed"}, {"_curve_0_sourceCardId", "can"}}}},
            QJsonObject{{"id", "button"}, {"type", "PushButton"}, {"properties", QJsonObject{
                {"commandMode", "CAN"}, {"canId", "100"}, {"command", "01"}, {"commandTargetId", "can"}}}},
            QJsonObject{{"id", "all"}, {"type", "CanMonitor"}, {"properties", QJsonObject{{"sourceCardId", "can"}}}}};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "Speed"}, {"binding", QJsonObject{{"parseMode", ParseMode::CanField},
            {"sourceCardId", "can"}, {"key", "Drive.Speed"}}}}}}};
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1300, 800);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.revealCanvasItem("can");
        const auto original = designer.snapshot().toJson();
        auto *editor = designer.findChild<PropertyEditor *>();
        QVERIFY(editor);
        QPointer<QWidget> oldForm = editor->widget();
        auto preset = [&] { return editor->widget()->findChild<FluentQt::ComboBox *>("canChannelPreset"); };
        QVERIFY(preset());
        QSignalSpy activated(preset(), &FluentQt::ComboBox::activated);
        QSignalSpy textActivated(preset(), &FluentQt::ComboBox::textActivated);
        if (fromMenu) {
            preset()->click();
            QVERIFY(preset()->dropMenu());
            QVERIFY(preset()->dropMenu()->menuActions().size() >= 2);
        }
        bool reviewed = false;
        QTimer::singleShot(20, &designer, [&] {
            auto *dlg = designer.findChild<AppDialog *>("cardRouteMigrationDialog");
            QVERIFY(dlg);
            auto close = qScopeGuard([dlg] { dlg->reject(); });
            auto *table = dlg->findChild<QTableWidget *>("routeMigrationPreview");
            auto *endpoint = dlg->findChild<FluentQt::ComboBox *>("routeTargetEndpoint");
            QVERIFY(table && endpoint);
            QCOMPARE(table->rowCount(), 3);
            QCOMPARE(selectedValue(endpoint), "CAN0");
            QVERIFY(selectValue(endpoint, "CAN1"));
            QCOMPARE(designer.snapshot().toJson(), original);
            QVERIFY(dlg->yesButton()->isEnabled());
            auto *button = dlg->findChild<QPushButton *>(action);
            QVERIFY(button && button->isEnabled());
            reviewed = true;
            close.dismiss();
            button->click();
        });
        if (fromMenu) {
            const auto expectedText = preset()->itemText(action == u"cancelButton" ? 0 : 1);
            QPointer<FluentQt::ComboBoxMenu> menu = preset()->dropMenu();
            // RoundMenu hides before triggering the action and closes after the action returns.
            menu->hide();
            menu->menuActions().at(1)->trigger();
            QVERIFY(menu);
            menu->close();
            QCOMPARE(activated.size(), 1);
            QCOMPARE(activated.first().first().toInt(), 1);
            QCOMPARE(textActivated.size(), 1);
            QCOMPARE(textActivated.first().first().toString(), expectedText);
        } else {
            QVERIFY(selectValue(preset(), "2"));
        }
        QVERIFY(reviewed);
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (action == u"cancelButton") {
            QCOMPARE(editor->widget(), oldForm.data());
            QCOMPARE(designer.snapshot().toJson(), original);
            QCOMPARE(selectedValue(preset()), "0");
            QVERIFY(!designer.canUndo());
            return;
        }
        QTRY_VERIFY(oldForm.isNull());
        const auto item = [&](const char *id) { return designer.findChild<DesignScene *>()->findItem(id); };
        QCOMPARE(configuredCanChannels(item("can")->properties()).size(), 2);
        const auto migrated = designer.snapshot();
        const auto point = findDataPoint(migrated.logic, "Speed").value("binding").toObject();
        if (action == u"applyCardOnly") {
            QVERIFY(point.value("sourceEndpoint").toString().isEmpty());
            QVERIFY(item("button")->propertyValue("commandEndpoint").toString().isEmpty());
            QVERIFY(item("chart")->propertyValue("_curve_0_sourceEndpoint").toString().isEmpty());
            const auto issues = collectProjectIssues(migrated);
            QVERIFY(std::any_of(issues.cbegin(), issues.cend(), [](const auto &i) { return i.ownerKey == u"Speed" && i.code == u"point.source"; }));
        } else {
            QCOMPARE(point.value("sourceEndpoint").toString(), "CAN1");
            QCOMPARE(item("button")->propertyValue("commandEndpoint").toString(), "CAN1");
            QCOMPARE(item("chart")->propertyValue("_curve_0_sourceEndpoint").toString(), "CAN1");
            QVERIFY(item("all")->propertyValue("sourceEndpoint").toString().isEmpty());
            // Reverting the card clears both flattened canvas properties in the scene and in the saved file.
            QTimer::singleShot(0, &designer, [&] {
                auto *dlg = designer.findChild<AppDialog *>("cardRouteMigrationDialog");
                QVERIFY(dlg);
                dlg->yesButton()->click();
            });
            QVERIFY(selectValue(preset(), "0"));
            QVERIFY(!item("button")->properties().contains("commandEndpoint"));
            QVERIFY(!item("chart")->properties().contains("_curve_0_sourceEndpoint"));
            QVERIFY(designer.save());
            Project reopened;
            QVERIFY2(Project::loadForEditing(path, &reopened, &error), qPrintable(error));
            QVERIFY(visitWidgets(reopened.widgets, [&](const QJsonObject &w) {
                const auto props = w.value("properties").toObject();
                return !props.contains("commandEndpoint") && !props.contains("_curve_0_sourceEndpoint");
            }));
            designer.undo();
            QCOMPARE(designer.snapshot().toJson(), migrated.toJson());
        }
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        QVERIFY(!designer.canUndo());
    }

    void workspaceImportsDbcAndMigratesSelection()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("import.uidp");
        const auto dbc = dir.filePath("drive.dbc");
        QVERIFY(writeFixture(dbc, QByteArray(classicDbc) +
            "BO_ 257 Motor: 8 ECU\n SG_ Temp : 0|8@1+ (1,0) [0|255] \"degC\" ECU\n"));
        Project p;
        p.widgets = {card({{"defaultAdapter", CanAdapter::Virtual}, {"dbcFile", "drive.dbc"},
            {"canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}}}}),
            QJsonObject{{"id", "meter"}, {"type", "NumericDisplay"}, {"binding", QJsonObject{
                {"parseMode", ParseMode::CanField}, {"sourceCardId", "can"}, {"sourceEndpoint", "CAN0"}, {"key", "Motor.Temp"}}}},
            QJsonObject{{"id", "tcp"}, {"type", "TcpConfigCard"}}};
        p.logic = {{"points", QJsonArray{
            QJsonObject{{"name", "Existing"}, {"binding", QJsonObject{{"parseMode", ParseMode::CanField}, {"sourceCardId", "can"},
                {"sourceEndpoint", "CAN0"}, {"key", "Drive.Speed"}}}},
            QJsonObject{{"name", "Temp"}, {"initialValue", 10}}}}};
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1340, 840);
        designer.show();
        QVERIFY(designer.openProject(path));
        const auto original = designer.snapshot().toJson();
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        auto *view = w->findChild<QTableView *>("projectDataPoints");
        auto *import = w->findChild<QPushButton *>("importDbcPoints");
        auto *migrate = w->findChild<QPushButton *>("migratePointRoutes");
        QVERIFY(view && import && migrate);

        const auto inDialog = [&](const QString &id, std::function<void(AppDialog *)> run) {
            QTimer::singleShot(0, &designer, [&, id, run] {
                auto *dlg = w->window()->findChild<AppDialog *>(id);
                QVERIFY(dlg);
                QTimer::singleShot(3500, dlg, &QDialog::reject);
                run(dlg);
            });
        };
        inDialog("dbcPointImportDialog", [&](AppDialog *dlg) {
            auto *table = dlg->findChild<QTableWidget *>("dbcImportSignals");
            QCOMPARE(table->rowCount(), 2);
            QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
            QVERIFY(!table->item(0, 0)->flags().testFlag(Qt::ItemIsUserCheckable));
            QCOMPARE(table->item(1, 0)->checkState(), Qt::Checked);
            QCOMPARE(table->item(1, 5)->text(), "Motor_Temp");
            const auto rect = table->visualItemRect(table->item(1, 0));
            const QPoint check(rect.left() + 24, rect.center().y());
            QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, check);
            QCOMPARE(table->item(1, 0)->checkState(), Qt::Unchecked);
            QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, check);
            QCOMPARE(table->item(1, 0)->checkState(), Qt::Checked);
            dlg->yesButton()->click();
        });
        import->click();
        const auto imported = findDataPoint(designer.snapshot().logic, "Motor_Temp");
        QCOMPARE(imported.value("group").toString(), "Motor");
        QCOMPARE(imported.value("unit").toString(), "degC");
        QCOMPARE(imported.value("binding").toObject().value("key").toString(), "Motor.Temp");
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data(Qt::UserRole).toString(), "Motor_Temp");
        const auto first = designer.snapshot().toJson();

        inDialog("dbcPointImportDialog", [&](AppDialog *dlg) {
            QVERIFY(!dlg->yesButton()->isEnabled());
            QVERIFY(selectValue(dlg->findChild<FluentQt::ComboBox *>("dbcImportEndpoint"), "CAN1"));
            QVERIFY(dlg->yesButton()->isEnabled());
            auto *table = dlg->findChild<QTableWidget *>("dbcImportSignals");
            QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
            auto *autoGroup = dlg->findChild<QCheckBox *>("dbcAutoGroup");
            autoGroup->setChecked(false);
            dlg->findChild<FluentQt::EditableComboBox *>("dbcImportGroup")->setCurrentText("Service");
            dlg->findChild<QPushButton *>("dbcClearSelection")->click();
            QVERIFY(selectValue(dlg->findChild<FluentQt::ComboBox *>("dbcMessageFilter"), "Drive"));
            dlg->findChild<QPushButton *>("dbcSelectVisible")->click();
            QVERIFY(table->isRowHidden(1));
            dlg->yesButton()->click();
        });
        import->click();
        const auto speed = findDataPoint(designer.snapshot().logic, "Speed");
        QCOMPARE(speed.value("group").toString(), "Service");
        QCOMPARE(speed.value("binding").toObject().value("sourceEndpoint").toString(), "CAN1");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), first);
        w->open("points", "Motor_Temp");
        inDialog("routeMigrationDialog", [&](AppDialog *dlg) {
            QCOMPARE(dlg->findChild<FluentQt::ComboBox *>("routeMatchMode")->currentIndex(), 0);
            dlg->findChild<QCheckBox *>("routeIncludeCanvas")->setChecked(true);
            auto *target = dlg->findChild<FluentQt::ComboBox *>("routeTargetCard");
            QVERIFY(selectValue(target, "tcp"));
            QVERIFY(!dlg->yesButton()->isEnabled());
            QVERIFY(dlg->findChild<QTableWidget *>("routeMigrationPreview")->item(0, 4)->text().contains(tr("不兼容")));
            QVERIFY(selectValue(target, "can"));
            QVERIFY(selectValue(dlg->findChild<FluentQt::ComboBox *>("routeTargetEndpoint"), "CAN1"));
            QCOMPARE(dlg->findChild<QTableWidget *>("routeMigrationPreview")->rowCount(), 2);
            dlg->yesButton()->click();
        });
        migrate->click();
        QCOMPARE(findDataPoint(designer.snapshot().logic, "Motor_Temp").value("binding").toObject().value("sourceEndpoint").toString(), "CAN1");
        QCOMPARE(designer.findChild<DesignScene *>()->findItem("meter")->binding().value("sourceEndpoint").toString(), "CAN1");
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), first);
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        QVERIFY(!designer.canUndo());
    }

    void propertyEditorImportsModbusCsv()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("panel.uidp");
        const auto csv = dir.filePath("points.csv");
        QVERIFY(writeFixture(csv, "key,name,address,dataType\nspeed,Speed,40003,uint16\n"));
        Project project;
        project.widgets = {QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
            {"properties", QJsonObject{{"defaultParser", "modbus_tcp"}, {"defaultPort", 502}}}}};
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1300, 800);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.revealCanvasItem("plc");
        auto *editor = designer.findChild<PropertyEditor *>();
        QVERIFY(editor);
        QPointer<QWidget> oldForm = editor->widget();
        QPointer<QPushButton> import = oldForm->findChild<QPushButton *>("importModbusMap");
        QVERIFY(import);
        QTRY_VERIFY(import && import->isVisible());
        QSignalSpy clicked(import, &QPushButton::clicked);
        inModbusDialog(&designer, "modbusPointImportDialog", [&](AppDialog *dialog) {
            auto *browse = dialog->findChild<QPushButton *>("browseModbusMap");
            QVERIFY(browse);
            chooseMapFile(dialog, csv);
            browse->click();
            QVERIFY(dialog->yesButton()->isEnabled());
            dialog->yesButton()->click();
            QVERIFY(editor->widget() != oldForm.data());
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(oldForm);
        });
        import->click();
        QCOMPARE(clicked.size(), 1);
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(oldForm.isNull());
        const auto binding = findDataPoint(designer.snapshot().logic, "Speed").value("binding").toObject();
        QCOMPARE(binding.value("sourceCardId").toString(), "plc");
        QCOMPARE(binding.value("mbMapKey").toString(), "speed");
        QCOMPARE(binding.value("mbRegIndex").toInt(-1), 2);
    }

    void workspaceImportsAndExportsModbusPoints()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("drive.uidp");
        const QJsonObject tcp{{"defaultParser", "modbus_tcp"}, {"tcpTargets", QJsonArray{
            QJsonObject{{"name", "Drive A"}, {"host", "192.0.2.10"}, {"port", 502}},
            QJsonObject{{"name", "Drive B"}, {"host", "192.0.2.11"}, {"port", 502}}}}};
        const DataRoute route{"plc", "192.0.2.11:502"};
        const QJsonObject displayBinding{{"parseMode", ParseMode::DataPoint}, {"key", "Panel.Temp"}};
        Project project;
        project.widgets = {QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"}},
                           QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"}, {"properties", tcp}},
                           QJsonObject{{"id", "display"}, {"type", "NumericDisplay"}, {"binding", displayBinding}}};
        project.logic = {{"points", QJsonArray{QJsonObject{{"name", "Temperature"}, {"initialValue", 0}}}}};
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1400, 900);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *workspace = designer.findChild<ProjectLogicWorkspace *>();
        auto *import = workspace->findChild<QPushButton *>("importModbusPoints");
        auto *exportMap = workspace->findChild<QPushButton *>("exportModbusPoints");
        auto *view = workspace->findChild<QTableView *>("projectDataPoints");
        QVERIFY(import && exportMap && view);
        const auto original = designer.snapshot();

        workspace->findChild<FluentQt::ComboBox *>("pointNavigationMode")->setCurrentIndex(1);
        auto *tree = workspace->findChild<QTreeWidget *>("pointGroups");
        const QStringList node{"card", route.connectionId, route.endpoint};
        const auto selectEndpoint = [&] {
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->data(0, Qt::UserRole).toStringList() == node) {
                    tree->setCurrentItem(*it);
                    return true;
                }
            return false;
        };
        QVERIFY(selectEndpoint());
        QApplication::clipboard()->setText(QStringLiteral(
            "key\tname\taddress\tdataType\tscale\toffset\tunit\taccess\twriteFunction\tenumTable\tenum\tgroup\tdescription\n"
            "tmp\tTemperature\t40101\tint16\t10\t-40\t°C\tRW\t16\t\t\tDrive\tOutlet sensor\n"
            "run\tRunning\t40011.2\tbool\t\t\t\tR\t\tState\t0=Off;1=On\tDrive\tMotor state\n"
            "sp\tSpare\t40031\tfloat32\t\t\t\tR\t\tUnused\t0=Idle\tService\tSpare input"));
        const auto standard = dir.filePath("source.mbmap.json");
        inModbusDialog(workspace, "modbusPointImportDialog", [&](AppDialog *dlg) {
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            auto *base = dlg->findChild<FluentQt::ComboBox *>("modbusAddressBase");
            auto *bar = dlg->findChild<QWidget *>("modbusTableOptionsBar");
            auto *sheet = dlg->findChild<FluentQt::ComboBox *>("modbusImportSheet");
            auto *save = dlg->findChild<QPushButton *>("saveAsModbusMap");
            QVERIFY(table && base && bar && sheet && save);
            QCOMPARE(selectedValue(dlg->findChild<FluentQt::ComboBox *>("modbusImportCard")), route.connectionId);
            QCOMPARE(selectedValue(dlg->findChild<FluentQt::ComboBox *>("modbusImportEndpoint")), route.endpoint);
            QVERIFY(!bar->isVisible() && !sheet->isVisible() && !dlg->yesButton()->isEnabled());
            dlg->findChild<QPushButton *>("pasteModbusClipboard")->click();
            QVERIFY(bar->isVisible() && !sheet->isVisible() && save->isEnabled());
            QCOMPARE(table->columnCount(), 8);
            QCOMPARE(table->rowCount(), 3);
            QCOMPARE(table->item(0, 0)->text(), "Temperature");
            QVERIFY(table->item(0, 0)->toolTip().contains("tmp") && table->item(0, 0)->toolTip().contains("Outlet sensor"));
            QCOMPARE(table->item(0, 1)->text(), "HR 100 (0x0064)");
            base->setCurrentIndex(1);
            QCOMPARE(table->item(0, 1)->text(), "HR 40101 (0x9ca5)");
            base->setCurrentIndex(2);
            QCOMPARE(table->item(0, 1)->text(), "HR 40100 (0x9ca4)");
            base->setCurrentIndex(3);
            QCOMPARE(table->item(0, 1)->text(), "HR 100 (0x0064)");
            QCOMPARE(table->item(1, 1)->text(), "HR 10.2");
            QCOMPARE(table->item(0, 2)->text(), "int16");
            QCOMPARE(table->item(1, 2)->text(), "bool");
            QCOMPARE(table->item(2, 2)->text(), "float32 · AB CD");
            dlg->findChild<FluentQt::ComboBox *>("modbusDefaultOrder")->setCurrentIndex(1);
            QCOMPARE(table->item(2, 2)->text(), "float32 · CD AB");
            QCOMPARE(table->item(0, 3)->text(), "×10 −40 · °C");
            dlg->findChild<FluentQt::ComboBox *>("modbusScaleMode")->setCurrentIndex(1);
            QCOMPARE(table->item(0, 3)->text(), "×0.1 −40 · °C");
            QCOMPARE(table->item(1, 3)->text(), tr("枚举: %1").arg("State"));
            QCOMPARE(table->item(0, 4)->text(), "RW · FC16");
            QCOMPARE(table->item(0, 5)->text(), "Temperature_2");
            QCOMPARE(table->item(0, 6)->text(), "Drive");
            QCOMPARE(table->item(0, 7)->text(), tr("新增"));
            QVERIFY(table->item(0, 5)->flags().testFlag(Qt::ItemIsEditable));
            table->item(0, 5)->setText("Temperature");
            QVERIFY(!dlg->yesButton()->isEnabled());
            table->editItem(table->item(0, 5));
            auto *editor = table->findChild<QLineEdit *>();
            QVERIFY(editor);
            editor->selectAll();
            QTest::keyClicks(editor, "Panel.Temp");
            QTest::keyClick(editor, Qt::Key_Return);
            QTRY_COMPARE(table->item(0, 5)->text(), "Panel.Temp");
            QVERIFY(dlg->yesButton()->isEnabled());
            auto *search = dlg->findChild<QLineEdit *>("modbusImportSearch");
            dlg->findChild<QPushButton *>("modbusClearSelection")->click();
            search->setText("40101");
            QVERIFY(!table->isRowHidden(0) && table->isRowHidden(1) && table->isRowHidden(2));
            search->setText("Drive");
            QVERIFY(table->isRowHidden(2));
            dlg->findChild<QPushButton *>("modbusSelectVisible")->click();
            search->clear();
            QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
            QCOMPARE(table->item(1, 0)->checkState(), Qt::Checked);
            QCOMPARE(table->item(2, 0)->checkState(), Qt::Unchecked);
            chooseMapFile(dlg, dir.filePath("source"));
            save->click();
            QVERIFY(QFileInfo::exists(standard));
            dlg->yesButton()->click();
        });
        import->click();
        const auto first = designer.snapshot();
        const auto temp = findDataPoint(first.logic, "Panel.Temp");
        const auto binding = temp.value("binding").toObject();
        QCOMPARE(binding.value("mbMapKey").toString(), "tmp");
        QCOMPARE(binding.value("sourceEndpoint").toString(), route.endpoint);
        QCOMPARE(binding.value("mbRegIndex").toInt(), 100);
        QCOMPARE(binding.value("mbScale").toDouble(), 0.1);
        QCOMPARE(binding.value("mbOffset").toInt(), -40);
        QCOMPARE(binding.value("mbWriteFunc").toInt(), 16);
        QCOMPARE(temp.value("unit").toString(), "°C");
        QCOMPARE(temp.value("group").toString(), "Drive");
        QCOMPARE(first.enumTables.value("State").toString(), "0=Off\n1=On");
        QVERIFY(!first.enumTables.contains("Unused"));
        QVERIFY(findDataPoint(first.logic, "Spare").isEmpty());
        auto expectedCards = original.widgets;
        auto expectedPlc = expectedCards.at(1).toObject();
        auto associated = tcp;
        auto targets = associated.value("tcpTargets").toArray();
        auto driveB = targets.at(1).toObject();
        driveB.insert("modbusMapFile", "source.mbmap.json");
        targets[1] = driveB;
        associated.insert("tcpTargets", targets);
        expectedPlc.insert("properties", associated);
        expectedCards[1] = expectedPlc;
        QCOMPARE(first.widgets, expectedCards);
        QCOMPARE(view->selectionModel()->selectedRows().size(), 2);
        auto saved = ModbusMap::load(standard, &error);
        QVERIFY2(saved, qPrintable(error));
        QCOMPARE(saved->points.size(), 3);
        QCOMPARE(saved->points.first().name, "Temperature");
        QCOMPARE(saved->points.first().scale, 0.1);

        QVERIFY(selectEndpoint());
        QApplication::clipboard()->setText(QStringLiteral(
            "key,name,address,dataType,scale,offset,unit,access,writeFunction,enumTable,enum,group,description,defaultRegOrder\n"
            "tmp,Outlet V2,40103,int16,0.2,-30,°C,RW,16,,,Drive,Revised outlet,CD AB\n"
            "run,Running,40011.2,bool,,,,R,,State,\"0:Off, 1:On\",Drive,Motor state,\n"
            "bad,Invalid,invalid,uint16,,,,R,,,,Service,,"));
        inModbusDialog(workspace, "modbusPointImportDialog", [&](AppDialog *dlg) {
            QCOMPARE(dlg->findChild<QLabel *>("modbusImportSourceLabel")->text(), "source.mbmap.json");
            QCOMPARE(dlg->findChild<QTableWidget *>("modbusImportTable")->rowCount(), 3);
            dlg->findChild<QPushButton *>("pasteModbusClipboard")->click();
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            QCOMPARE(table->rowCount(), 3);
            QCOMPARE(table->item(0, 0)->text(), "Outlet V2");
            QCOMPARE(table->item(0, 5)->text(), "Panel.Temp");
            QCOMPARE(table->item(0, 7)->text(), tr("更新已有"));
            QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
            QVERIFY(!table->item(0, 5)->flags().testFlag(Qt::ItemIsEditable));
            QCOMPARE(table->item(1, 5)->text(), "Running");
            QCOMPARE(table->item(1, 7)->text(), tr("无变化（跳过）"));
            QVERIFY(table->item(2, 7)->text().contains("address"));
            for (int row : {1, 2}) {
                QCOMPARE(table->item(row, 0)->checkState(), Qt::Unchecked);
                QVERIFY(!table->item(row, 0)->flags().testFlag(Qt::ItemIsUserCheckable));
                QVERIFY(!table->item(row, 5)->flags().testFlag(Qt::ItemIsEditable));
            }
            QVERIFY(!dlg->findChild<QPushButton *>("saveAsModbusMap")->isEnabled());
            auto *filter = dlg->findChild<FluentQt::ComboBox *>("modbusSyncFilter");
            filter->setCurrentIndex(3);
            QVERIFY(table->isRowHidden(0) && table->isRowHidden(1) && !table->isRowHidden(2));
            filter->setCurrentIndex(2);
            QVERIFY(!table->isRowHidden(0) && table->isRowHidden(1) && table->isRowHidden(2));
            dlg->yesButton()->click();
        });
        import->click();
        const auto revised = designer.snapshot();
        QCOMPARE(revised.logic.value("points").toArray().size(), 3);
        QCOMPARE(revised.widgets, first.widgets);
        QCOMPARE(designer.findChild<DesignScene *>()->findItem("display")->binding().value("key").toString(), "Panel.Temp");
        QCOMPARE(findDataPoint(revised.logic, "Running"), findDataPoint(first.logic, "Running"));
        const auto revisedBinding = findDataPoint(revised.logic, "Panel.Temp").value("binding").toObject();
        QCOMPARE(revisedBinding.value("mbRegIndex").toInt(), 102);
        QCOMPARE(revisedBinding.value("mbScale").toDouble(), 0.2);
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data(Qt::UserRole).toString(), "Panel.Temp");
        const auto extracted = extractModbusMapFromProject(revised, route, &error);
        QVERIFY2(extracted, qPrintable(error));
        QCOMPARE(extracted->points.size(), 2);
        for (bool csv : {false, true}) {
            const auto filename = dir.filePath(csv ? "round-trip.csv" : "round-trip.mbmap.json");
            chooseMapFile(workspace, csv ? dir.filePath("round-trip") : filename, csv ? tr("CSV 点表 (*.csv)") : QString());
            exportMap->click();
            const auto result = csv ? ModbusTable::load(filename, {}, &error) : ModbusMap::load(filename, &error);
            QVERIFY2(result, qPrintable(error));
            QCOMPARE(result->toJson(), extracted->toJson());
        }
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), first.toJson());
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original.toJson());
        QVERIFY(!designer.canUndo());
        designer.redo();
        designer.redo();
        QCOMPARE(designer.snapshot().toJson(), revised.toJson());

        // A revised enum definition alone is an importable, undoable change.
        auto enumOnly = *extracted;
        enumOnly.enums["State"] = "0=Stopped\n1=Running";
        auto both = enumOnly;
        both.points[0].description = "New sensor";
        QApplication::clipboard()->setText(QString::fromUtf8(both.toCsv()));
        QVERIFY(selectEndpoint());
        inModbusDialog(workspace, "modbusPointImportDialog", [&](AppDialog *dlg) {
            dlg->findChild<QPushButton *>("pasteModbusClipboard")->click();
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            QCOMPARE(table->item(1, 7)->text(), tr("更新已有"));
            table->item(1, 0)->setCheckState(Qt::Unchecked);
            dlg->yesButton()->click();
        });
        import->click();
        QCOMPARE(findDataPoint(designer.snapshot().logic, "Panel.Temp").value("description").toString(), "New sensor");
        QCOMPARE(designer.snapshot().enumTables, revised.enumTables);
        designer.undo();
        QApplication::clipboard()->setText(QString::fromUtf8(enumOnly.toCsv()));
        QVERIFY(selectEndpoint());
        inModbusDialog(workspace, "modbusPointImportDialog", [&](AppDialog *dlg) {
            dlg->findChild<QPushButton *>("pasteModbusClipboard")->click();
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            QCOMPARE(table->item(0, 7)->text(), tr("无变化（跳过）"));
            QCOMPARE(table->item(1, 7)->text(), tr("更新已有"));
            dlg->yesButton()->click();
        });
        import->click();
        QCOMPARE(designer.snapshot().logic, revised.logic);
        QCOMPARE(designer.snapshot().enumTables.value("State").toString(), enumOnly.enums.value("State"));
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), revised.toJson());
    }

    void modbusWizardAttachesSelectedAndSavedMaps()
    {
        QTemporaryDir dir;
        const auto source = dir.filePath("original.mbmap.json");
        const auto copy = dir.filePath("copy.mbmap.json");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/device.mbmap.json"), source));
        QVERIFY(QFile::copy(source, copy));
        Project project;
        project.filePath = dir.filePath("panel.uidp");
        project.widgets = {QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"},
                                       {"properties", QJsonObject{{"defaultParser", "modbus"}}}}};
        const ProjectEdits edits{[&] { return project; },
            [&](const ProjectEdits::Mutation &edit, const QString &) { edit(project); }};
        QWidget host;
        host.show();
        const auto path = [&] {
            return project.widgets.first().toObject().value("properties").toObject().value("modbusMapFile").toString();
        };
        const auto run = [&](std::function<void(AppDialog *)> inspect) {
            inModbusDialog(&host, "modbusPointImportDialog", inspect);
            return importModbusPoints(edits, {"port", {}}, &host);
        };
        const auto imported = run([&](AppDialog *dlg) {
            chooseMapFile(dlg, source);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            QVERIFY(path().isEmpty());
            // A concurrent project edit refreshes the plan while keeping the chosen file.
            project.logic.insert("points", QJsonArray{QJsonObject{{"name", "Unrelated"}}});
            dlg->yesButton()->click();
            QVERIFY(dlg->isVisible());
            QCOMPARE(dlg->findChild<QLabel *>("modbusImportSourceLabel")->text(), "original.mbmap.json");
            dlg->yesButton()->click();
        });
        QVERIFY(!imported.isEmpty());
        QCOMPARE(path(), "original.mbmap.json");
        const auto logic = project.logic;
        run([&](AppDialog *dlg) {
            chooseMapFile(dlg, copy);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            QCOMPARE(dlg->findChild<QTableWidget *>("modbusImportTable")->item(0, 7)->text(), tr("无变化（跳过）"));
            QVERIFY(dlg->yesButton()->isEnabled());
            dlg->yesButton()->click();
        });
        QCOMPARE(path(), "copy.mbmap.json");
        run([&](AppDialog *dlg) {
            QCOMPARE(dlg->findChild<QLabel *>("modbusImportSourceLabel")->text(), "copy.mbmap.json");
            chooseMapFile(dlg, dir.filePath("saved.mbmap.json"));
            dlg->findChild<QPushButton *>("saveAsModbusMap")->click();
            QCOMPARE(path(), "saved.mbmap.json");
            dlg->cancelButton()->click();
        });
        QCOMPARE(project.logic, logic);
        QCOMPARE(path(), "saved.mbmap.json");
        QVERIFY(ModbusMap::load(dir.filePath(path())));

        // An mbmap file with unsupported rows (such as string) still attaches, while a malformed one does not.
        const auto mbmap = dir.filePath("meter.mbmap.json");
        QVERIFY(writeFixture(mbmap, R"({"mbmap": 2, "registers": [
            {"name": "Serial", "area": "holding", "address": 0, "type": "string", "length": 4},
            {"name": "Grid voltage", "area": "input", "address": 10, "type": "uint16"}
        ]})"));
        QCOMPARE(run([&](AppDialog *dlg) {
            chooseMapFile(dlg, mbmap);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            dlg->yesButton()->click();
        }), QStringList{"Grid voltage"});
        QCOMPARE(path(), "meter.mbmap.json");
        QCOMPARE(ModbusMap::load(dir.filePath(path()))->points.size(), 1);

        const auto broken = dir.filePath("broken.mbmap.json");
        QVERIFY(writeFixture(broken, R"({"mbmap": 2, "registers": [
            {"name": "Serial", "area": "holding", "address": 0, "type": "string"},
            {"name": "Grid current", "area": "input", "address": 12, "type": "uint16"}
        ]})"));
        QCOMPARE(run([&](AppDialog *dlg) {
            chooseMapFile(dlg, broken);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            dlg->yesButton()->click();
        }), QStringList{"Grid current"});
        QCOMPARE(path(), "meter.mbmap.json");
    }

    void modbusWorkbookColumnMappingAndGroups()
    {
        QTemporaryDir dir;
        const auto workbook = QFINDTESTDATA("data/modbus-map-stored.xlsx");
        QVERIFY(!workbook.isEmpty());
        const auto vendor = dir.filePath("vendor.tsv");
        QVERIFY(writeFixture(vendor, "Sensor register list\nTitle\tCode\tFactor\tNotes\nOutlet\t40101\t0.25\t\"Coolant\noutlet\"\n"));
        Project project;
        project.filePath = dir.filePath("mapping.uidp");
        project.widgets = {card({}), QJsonObject{{"id", "port"}, {"type", "SerialConfigCard"}},
                           QJsonObject{{"id", "container"}, {"type", "CardWidget"}, {"children", QJsonArray{
                               QJsonObject{{"id", "udp"}, {"type", "UdpConfigCard"}, {"properties", QJsonObject{{"defaultParser", "modbus_ascii"}}}},
                               QJsonObject{{"id", "mqtt"}, {"type", "MqttConfigCard"}}}}}};
        addDataPointGroup(project, "Cooling");
        const ProjectEdits edits{[&] { return project; }, [&](const ProjectEdits::Mutation &edit, const QString &) { edit(project); }};
        QWidget host;
        host.resize(1280, 850);
        host.show();
        const auto run = [&](std::function<void(AppDialog *)> callback, const DataRoute &target = {}) {
            inModbusDialog(&host, "modbusPointImportDialog", callback);
            return importModbusPoints(edits, target, &host);
        };
        const auto standard = dir.filePath("vendor.mbmap.json");
        const auto mapped = run([&](AppDialog *dlg) {
            auto *cards = dlg->findChild<FluentQt::ComboBox *>("modbusImportCard");
            auto *sheet = dlg->findChild<FluentQt::ComboBox *>("modbusImportSheet");
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            auto *bar = dlg->findChild<QWidget *>("modbusTableOptionsBar");
            auto *browse = dlg->findChild<QPushButton *>("browseModbusMap");
            auto *save = dlg->findChild<QPushButton *>("saveAsModbusMap");
            QCOMPARE(cards->count(), 3);
            QCOMPARE(selectedValue(cards), "udp");
            chooseMapFile(dlg, workbook);
            browse->click();
            QVERIFY(sheet->isVisible() && bar->isVisible());
            QCOMPARE(sheet->count(), 2);
            sheet->setCurrentIndex(1);
            QCOMPARE(table->rowCount(), 1);
            QCOMPARE(table->item(0, 0)->text(), "泵温度");
            chooseMapFile(dlg, vendor);
            browse->click();
            QVERIFY(!sheet->isVisible() && bar->isVisible());
            QCOMPARE(table->rowCount(), 0);
            QVERIFY(!save->isEnabled());
            inModbusDialog(dlg, "modbusColumnMapDialog", [&](AppDialog *mapping) {
                auto *first = mapping->findChild<QSpinBox *>("modbusFirstDataRow");
                first->setValue(3);
                const auto map = [&](const QString &field, int col) {
                    auto *edit = mapping->findChild<FluentQt::ComboBox *>(QStringLiteral("modbusColumn_") + field);
                    QVERIFY(edit);
                    edit->setCurrentIndex(edit->findData(col));
                };
                map("name", 0);
                map("address", 1);
                map("scale", 2);
                map("description", 3);
                map("unit", -1);
                QCOMPARE(mapping->findChild<FluentQt::ComboBox *>("modbusColumn_address")->currentText(),
                         tr("第 %1 列: %2").arg(2).arg("Code"));
                mapping->yesButton()->click();
            });
            dlg->findChild<QPushButton *>("configureModbusColumns")->click();
            QCOMPARE(table->rowCount(), 1);
            QCOMPARE(table->item(0, 0)->text(), "Outlet");
            QVERIFY(table->item(0, 0)->toolTip().contains("Coolant\noutlet"));
            QCOMPARE(table->item(0, 1)->text(), "HR 100 (0x0064)");
            QCOMPARE(table->item(0, 3)->text(), "×0.25");
            QVERIFY(save->isEnabled());
            chooseMapFile(dlg, standard);
            save->click();
            chooseMapFile(dlg, standard);
            browse->click();
            QVERIFY(!sheet->isVisible() && !bar->isVisible() && save->isEnabled());
            auto *group = dlg->findChild<FluentQt::EditableComboBox *>("modbusImportGroup");
            QVERIFY(!group->isEnabled());
            dlg->findChild<QCheckBox *>("modbusKeepGroup")->setChecked(false);
            QVERIFY(group->isEnabled() && group->findText("Cooling") >= 0);
            group->setCurrentText("Cooling");
            QCOMPARE(table->item(0, 6)->text(), "Cooling");
            dlg->yesButton()->click();
        });
        QCOMPARE(mapped, QStringList{"Outlet"});
        QCOMPARE(findDataPoint(project.logic, "Outlet").value("group").toString(), "Cooling");

        // A bad structured row remains inspectable without preventing a valid row on a preferred non-Modbus card.
        QString error;
        auto source = ModbusMap::load(standard, &error);
        QVERIFY2(source, qPrintable(error));
        auto json = source->toJson();
        auto points = json.value("points").toArray();
        auto bad = points.first().toObject();
        auto replacement = bad;
        replacement.insert("key", "replacement");
        points[0] = replacement;
        bad.insert("name", "Broken");
        bad.insert("access", "invalid");
        points.prepend(bad); // The invalid row must not reserve the valid row's register.
        json.insert("points", points);
        const auto invalid = dir.filePath("mixed.mbmap.json");
        QVERIFY(writeFixture(invalid, QJsonDocument(json).toJson()));
        const auto partial = run([&](AppDialog *dlg) {
            QCOMPARE(selectedValue(dlg->findChild<FluentQt::ComboBox *>("modbusImportCard")), "mqtt");
            chooseMapFile(dlg, invalid);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            QCOMPARE(table->item(1, 5)->text(), "Outlet_2");
            QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
            QVERIFY(!table->item(0, 0)->flags().testFlag(Qt::ItemIsUserCheckable));
            QVERIFY(!dlg->findChild<QPushButton *>("saveAsModbusMap")->isEnabled());
            dlg->yesButton()->click();
        }, {"mqtt", {}});
        QCOMPARE(partial, QStringList{"Outlet_2"});
        QCOMPARE(project.logic.value("points").toArray().size(), 2);
        const auto before = project.toJson();
        run([&](AppDialog *dlg) {
            chooseMapFile(dlg, invalid);
            dlg->findChild<QPushButton *>("browseModbusMap")->click();
            auto *table = dlg->findChild<QTableWidget *>("modbusImportTable");
            // The rejected row has the original UDP point's stable key. The replacement
            // sharing its name and address must not take over that existing point.
            QCOMPARE(table->item(1, 7)->text(), tr("新增"));
            QCOMPARE(table->item(1, 5)->text(), "Outlet_3");
            dlg->cancelButton()->click();
        }, {"udp", {}});
        QCOMPARE(project.toJson(), before);
    }

    void modbusExportChoosesRouteAndSlave()
    {
        QTemporaryDir dir;
        Project project;
        project.filePath = dir.filePath("slaves.uidp");
        QWidget host;
        host.resize(1250, 850);
        host.show();
        inModbusDialog(&host, "modbusMapNotice", [&](AppDialog *dlg) {
            QVERIFY(!dlg->cancelButton()->isVisible());
            dlg->yesButton()->click();
        });
        QVERIFY(!exportModbusPoints(project, {}, &host));
        const ProjectEdits edits{[&] { return project; }, [&](const ProjectEdits::Mutation &edit, const QString &) { edit(project); }};
        inModbusDialog(&host, "modbusPointImportDialog", [&](AppDialog *dlg) {
            QCOMPARE(dlg->findChild<QLabel *>("modbusImportSummary")->text(), tr("请先在画布添加串口、TCP、UDP 或 MQTT 连接卡"));
            QVERIFY(!dlg->yesButton()->isEnabled());
            dlg->cancelButton()->click();
        });
        QVERIFY(importModbusPoints(edits, {}, &host).isEmpty());

        const DataRoute route{"rs485", {}};
        project.widgets = {QJsonObject{{"id", route.connectionId}, {"type", "SerialConfigCard"},
                                       {"properties", QJsonObject{{"modbusSlave", 7}}}}};
        auto source = ModbusTable::parse("name,address,defaultSlave\nTemperature,40001,7");
        QVERIFY(source);
        QVERIFY(applyModbusPointSync(project, *source, route));
        auto legacy = findDataPoint(project.logic, "Temperature");
        auto binding = legacy.value("binding").toObject();
        binding.remove("mbSlaveFilter"); // Inherit the card's unit.
        legacy.insert("binding", binding);
        project.logic.insert("points", QJsonArray{legacy});
        source->device.defaultSlave = 8;
        QVERIFY(applyModbusPointSync(project, *source, route));
        QVERIFY(applyModbusPointSync(project, *source, {"other", "peer"}));
        QCOMPARE(project.logic.value("points").toArray().size(), 3);
        QVERIFY(!extractModbusMapFromProject(project, route));
        const auto path = dir.filePath("unit8.csv");
        inModbusDialog(&host, "modbusExportRouteDialog", [&](AppDialog *dlg) {
            auto *routes = dlg->findChild<FluentQt::ComboBox *>("modbusExportRoute");
            QCOMPARE(routes->count(), 3);
            QCOMPARE(routes->currentText(), tr("%1 · 从站 %2").arg("rs485").arg(7));
            routes->setCurrentText(tr("%1 · 从站 %2").arg("rs485").arg(8));
            connect(dlg, &QDialog::accepted, &host, [&] { chooseMapFile(&host, path); });
            dlg->yesButton()->click();
        });
        QVERIFY(exportModbusPoints(project, route, &host));
        QString error;
        const auto file = ModbusTable::load(path, {}, &error);
        QVERIFY2(file, qPrintable(error));
        QCOMPARE(file->points.size(), 1);
        QCOMPARE(file->device.defaultSlave, 8);
        QCOMPARE(file->points.first().key, "Temperature");
        QCOMPARE(file->points.first().name, "Temperature_2");
    }

    void topologyAndBatchMigrationEntries_data()
    {
        QTest::addColumn<QString>("entry");
        for (const auto *source : {"menu", "pointDrop", "channelDrop", "batch"})
            QTest::newRow(source) << QString::fromLatin1(source);
    }

    void topologyAndBatchMigrationEntries()
    {
        QFETCH(QString, entry);
        QTemporaryDir dir;
        Project p;
        p.widgets = {card({{"defaultAdapter", CanAdapter::Virtual}, {"canChannels", QJsonArray{
            QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}}}}),
            QJsonObject{{"id", "send"}, {"type", "PushButton"}, {"properties", QJsonObject{
                {"commandMode", "CAN"}, {"commandTargetId", "can"}, {"commandEndpoint", "CAN0"}}}}};
        const QJsonObject binding{{"parseMode", ParseMode::CanField}, {"sourceCardId", "can"},
                                  {"sourceEndpoint", "CAN0"}, {"key", "Drive.Speed"}};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "A"}, {"binding", binding}},
                                         QJsonObject{{"name", "B"}, {"binding", binding}}}}};
        const auto path = dir.filePath("routes.uidp");
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1280, 800);
        designer.show();
        QT_IGNORE_DEPRECATIONS(QApplication::setActiveWindow(&designer);)
        QVERIFY(designer.openProject(path));
        const auto before = designer.snapshot().toJson();
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        w->findChild<FluentQt::ComboBox *>("pointNavigationMode")->setCurrentIndex(1);
        auto *tree = w->findChild<QTreeWidget *>("pointGroups");
        auto *view = w->findChild<QTableView *>("projectDataPoints");
        auto *root = tree->topLevelItem(1);
        auto *from = root->child(0);
        auto *to = root->child(1);
        QCOMPARE(to->data(0, Qt::UserRole).toStringList(), QStringList({"card", "can", "CAN1"}));
        tree->setCurrentItem(from);
        view->selectRow(0);
        if (entry == u"batch")
            view->selectAll();
        bool reviewed = false;
        QTimer::singleShot(0, &designer, [&] {
            auto *dlg = w->window()->findChild<AppDialog *>("routeMigrationDialog");
            QVERIFY(dlg);
            auto close = qScopeGuard([dlg] { dlg->reject(); });
            const bool selected = entry == u"batch" || entry == u"pointDrop";
            QCOMPARE(dlg->findChild<FluentQt::ComboBox *>("routeMatchMode")->currentIndex(), selected ? 0 : 1);
            auto *target = dlg->findChild<FluentQt::ComboBox *>("routeTargetEndpoint");
            if (entry.endsWith("Drop"))
                QCOMPARE(selectedValue(target), "CAN1");
            else
                QVERIFY(selectValue(target, "CAN1"));
            QCOMPARE(dlg->findChild<QTableWidget *>("routeMigrationPreview")->rowCount(), selected ? (entry == u"batch" ? 2 : 1) : 3);
            reviewed = true;
            close.dismiss();
            dlg->yesButton()->click();
        });
        if (entry == u"batch") {
            w->findChild<QPushButton *>("batchPointRoutes")->click();
        } else if (entry == u"menu") {
            emit tree->customContextMenuRequested(tree->visualItemRect(root).center());
            auto *menu = tree->findChild<FluentQt::RoundMenu *>("topologyRouteMenu");
            QVERIFY(menu && menu->isVisible());
            auto *action = menu->menuActions().first();
            menu->hide();
            action->trigger();
        } else {
            std::unique_ptr<QMimeData> mime(entry == u"pointDrop"
                ? view->model()->mimeData(view->selectionModel()->selectedIndexes())
                : tree->model()->mimeData(tree->selectionModel()->selectedIndexes()));
            QVERIFY(mime);
            const auto position = tree->visualItemRect(to).center();
            QDragEnterEvent enter(QPointF(position), Qt::CopyAction, mime.get(), Qt::LeftButton, {});
            QApplication::sendEvent(tree->viewport(), &enter);
            QVERIFY(enter.isAccepted());
            QDropEvent drop(position, Qt::CopyAction, mime.get(), Qt::LeftButton, {});
            QApplication::sendEvent(tree->viewport(), &drop);
            QVERIFY(drop.isAccepted());
        }
        QVERIFY(reviewed);
        const auto migrated = designer.snapshot();
        QCOMPARE(findDataPoint(migrated.logic, "A").value("binding").toObject().value("sourceEndpoint").toString(), "CAN1");
        QCOMPARE(findDataPoint(migrated.logic, "B").value("binding").toObject().value("sourceEndpoint").toString(),
                 entry == u"pointDrop" ? "CAN0" : "CAN1");
        const auto send = designer.findChild<DesignScene *>()->findItem("send")->properties();
        QCOMPARE(send.value("commandEndpoint").toString(), entry == u"menu" || entry == u"channelDrop" ? "CAN1" : "CAN0");
        QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(designer.snapshot().toJson(), before);
        QVERIFY(!designer.canUndo());
    }

    void channelAndTcpRowEditorsMigrateRemovedEndpoints_data()
    {
        QTest::addColumn<bool>("tcp");
        QTest::newRow("remove-CAN1") << false;
        QTest::newRow("change-IPv6-peer") << true;
    }

    void channelAndTcpRowEditorsMigrateRemovedEndpoints()
    {
        QFETCH(bool, tcp);
        QTemporaryDir dir;
        Project p;
        const auto id = tcp ? "plc" : "can";
        const auto old = tcp ? "[2001:db8::1]:502" : "CAN1";
        const auto next = tcp ? "[2001:db8::5]:502" : "CAN0";
        const QJsonObject network{{"id", id}, {"type", "TcpConfigCard"}, {"properties", QJsonObject{
            {"tcpTargets", QJsonArray{QJsonObject{{"host", "2001:db8::1"}, {"port", 502}}}}}}};
        p.widgets = {tcp ? network : card({{"defaultAdapter", CanAdapter::Virtual}, {"canChannels",
            QJsonArray{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}}}}})};
        p.logic = {{"points", QJsonArray{QJsonObject{{"name", "Speed"}, {"binding", QJsonObject{
            {"sourceCardId", id}, {"sourceEndpoint", old}, {"key", "speed"}}}}}}};
        QString error;
        const auto path = dir.filePath("editor.uidp");
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1240, 850);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.revealCanvasItem(id);
        auto *editor = designer.findChild<PropertyEditor *>();
        const auto before = designer.snapshot().toJson();
        auto *button = editor->widget()->findChild<QPushButton *>(tcp ? "editTcpTargets" : "editCanChannelsButton");
        QVERIFY(button);
        bool accepted = false;
        QTimer review;
        review.setInterval(15);
        connect(&review, &QTimer::timeout, &designer, [&] {
            auto *dlg = designer.findChild<AppDialog *>("cardRouteMigrationDialog");
            if (!dlg || !dlg->isVisible())
                return;
            review.stop();
            auto close = qScopeGuard([dlg] { dlg->reject(); });
            QCOMPARE(selectedValue(dlg->findChild<FluentQt::ComboBox *>("routeTargetEndpoint")), next);
            QCOMPARE(designer.snapshot().toJson(), before);
            accepted = true;
            close.dismiss();
            dlg->yesButton()->click();
        });
        QTimer::singleShot(0, &designer, [&] {
            auto *rows = designer.findChild<QTableWidget *>(tcp ? "tcpTargetsRows" : "canChannelConfigurationRows");
            QVERIFY(rows);
            AppDialog *dlg = nullptr;
            for (auto *parent = rows->parentWidget(); parent && !dlg; parent = parent->parentWidget())
                dlg = qobject_cast<AppDialog *>(parent);
            QVERIFY(dlg);
            if (tcp)
                rows->item(0, 1)->setText("2001:0db8::5");
            else {
                rows->setCurrentCell(1, 0);
                dlg->findChild<QPushButton *>("removeCanChannel")->click();
            }
            review.start();
            dlg->yesButton()->click();
        });
        button->click();
        QTRY_VERIFY(accepted);
        QTRY_COMPARE(findDataPoint(designer.snapshot().logic, "Speed").value("binding").toObject().value("sourceEndpoint").toString(), next);
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), before);
        QVERIFY(!designer.canUndo());
    }

    void browsedDbcAndImportedPointsShareUndo_data()
    {
        QTest::addColumn<bool>("multi");
        QTest::newRow("card-file") << false;
        QTest::newRow("channel-override") << true;
    }

    void browsedDbcAndImportedPointsShareUndo()
    {
        QFETCH(bool, multi);
        QTemporaryDir dir;
        const auto path = dir.filePath("browse.uidp");
        QVERIFY(writeFixture(dir.filePath("old.dbc"), classicDbc));
        QVERIFY(writeFixture(dir.filePath("next.dbc"), fdDbc));
        Project p;
        QJsonObject props{{"dbcFile", "old.dbc"}, {"defaultAdapter", CanAdapter::Virtual}, {"canFd", true}};
        if (multi)
            props.insert("canChannels", QJsonArray{QJsonObject{{"id", "CAN0"}}, QJsonObject{{"id", "CAN1"}, {"name", "B"}}});
        p.widgets = {card(props)};
        QString error;
        QVERIFY2(p.saveForEditing(path, &error), qPrintable(error));
        DesignerPage designer;
        designer.resize(1240, 850);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>("projectLogicButton")->click();
        auto *w = designer.findChild<ProjectLogicWorkspace *>();
        const auto original = designer.snapshot().toJson();
        auto *button = w->findChild<QPushButton *>("importDbcPoints");
        for (bool accept : {false, true}) {
            QTimer::singleShot(0, w, [&, accept] {
                auto *dlg = w->window()->findChild<AppDialog *>("dbcPointImportDialog");
                QVERIFY(dlg);
                QTimer::singleShot(6000, dlg, &QDialog::reject);
                if (multi)
                    QVERIFY(selectValue(dlg->findChild<FluentQt::ComboBox *>("dbcImportEndpoint"), "CAN1"));
                QTimer::singleShot(0, dlg, [&] {
                    auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                    QVERIFY(file);
                    QTimer::singleShot(4000, file, &QDialog::reject);
                    file->setDirectory(dir.path());
                    file->selectFile(QStringLiteral("next.dbc"));
                    QVERIFY(QMetaObject::invokeMethod(file, "accept", Qt::QueuedConnection));
                });
                dlg->findChild<QPushButton *>("browseImportDbc")->click();
                QCOMPARE(dlg->findChild<QTableWidget *>("dbcImportSignals")->item(0, 2)->text(), "Diagnostics.Code");
                QCOMPARE(designer.snapshot().toJson(), original);
                (accept ? dlg->yesButton() : dlg->cancelButton())->click();
            });
            button->click();
            if (!accept) {
                QCOMPARE(designer.snapshot().toJson(), original);
                QVERIFY(!designer.canUndo());
            }
        }
        const auto imported = designer.snapshot();
        const auto sources = designerCanSources(imported.widgets);
        QCOMPARE(sources.last().properties.value("dbcFile").toString(), "next.dbc");
        if (multi)
            QCOMPARE(sources.first().properties.value("dbcFile").toString(), "old.dbc");
        QCOMPARE(findDataPoint(imported.logic, "Code").value("binding").toObject().value("sourceEndpoint").toString(),
                 multi ? QStringLiteral("CAN1") : QString());
        designer.undo();
        QCOMPARE(designer.snapshot().toJson(), original);
        QVERIFY(!designer.canUndo());
    }

    void designerPresetsAndChannelDialogPersistOverrides()
    {
        Project project;
        const std::unique_ptr<CanvasItem> item(CanvasItem::fromJson(card({{"defaultAdapter", CanAdapter::Virtual}}), {}));
        QVERIFY(item);
        PropertyEditor editor;
        editor.setProject(&project);
        editor.showItem(item.get());
        editor.resize(900, 790);
        editor.show();
        auto *preset = editor.findChild<FluentQt::ComboBox *>("canChannelPreset");
        auto *configure = editor.findChild<QPushButton *>("editCanChannelsButton");
        QVERIFY(preset && configure);
        QVERIFY(selectValue(preset, QStringLiteral("2")));
        QCOMPARE(configuredCanChannels(item->properties()).size(), 2);

        QTimer::singleShot(0, &editor, [&] {
            auto *channels = editor.findChild<AppDialog *>("canChannelsEditor");
            QVERIFY(channels);
            auto *rows = channels->findChild<QTableWidget *>("canChannelConfigurationRows");
            auto *add = channels->findChild<QPushButton *>("addCanChannel");
            auto *edit = channels->findChild<QPushButton *>("editCanChannelParameters");
            QVERIFY(rows && add && edit);
            QCOMPARE(rows->rowCount(), 2);
            add->click();
            QCOMPARE(rows->rowCount(), 3);
            QCOMPARE(rows->item(2, 0)->text(), QStringLiteral("CAN2"));
            QTimer::singleShot(0, &editor, [&] {
                auto *details = editor.findChild<AppDialog *>("canChannelParametersEditor");
                QVERIFY(details);
                auto *name = details->findChild<QLineEdit *>("canEditChannelName");
                auto *bus = details->findChild<FluentQt::EditableComboBox *>("canEditPhysicalChannel");
                auto *dbc = details->findChild<QLineEdit *>("canEditDbcFile");
                QVERIFY(name && bus && dbc);
                name->setText(QStringLiteral("Test bus"));
                bus->setCurrentText(QStringLiteral("vcan2"));
                dbc->setText(QStringLiteral("test.dbc"));
                details->yesButton()->click();
            });
            edit->click();
            channels->yesButton()->click();
        });
        configure->click();
        const auto channels = configuredCanChannels(item->properties());
        QCOMPARE(channels.size(), 3);
        QCOMPARE(channels.last().id, QStringLiteral("CAN2"));
        QCOMPARE(channels.last().channel, QStringLiteral("vcan2"));
        QCOMPARE(channels.last().name, QStringLiteral("Test bus"));
        QCOMPARE(channels.last().dbcFile, QStringLiteral("test.dbc"));
        QVERIFY(selectValue(preset, QStringLiteral("4")));
        const auto four = configuredCanChannels(item->properties());
        QCOMPARE(four.size(), 4);
        QCOMPARE(four.at(2), channels.last());
        QVERIFY(selectValue(preset, QStringLiteral("0")));
        QVERIFY(configuredCanChannels(item->properties()).isEmpty());
    }

    void projectAutoRecoverySavesOnEditAndClearsOnSaveOrClose()
    {
        QTemporaryDir projectDir;
        QTemporaryDir recoveryDir;
        QVERIFY(projectDir.isValid() && recoveryDir.isValid());

        Project initial;
        initial.appName = QStringLiteral("RecoverySaveTest");
        const QString path = projectDir.filePath(QStringLiteral("test.uidp"));
        QString error;
        QVERIFY2(initial.saveForEditing(path, &error), qPrintable(error));

        DesignerPage designer;
        designer.setRecoveryDirectory(recoveryDir.path());
        designer.setRecoveryIntervals(30, 100);
        QVERIFY(designer.openProject(path));

        designer.applyProjectEdit([](Project &p) {
            p.logic.insert(QStringLiteral("points"),
                           QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Speed")},
                                                  {QStringLiteral("initialValue"), 42}}});
        });
        QTRY_COMPARE(QDir(recoveryDir.path()).entryList({QStringLiteral("*.recovery.json")}, QDir::Files).size(), 1);

        QVERIFY(designer.save());
        QCOMPARE(QDir(recoveryDir.path()).entryList({QStringLiteral("*.recovery.json")}, QDir::Files).size(), 0);
        QCOMPARE(QDir(recoveryDir.path()).entryList({QStringLiteral("*.lock")}, QDir::Files).size(), 0);

        designer.applyProjectEdit([](Project &p) {
            p.logic.insert(QStringLiteral("points"),
                           QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Speed")},
                                                  {QStringLiteral("initialValue"), 99}}});
        });
        QTRY_COMPARE(QDir(recoveryDir.path()).entryList({QStringLiteral("*.recovery.json")}, QDir::Files).size(), 1);
        designer.clearRecovery();
        QCOMPARE(QDir(recoveryDir.path()).entryList({QStringLiteral("*.recovery.json")}, QDir::Files).size(), 0);
    }

    void projectAutoRecoveryRestoresOrphanedProjectWithRelativeAssets()
    {
        QTemporaryDir projectDir;
        QTemporaryDir recoveryDir;
        QVERIFY(projectDir.isValid() && recoveryDir.isValid());
        QVERIFY(QDir(projectDir.path()).mkpath(QStringLiteral("assets")));

        Project saved;
        saved.appName = QStringLiteral("AssetRecovery");
        saved.widgets.append(QJsonObject{
            {"id", "img1"},
            {"type", "ImageDisplay"},
            {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 100}, {"h", 100}}},
            {"properties", QJsonObject{{"imagePath", "assets/panel.png"}}},
        });
        const QString path = projectDir.filePath(QStringLiteral("asset_app.uidp"));
        QString error;
        QVERIFY2(saved.saveForEditing(path, &error), qPrintable(error));

        {
            // Simulate an active session that exited abruptly without clearing its recovery snapshot.
            ProjectRecoveryStore crashedStore(recoveryDir.path());
            Project unsaved = saved;
            unsaved.filePath = path;
            unsaved.widgets.append(QJsonObject{
                {"id", "lblRecovered"},
                {"type", "Label"},
                {"geometry", QJsonObject{{"x", 140}, {"y", 10}, {"w", 140}, {"h", 32}}},
                {"properties", QJsonObject{{"text", "RecoveredEdit"}}},
            });
            QVERIFY2(crashedStore.saveSnapshot(unsaved, unsaved.toJson(), &error), qPrintable(error));
        }

        DesignerPage designer;
        designer.setRecoveryDirectory(recoveryDir.path());
        const auto entries = designer.orphanedRecoveries();
        QCOMPARE(entries.size(), 1);
        QVERIFY(designer.loadRecovered(entries.first()));
        QVERIFY(designer.isModified());
        const Project restored = designer.snapshot();
        QCOMPARE(QFileInfo(restored.filePath).canonicalFilePath(), QFileInfo(path).canonicalFilePath());
        QCOMPARE(QFileInfo(restored.assetBaseDir()).canonicalFilePath(),
                 QFileInfo(projectDir.path()).canonicalFilePath());
        QCOMPARE(restored.widgets.size(), 2);

        // Old orphaned entry was replaced by current active session and clears once saved back to original path.
        QVERIFY(designer.save());
        QVERIFY(!designer.isModified());
        QCOMPARE(designer.orphanedRecoveries().size(), 0);
        Project reloaded;
        QVERIFY2(Project::loadForEditing(path, &reloaded, &error), qPrintable(error));
        QCOMPARE(reloaded.widgets.size(), 2);
    }

    void templateAutoRecoveryPreservesAssetBaseDirOverride()
    {
        QTemporaryDir templateDir;
        QTemporaryDir recoveryDir;
        QVERIFY(templateDir.isValid());
        QVERIFY(recoveryDir.isValid());

        {
            ProjectRecoveryStore crashedStore(recoveryDir.path());
            Project unsavedTemplate;
            unsavedTemplate.appName = QStringLiteral("RecoveredTemplateApp");
            unsavedTemplate.filePath.clear();
            unsavedTemplate.setAssetBaseDir(templateDir.path());
            unsavedTemplate.widgets.append(QJsonObject{
                {"id", "img1"},
                {"type", "ImageDisplay"},
                {"geometry", QJsonObject{{"x", 10}, {"y", 10}, {"w", 100}, {"h", 100}}},
                {"properties", QJsonObject{{"imagePath", "assets/template.png"}}},
            });
            QString error;
            QVERIFY2(crashedStore.saveSnapshot(unsavedTemplate, unsavedTemplate.toJson(), &error), qPrintable(error));
        }

        DesignerPage designer;
        designer.setRecoveryDirectory(recoveryDir.path());
        const auto entries = designer.orphanedRecoveries();
        QCOMPARE(entries.size(), 1);
        QVERIFY(designer.loadRecovered(entries.first()));
        const Project restored = designer.snapshot();
        QVERIFY(restored.filePath.isEmpty());
        QCOMPARE(QFileInfo(restored.assetBaseDirOverride()).canonicalFilePath(),
                 QFileInfo(templateDir.path()).canonicalFilePath());
        QCOMPARE(QFileInfo(restored.assetBaseDir()).canonicalFilePath(),
                 QFileInfo(templateDir.path()).canonicalFilePath());
        QCOMPARE(QFileInfo(restored.resourceAnchorDir()).canonicalFilePath(),
                 QFileInfo(templateDir.path()).canonicalFilePath());
    }

    void projectAutoRecoveryIsolatesLiveInstances()
    {
        QTemporaryDir recoveryDir;
        QVERIFY(recoveryDir.isValid());

        ProjectRecoveryStore liveA(recoveryDir.path());
        Project project;
        project.appName = QStringLiteral("LiveSession");
        QString error;
        QVERIFY2(liveA.saveSnapshot(project, project.toJson(), &error), qPrintable(error));

        ProjectRecoveryStore liveB(recoveryDir.path());
        QCOMPARE(liveB.scanOrphaned().size(), 0);
    }

    void mainWindowAutoRecoveryDialogAcceptAndDiscard()
    {
        QTemporaryDir recoveryDir;
        QVERIFY(recoveryDir.isValid());

        const auto createOrphan = [&](const QString &name) {
            ProjectRecoveryStore store(recoveryDir.path());
            Project p;
            p.appName = name;
            p.widgets.append(QJsonObject{
                {"id", "lbl1"},
                {"type", "Label"},
                {"geometry", QJsonObject{{"x", 20}, {"y", 20}, {"w", 160}, {"h", 32}}},
                {"properties", QJsonObject{{"text", name}}},
            });
            QString error;
            QVERIFY2(store.saveSnapshot(p, p.toJson(), &error), qPrintable(error));
        };

        createOrphan(QStringLiteral("DiscardMe"));
        MainWindow window;
        window.designer()->setRecoveryDirectory(recoveryDir.path());
        window.show();

        QTimer::singleShot(0, &window, [&] {
            auto *dlg = window.findChild<QDialog *>(QStringLiteral("projectRecoveryDialog"));
            QVERIFY(dlg);
            auto *discard = dlg->findChild<QPushButton *>(QStringLiteral("recoveryDiscardButton"));
            QVERIFY(discard);
            discard->click();
        });
        QVERIFY(!window.checkAutoRecovery());
        QCOMPARE(window.designer()->orphanedRecoveries().size(), 0);

        createOrphan(QStringLiteral("RestoreMe"));
        QTimer::singleShot(0, &window, [&] {
            auto *dlg = window.findChild<QDialog *>(QStringLiteral("projectRecoveryDialog"));
            QVERIFY(dlg);
            auto *accept = dlg->findChild<QPushButton *>(QStringLiteral("recoveryAcceptButton"));
            QVERIFY(accept);
            accept->click();
        });
        QVERIFY(window.checkAutoRecovery());
        QVERIFY(window.designer()->isModified());
        QCOMPARE(window.designer()->snapshot().appName, QStringLiteral("RestoreMe"));
        window.designer()->clearRecovery();
    }

    void editingPointDetailsPreservesBindingFormWidgets()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto mapFixture = QFINDTESTDATA("data/device.mbmap.json");
        QVERIFY(QFile::copy(mapFixture, dir.filePath(QStringLiteral("device.mbmap.json"))));

        Project project;
        project.filePath = dir.filePath(QStringLiteral("points_perf.uidp"));
        project.widgets = QJsonArray{
            QJsonObject{{"id", "plc"}, {"type", "TcpConfigCard"},
                        {"properties", QJsonObject{{"defaultParser", "modbus_tcp"},
                                                   {"modbusMapFile", "device.mbmap.json"}}}},
        };
        project.logic = QJsonObject{
            {"points", QJsonArray{
                QJsonObject{{"name", "OutletTemp"}, {"unit", "C"}, {"binding", QJsonObject{
                    {"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"},
                    {"mbArea", ModbusArea::HoldingRegisters}, {"mbRegIndex", 100},
                    {"mbDataType", "int16"}, {"mbScale", 0.1}, {"mbMapKey", "outlet"}}}},
                QJsonObject{{"name", "FlowRate"}, {"unit", "L/s"}, {"binding", QJsonObject{
                    {"parseMode", ParseMode::Modbus}, {"sourceCardId", "plc"},
                    {"mbArea", QStringLiteral("输入寄存器")}, {"mbRegIndex", 65534},
                    {"mbDataType", "float32"}, {"mbMapKey", "flow"}}}},
            }},
            {"rules", QJsonArray{
                QJsonObject{{"id", "r1"}, {"name", "CheckTemp"}, {"trigger", AutomationTrigger::ConditionRising},
                            {"condition", QStringLiteral("T[\"OutletTemp\"] > 50")},
                            {"actions", QJsonArray{QJsonObject{
                                {"kind", AutomationActionKind::WritePoint},
                                {"target", "OutletTemp"},
                                {"expression", "25"}}}}},
            }},
        };
        QString error;
        QVERIFY2(project.save(project.filePath, &error), qPrintable(error));

        MainWindow window;
        window.openProject(project.filePath);
        auto *dataPage = window.findChild<ProjectDataPage *>();
        QVERIFY(dataPage);
        dataPage->open(QStringLiteral("points"));
        QCoreApplication::processEvents();

        auto *table = dataPage->findChild<QTableView *>(QStringLiteral("projectDataPoints"));
        auto *unitEdit = dataPage->findChild<QLineEdit *>(QStringLiteral("pointUnit"));
        QVERIFY(table && unitEdit);
        table->selectRow(0);
        QCoreApplication::processEvents();

        QPointer<QLineEdit> scaleEdit = dataPage->findChild<QLineEdit *>(QStringLiteral("binding.mbScale"));
        QVERIFY(scaleEdit);

        // Typing into pointUnit must NOT destroy/recreate DevicePointForm's binding editors
        unitEdit->setText(QStringLiteral("°C"));
        QCoreApplication::processEvents();
        QVERIFY(scaleEdit);
        QCOMPARE(dataPage->findChild<QLineEdit *>(QStringLiteral("binding.mbScale")), scaleEdit.data());
        QCOMPARE(findDataPoint(window.designer()->snapshot().logic, QStringLiteral("OutletTemp"))
                     .value(QStringLiteral("unit")).toString(),
                 QStringLiteral("°C"));
        QCOMPARE(table->model()->index(0, PointTableModel::Unit).data().toString(), QStringLiteral("°C"));

        // Typing into binding.mbScale must also keep the editor alive and commit synchronously
        scaleEdit->setText(QStringLiteral("0.25"));
        QCoreApplication::processEvents();
        QVERIFY(scaleEdit);
        QCOMPARE(dataPage->findChild<QLineEdit *>(QStringLiteral("binding.mbScale")), scaleEdit.data());
        QCOMPARE(findDataPoint(window.designer()->snapshot().logic, QStringLiteral("OutletTemp"))
                     .value(QStringLiteral("binding")).toObject().value(QStringLiteral("mbScale")).toDouble(),
                 0.25);

        // Switching to the rules tab must synchronously flush lazy rule refreshes
        dataPage->open(QStringLiteral("rules"));
        QCoreApplication::processEvents();
        auto *rulesTable = dataPage->findChild<QTableWidget *>(QStringLiteral("automationRulesTable"));
        if (!rulesTable) {
            for (auto *tw : dataPage->findChildren<QTableWidget *>()) {
                if (tw->rowCount() == 1 && tw->columnCount() >= 5 && tw->item(0, 1) &&
                    tw->item(0, 1)->text() == QLatin1String("CheckTemp")) {
                    rulesTable = tw;
                    break;
                }
            }
        }
        QVERIFY(rulesTable);
        QCOMPARE(rulesTable->rowCount(), 1);
        QVERIFY(rulesTable->item(0, 1)->data(Qt::UserRole + 2).toString().isEmpty());
    }

    void alarmsPageDebounceAndHysteresisEditing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        Project project;
        QJsonArray points;
        points.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("temp")},
                                  {QStringLiteral("initialValue"), 25.0}});
        QJsonArray alarms;
        alarms.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("OverTemp")},
                                  {QStringLiteral("condition"), QStringLiteral("T[\"temp\"] > 80")},
                                  {QStringLiteral("level"), 2},
                                  {QStringLiteral("ackRequired"), true}});
        project.logic.insert(QStringLiteral("points"), points);
        project.logic.insert(QStringLiteral("alarms"), alarms);
        QCOMPARE(project.toJson().value(QStringLiteral("version")).toString(), QStringLiteral("1.3"));

        const QString path = dir.filePath(QStringLiteral("alarm_debounce.uidp"));
        QString error;
        QVERIFY2(project.saveForEditing(path, &error), qPrintable(error));

        DesignerPage designer;
        designer.resize(1280, 840);
        designer.show();
        QVERIFY(designer.openProject(path));
        designer.findChild<QPushButton *>(QStringLiteral("projectLogicButton"))->click();
        auto *workspace = designer.findChild<ProjectLogicWorkspace *>();
        QVERIFY(workspace);
        workspace->open(QStringLiteral("alarms"), QStringLiteral("OverTemp"));

        auto *clearCondition = workspace->findChild<QLineEdit *>(QStringLiteral("alarmClearCondition"));
        auto *raiseDelay = workspace->findChild<QSpinBox *>(QStringLiteral("alarmRaiseDelay"));
        auto *clearDelay = workspace->findChild<QSpinBox *>(QStringLiteral("alarmClearDelay"));
        QVERIFY(clearCondition && raiseDelay && clearDelay);

        clearCondition->setText(QStringLiteral("T[\"temp\"] <= 75"));
        raiseDelay->setValue(1500);
        clearDelay->setValue(3000);

        const Project updated = designer.snapshot();
        const QJsonObject alarmAfterSet = updated.logic.value(QStringLiteral("alarms")).toArray().at(0).toObject();
        QCOMPARE(alarmAfterSet.value(QStringLiteral("clearCondition")).toString(), QStringLiteral("T[\"temp\"] <= 75"));
        QCOMPARE(alarmAfterSet.value(QStringLiteral("raiseDelayMs")).toInt(), 1500);
        QCOMPARE(alarmAfterSet.value(QStringLiteral("clearDelayMs")).toInt(), 3000);
        const QJsonObject updatedJson = updated.toJson();
        QCOMPARE(updatedJson.value(QStringLiteral("version")).toString(), QStringLiteral("1.5"));
        QVERIFY2(Project::validate(updatedJson, &error), qPrintable(error));

        clearCondition->setText(QString());
        raiseDelay->setValue(0);
        clearDelay->setValue(0);

        const Project cleared = designer.snapshot();
        const QJsonObject alarmAfterClear = cleared.logic.value(QStringLiteral("alarms")).toArray().at(0).toObject();
        QVERIFY(!alarmAfterClear.contains(QStringLiteral("clearCondition")));
        QVERIFY(!alarmAfterClear.contains(QStringLiteral("raiseDelayMs")));
        QVERIFY(!alarmAfterClear.contains(QStringLiteral("clearDelayMs")));
        const QJsonObject clearedJson = cleared.toJson();
        QCOMPARE(clearedJson.value(QStringLiteral("version")).toString(), QStringLiteral("1.3"));
        QVERIFY2(Project::validate(clearedJson, &error), qPrintable(error));
    }

    void previewPageDiagnosticsSimulatorAndIsolationBanner()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        Project project;
        project.appName = QStringLiteral("PreviewDiagSimTest");
        project.filePath = dir.filePath(QStringLiteral("preview_diag_sim.uidp"));
        QJsonArray points;
        points.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("temp")},
                                  {QStringLiteral("initialValue"), 22.5},
                                  {QStringLiteral("unit"), QStringLiteral("°C")}});
        project.logic.insert(QStringLiteral("points"), points);

        PreviewPage preview;
        preview.resize(1100, 760);
        preview.setProject(project);
        preview.show();

        QPushButton *runBtn = nullptr;
        for (auto *btn : preview.findChildren<QPushButton *>()) {
            if (btn->text() == PreviewPage::tr("运行预览")) {
                runBtn = btn;
                break;
            }
        }
        QVERIFY(runBtn);
        runBtn->click();
        QVERIFY(preview.isRunning());

        auto *commDiagBtn = preview.findChild<QPushButton *>(QStringLiteral("openCommDiagnostics"));
        auto *simBtn = preview.findChild<QPushButton *>(QStringLiteral("openPointSimulator"));
        auto *banner = preview.findChild<QWidget *>(QStringLiteral("simulationIsolationBanner"));
        auto *enableIsoBtn = preview.findChild<QPushButton *>(QStringLiteral("simBannerEnableIsolation"));
        auto *stopAllBtn = preview.findChild<QPushButton *>(QStringLiteral("simBannerStopAll"));
        QVERIFY(commDiagBtn && simBtn && banner && enableIsoBtn && stopAllBtn);
        QVERIFY(commDiagBtn->isVisible());
        QVERIFY(simBtn->isVisible());
        QVERIFY(!banner->isVisible());

        auto *surface = preview.findChild<RuntimeSurface *>();
        QVERIFY(surface && surface->context() && surface->context()->pointSimulator());
        auto *sim = surface->context()->pointSimulator();

        PointSimulator::ChannelConfig cfg;
        cfg.mode = PointSimulator::Mode::Manual;
        cfg.manualValue = 88.0;
        sim->setChannel(QStringLiteral("temp"), cfg);

        QVERIFY(banner->isVisible());
        QVERIFY(!enableIsoBtn->isVisible());
        QVERIFY(simBtn->text().contains(QStringLiteral("(1)")));
        auto *bannerLabel = banner->findChild<QLabel *>();
        QVERIFY(bannerLabel);
        QVERIFY(bannerLabel->text().contains(QStringLiteral("真实设备写入已隔离")));

        sim->setWriteIsolationEnabled(false);
        QVERIFY(!sim->isWriteIsolationEnabled());
        QVERIFY(banner->isVisible());
        QVERIFY(enableIsoBtn->isVisible());
        QVERIFY(bannerLabel->text().contains(QStringLiteral("未隔离")));

        enableIsoBtn->click();
        QVERIFY(sim->isWriteIsolationEnabled());
        QVERIFY(!enableIsoBtn->isVisible());

        stopAllBtn->click();
        QCOMPARE(sim->activeSimulationCount(), 0);
        QVERIFY(!banner->isVisible());
        QVERIFY(!simBtn->text().contains(QStringLiteral("(1)")));

        commDiagBtn->click();
        QPointer<QWidget> diagWin;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("commDiagnosticsWindow")) {
                diagWin = w;
                break;
            }
        }
        QVERIFY(diagWin && diagWin->isVisible());
        diagWin->close();
        QTRY_VERIFY(diagWin.isNull());

        simBtn->click();
        QPointer<QWidget> simWin;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("pointSimulatorWindow")) {
                simWin = w;
                break;
            }
        }
        QVERIFY(simWin && simWin->isVisible());
        simWin->close();
        QTRY_VERIFY(simWin.isNull());

        runBtn->click();
        QVERIFY(!preview.isRunning());
        QCoreApplication::processEvents();
    }

    void previewPageDataRecorderButtonLifecycleAndWindowReuse()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        auto findRunButton = [](PreviewPage &page) -> QPushButton * {
            for (auto *btn : page.findChildren<QPushButton *>()) {
                if (btn->text() == PreviewPage::tr("运行预览") || btn->text() == PreviewPage::tr("停止预览"))
                    return btn;
            }
            return nullptr;
        };
        auto findRecorderWindows = []() -> QList<QWidget *> {
            QList<QWidget *> out;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("dataRecorderWindow"))
                    out.append(w);
            }
            return out;
        };

        // 1. Project without data points: openDataRecorder stays hidden both stopped and running.
        Project emptyProject;
        emptyProject.appName = QStringLiteral("NoPointsRecorderTest");
        emptyProject.filePath = dir.filePath(QStringLiteral("no_points.uidp"));

        PreviewPage preview;
        preview.resize(1100, 760);
        preview.setProject(emptyProject);
        preview.show();

        auto *runBtn = findRunButton(preview);
        auto *recorderBtn = preview.findChild<QPushButton *>(QStringLiteral("openDataRecorder"));
        QVERIFY(runBtn && recorderBtn);
        QVERIFY(!preview.isRunning());
        QVERIFY(!recorderBtn->isVisible());

        runBtn->click();
        QVERIFY(preview.isRunning());
        QVERIFY(!recorderBtn->isVisible());

        runBtn->click();
        QVERIFY(!preview.isRunning());
        QVERIFY(!recorderBtn->isVisible());

        // 2. Project with points: hidden while stopped, visible once running; clicking reuses single window.
        Project projectWithPoints;
        projectWithPoints.appName = QStringLiteral("PointsRecorderTest");
        projectWithPoints.filePath = dir.filePath(QStringLiteral("with_points.uidp"));
        projectWithPoints.logic.insert(
            QStringLiteral("points"),
            QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("temp")},
                            {QStringLiteral("initialValue"), 20.0},
                            {QStringLiteral("unit"), QStringLiteral("°C")}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("pressure")},
                            {QStringLiteral("initialValue"), 100.0},
                            {QStringLiteral("unit"), QStringLiteral("kPa")}},
            });

        preview.setProject(projectWithPoints);
        QVERIFY(!recorderBtn->isVisible());

        runBtn->click();
        QVERIFY(preview.isRunning());
        QVERIFY(recorderBtn->isVisible());
        QCOMPARE(recorderBtn->text(), PreviewPage::tr("数据记录"));

        recorderBtn->click();
        QList<QWidget *> wins = findRecorderWindows();
        QCOMPARE(wins.size(), 1);
        QPointer<QWidget> firstWin = wins.first();
        QVERIFY(firstWin && firstWin->isVisible());
        QVERIFY(!firstWin->isModal());

        // Clicking a second time reuses/raises the existing non-modal window without spawning duplicates.
        recorderBtn->click();
        wins = findRecorderWindows();
        QCOMPARE(wins.size(), 1);
        QCOMPARE(wins.first(), firstWin.data());

        // Mode switching toggles mode-specific controls cleanly.
        auto *modeCombo = firstWin->findChild<FluentQt::ComboBox *>(QStringLiteral("recorderModeCombo"));
        auto *intervalSpin = firstWin->findChild<QSpinBox *>(QStringLiteral("recorderIntervalSpin"));
        auto *deadbandSpin = firstWin->findChild<QDoubleSpinBox *>(QStringLiteral("recorderDeadbandSpin"));
        auto *conditionEdit = firstWin->findChild<QLineEdit *>(QStringLiteral("recorderConditionEdit"));
        QVERIFY(modeCombo && intervalSpin && deadbandSpin && conditionEdit);

        const int periodicIdx = modeCombo->findData(int(DataRecorder::Mode::Periodic));
        const int onChangeIdx = modeCombo->findData(int(DataRecorder::Mode::OnChange));
        const int conditionIdx = modeCombo->findData(int(DataRecorder::Mode::Condition));
        QVERIFY(periodicIdx >= 0 && onChangeIdx >= 0 && conditionIdx >= 0);

        modeCombo->setCurrentIndex(periodicIdx);
        QVERIFY(intervalSpin->isVisible());
        QVERIFY(!deadbandSpin->isVisible());
        QVERIFY(!conditionEdit->isVisible());

        modeCombo->setCurrentIndex(onChangeIdx);
        QVERIFY(!intervalSpin->isVisible());
        QVERIFY(deadbandSpin->isVisible());
        QVERIFY(!conditionEdit->isVisible());

        modeCombo->setCurrentIndex(conditionIdx);
        QVERIFY(intervalSpin->isVisible());
        QVERIFY(!deadbandSpin->isVisible());
        QVERIFY(conditionEdit->isVisible());

        modeCombo->setCurrentIndex(periodicIdx);

        firstWin->close();
        QTRY_VERIFY(firstWin.isNull());

        runBtn->click();
        QVERIFY(!preview.isRunning());
        QVERIFY(!recorderBtn->isVisible());
        QCoreApplication::processEvents();
    }

    void previewPageDataRecorderRecordPlaybackAndStopTeardown()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString recDir = dir.filePath(QStringLiteral("recordings"));

        Project project;
        project.appName = QStringLiteral("RecorderPlaybackTest");
        project.filePath = dir.filePath(QStringLiteral("recorder_playback.uidp"));
        project.logic.insert(
            QStringLiteral("points"),
            QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("temp")},
                            {QStringLiteral("initialValue"), 20.0},
                            {QStringLiteral("unit"), QStringLiteral("°C")}},
                QJsonObject{{QStringLiteral("name"), QStringLiteral("pressure")},
                            {QStringLiteral("initialValue"), 100.0},
                            {QStringLiteral("unit"), QStringLiteral("kPa")}},
            });

        QPointer<QWidget> recorderWin;
        qint64 clockMs = 1700000000000LL;
        {
            PreviewPage preview;
            preview.resize(1100, 760);
            preview.setProject(project);
            preview.show();

            QPushButton *runBtn = nullptr;
            for (auto *btn : preview.findChildren<QPushButton *>()) {
                if (btn->text() == PreviewPage::tr("运行预览")) {
                    runBtn = btn;
                    break;
                }
            }
            auto *recorderBtn = preview.findChild<QPushButton *>(QStringLiteral("openDataRecorder"));
            QVERIFY(runBtn && recorderBtn);

            runBtn->click();
            QVERIFY(preview.isRunning());
            QVERIFY(recorderBtn->isVisible());

            auto *surface = preview.findChild<RuntimeSurface *>();
            QVERIFY(surface && surface->context() && surface->context()->dataRecorder() &&
                    surface->context()->projectData());
            auto *recorder = surface->context()->dataRecorder();
            auto *projectData = surface->context()->projectData();

            recorder->setClock([&clockMs]() { return clockMs; });

            recorderBtn->click();
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == QLatin1String("dataRecorderWindow")) {
                    recorderWin = w;
                    break;
                }
            }
            QVERIFY(recorderWin && recorderWin->isVisible());

            // Configure temp output directory and long interval in Tab 0, then start recording.
            auto *intervalSpin = recorderWin->findChild<QSpinBox *>(QStringLiteral("recorderIntervalSpin"));
            auto *dirEdit = recorderWin->findChild<QLineEdit *>(QStringLiteral("recorderDirEdit"));
            auto *sqliteCheck = recorderWin->findChild<QCheckBox *>(QStringLiteral("recorderSqliteCheck"));
            auto *csvCheck = recorderWin->findChild<QCheckBox *>(QStringLiteral("recorderCsvCheck"));
            auto *toggleBtn = recorderWin->findChild<QPushButton *>(QStringLiteral("recorderToggleButton"));
            QVERIFY(intervalSpin && dirEdit && sqliteCheck && csvCheck && toggleBtn);

            intervalSpin->setValue(60000);
            dirEdit->setText(recDir);
            sqliteCheck->setChecked(true);
            csvCheck->setChecked(true);
            toggleBtn->click();

            QVERIFY(recorder->isRecording());
            QCOMPARE(recorderBtn->text(), PreviewPage::tr("记录中"));
            QVERIFY(!dirEdit->isEnabled());

            // Record 3 deterministic samples via recordNow() + flush().
            QVERIFY(projectData->setParameter(QStringLiteral("temp"), QStringLiteral("20")));
            QVERIFY(projectData->setParameter(QStringLiteral("pressure"), QStringLiteral("100")));
            recorder->recordNow();

            clockMs += 1000;
            QVERIFY(projectData->setParameter(QStringLiteral("temp"), QStringLiteral("30")));
            QVERIFY(projectData->setParameter(QStringLiteral("pressure"), QStringLiteral("110")));
            recorder->recordNow();

            clockMs += 1000;
            QVERIFY(projectData->setParameter(QStringLiteral("temp"), QStringLiteral("40")));
            QVERIFY(projectData->setParameter(QStringLiteral("pressure"), QStringLiteral("120")));
            recorder->recordNow();

            recorder->flush();
            const DataRecorder::Status midStatus = recorder->status();
            QCOMPARE(midStatus.recordedRows, quint64(3));
            QCOMPARE(midStatus.recordedSamples, quint64(6));

            // Stop recording via toggle button and confirm button text restores.
            toggleBtn->click();
            QVERIFY(!recorder->isRecording());
            QCOMPARE(recorderBtn->text(), PreviewPage::tr("数据记录"));
            QVERIFY(dirEdit->isEnabled());

            const QString sqlitePath = recorder->effectiveSqlitePath();
            QVERIFY2(QFileInfo::exists(sqlitePath), qPrintable(sqlitePath));
            QVERIFY2(QFileInfo::exists(midStatus.currentCsvPath), qPrintable(midStatus.currentCsvPath));

            // Switch to Tab 1 (historyPlaybackTab), refresh sessions, select session, and run query.
            auto *tabNav = recorderWin->findChild<FluentQt::SegmentedWidget *>(QStringLiteral("recorderTabNav"));
            auto *tabStack = recorderWin->findChild<QStackedWidget *>(QStringLiteral("recorderTabStack"));
            auto *historyTab = recorderWin->findChild<QWidget *>(QStringLiteral("historyPlaybackTab"));
            auto *dbPathEdit = recorderWin->findChild<QLineEdit *>(QStringLiteral("historyDbPathEdit"));
            auto *refreshBtn = recorderWin->findChild<QPushButton *>(QStringLiteral("historyRefreshBtn"));
            auto *sessionCombo = recorderWin->findChild<FluentQt::ComboBox *>(QStringLiteral("historySessionCombo"));
            auto *pointsList = recorderWin->findChild<QListWidget *>(QStringLiteral("historyPointsList"));
            auto *queryBtn = recorderWin->findChild<QPushButton *>(QStringLiteral("historyQueryBtn"));
            auto *exportBtn = recorderWin->findChild<QPushButton *>(QStringLiteral("historyExportCsvBtn"));
            auto *fitBtn = recorderWin->findChild<QToolButton *>(QStringLiteral("historyFitViewBtn"));
            auto *trendPlot = recorderWin->findChild<FluentQt::RealtimePlotWidget *>(QStringLiteral("historyTrendPlot"));
            auto *bottomTabs = recorderWin->findChild<FluentQt::SegmentedWidget *>(QStringLiteral("historyBottomTabs"));
            auto *bottomStack = recorderWin->findChild<QStackedWidget *>(QStringLiteral("historyBottomStack"));
            auto *statsTable = recorderWin->findChild<QTableWidget *>(QStringLiteral("historyStatsTable"));
            auto *rowsTable = recorderWin->findChild<QTableWidget *>(QStringLiteral("historyRowsTable"));
            QVERIFY(tabNav && tabStack && historyTab && dbPathEdit && refreshBtn && sessionCombo && pointsList &&
                    queryBtn && exportBtn && fitBtn && trendPlot && bottomTabs && bottomStack && statsTable &&
                    rowsTable);

            tabNav->setCurrentItem(QStringLiteral("history"));
            QCOMPARE(tabStack->currentIndex(), 1);
            QCOMPARE(tabStack->currentWidget(), historyTab);

            dbPathEdit->setText(sqlitePath);
            refreshBtn->click();

            QCOMPARE(sessionCombo->count(), 1);
            const qint64 sessionId = sessionCombo->currentData().toLongLong();
            QVERIFY(sessionId > 0);
            QCOMPARE(pointsList->count(), 2);
            QCOMPARE(pointsList->item(0)->checkState(), Qt::Checked);
            QCOMPARE(pointsList->item(1)->checkState(), Qt::Checked);

            queryBtn->click();

            // Trend plot populated with both numeric series (3 samples each).
            QCOMPARE(trendPlot->seriesCount(), 2);
            QCOMPARE(trendPlot->sampleCount(), 3);
            fitBtn->click();

            // Statistics table populated with exact min/max/avg/count for pressure and temp.
            QCOMPARE(statsTable->rowCount(), 2);
            QCOMPARE(statsTable->item(0, 0)->text(), QStringLiteral("pressure"));
            QCOMPARE(statsTable->item(0, 1)->text(), QStringLiteral("100"));
            QCOMPARE(statsTable->item(0, 2)->text(), QStringLiteral("120"));
            QCOMPARE(statsTable->item(0, 3)->text(), QStringLiteral("110"));
            QCOMPARE(statsTable->item(0, 4)->text(), QStringLiteral("3"));
            QCOMPARE(statsTable->item(1, 0)->text(), QStringLiteral("temp"));
            QCOMPARE(statsTable->item(1, 1)->text(), QStringLiteral("20"));
            QCOMPARE(statsTable->item(1, 2)->text(), QStringLiteral("40"));
            QCOMPARE(statsTable->item(1, 3)->text(), QStringLiteral("30"));
            QCOMPARE(statsTable->item(1, 4)->text(), QStringLiteral("3"));

            // Raw rows table populated (3 timestamps * 2 points = 6 rows).
            bottomTabs->setCurrentItem(QStringLiteral("rows"));
            QCOMPARE(bottomStack->currentIndex(), 1);
            QCOMPARE(rowsTable->rowCount(), 6);
            QVERIFY(exportBtn->isEnabled());

            // Verify non-blocking CSV export backend for the queried session and points.
            const QString exportedCsv = dir.filePath(QStringLiteral("exported_history.csv"));
            QString exportError;
            QVERIFY2(HistoryStore::exportQueryToCsv(
                         sqlitePath, sessionId, {QStringLiteral("pressure"), QStringLiteral("temp")}, 0, 0, exportedCsv,
                         &exportError),
                     qPrintable(exportError));
            QFile csvFile(exportedCsv);
            QVERIFY(csvFile.open(QIODevice::ReadOnly));
            const QByteArray csvBytes = csvFile.readAll();
            QVERIFY(csvBytes.startsWith("\xef\xbb\xbf"));
            const QStringList csvLines =
                QString::fromUtf8(csvBytes.mid(3)).split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
            QCOMPARE(csvLines.size(), 7); // 1 header + 6 sample rows

            // Start recording again, then stop preview while recording & window are open:
            // must stop recording cleanly and close/destroy dataRecorderWindow without UAF.
            tabNav->setCurrentItem(QStringLiteral("record"));
            QCOMPARE(tabStack->currentIndex(), 0);
            clockMs += 2000;
            toggleBtn->click();
            QVERIFY(recorder->isRecording());
            QCOMPARE(recorderBtn->text(), PreviewPage::tr("记录中"));

            runBtn->click();
            QVERIFY(!preview.isRunning());
            QVERIFY(!recorder->isRecording());
            QVERIFY(!recorderBtn->isVisible());
            QCOMPARE(recorderBtn->text(), PreviewPage::tr("数据记录"));
            QTRY_VERIFY(recorderWin.isNull());
        }
        // PreviewPage has been destroyed; drain events to catch any late UAF/dangling signals.
        QCoreApplication::processEvents();
        QVERIFY(recorderWin.isNull());
    }

    void previewAndPlayerFaultRecorderAndRecipeButtons()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        auto findRunButton = [](PreviewPage &page) -> QPushButton * {
            for (auto *btn : page.findChildren<QPushButton *>()) {
                if (btn->text() == PreviewPage::tr("运行预览") || btn->text() == PreviewPage::tr("停止预览"))
                    return btn;
            }
            return nullptr;
        };
        auto findTopWindows = [](const QString &objectName) -> QList<QWidget *> {
            QList<QWidget *> out;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == objectName)
                    out.append(w);
            }
            return out;
        };

        Project project;
        project.appName = QStringLiteral("FaultRecipePreviewButtonsTest");
        project.filePath = dir.filePath(QStringLiteral("fault_recipe_buttons.uidp"));
        QJsonArray widgets;
        widgets.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("plc")},
            {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
            {QStringLiteral("properties"),
             QJsonObject{{QStringLiteral("defaultParser"), QStringLiteral("modbus_tcp")}}},
        });
        project.widgets = widgets;

        QJsonArray points;
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("setpoint")},
            {QStringLiteral("group"), QStringLiteral("工艺")},
            {QStringLiteral("unit"), QStringLiteral("°C")},
            {QStringLiteral("initialValue"), 50.0},
        });
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("target_speed")},
            {QStringLiteral("group"), QStringLiteral("电机")},
            {QStringLiteral("unit"), QStringLiteral("rpm")},
            {QStringLiteral("binding"),
             QJsonObject{{QStringLiteral("parseMode"), ParseMode::Modbus},
                         {QStringLiteral("sourceCardId"), QStringLiteral("plc")},
                         {QStringLiteral("mbArea"), ModbusArea::HoldingRegisters},
                         {QStringLiteral("mbRegIndex"), 10},
                         {QStringLiteral("mbDataType"), QStringLiteral("uint16")},
                         {QStringLiteral("mbScale"), 1.0}}},
        });
        QJsonArray alarms;
        alarms.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("OverSpeed")},
            {QStringLiteral("condition"), QStringLiteral("T[\"target_speed\"] > 1000")},
            {QStringLiteral("level"), 2},
            {QStringLiteral("text"), QStringLiteral("超速报警")},
        });
        project.logic.insert(QStringLiteral("points"), points);
        project.logic.insert(QStringLiteral("alarms"), alarms);

        QPointer<QWidget> faultWin;
        QPointer<QWidget> recipeWin;
        const auto cleanupWindows = qScopeGuard([&]() {
            if (faultWin)
                faultWin->close();
            if (recipeWin)
                recipeWin->close();
            QCoreApplication::processEvents();
        });

        {
            PreviewPage preview;
            preview.resize(1100, 760);
            preview.setProject(project);
            preview.show();

            auto *runBtn = findRunButton(preview);
            auto *faultBtn = preview.findChild<QPushButton *>(QStringLiteral("openFaultRecorder"));
            auto *recipeBtn = preview.findChild<QPushButton *>(QStringLiteral("openRecipeManager"));
            QVERIFY(runBtn && faultBtn && recipeBtn);
            QVERIFY(!preview.isRunning());
            QVERIFY(!faultBtn->isVisible());
            QVERIFY(!recipeBtn->isVisible());

            runBtn->click();
            QVERIFY(preview.isRunning());
            QVERIFY(faultBtn->isVisible());
            QVERIFY(recipeBtn->isVisible());
            QCOMPARE(faultBtn->text(), PreviewPage::tr("故障录波"));
            QCOMPARE(recipeBtn->text(), PreviewPage::tr("参数配方"));

            auto *surface = preview.findChild<RuntimeSurface *>();
            QVERIFY(surface && surface->context());
            auto *faultRecorder = surface->context()->faultRecorder();
            auto *recipeManager = surface->context()->recipeManager();
            QVERIFY(faultRecorder && recipeManager);

            FaultRecorder::Config fcfg = faultRecorder->config();
            fcfg.outputDir = dir.filePath(QStringLiteral("fault_out"));
            fcfg.sampleIntervalMs = 5000;
            faultRecorder->setConfig(fcfg);
            recipeManager->setStorageFilePathForTest(dir.filePath(QStringLiteral("recipes.json")));

            QString err;
            QVERIFY2(faultRecorder->setArmed(true, &err), qPrintable(err));
            QVERIFY(faultRecorder->isArmed());
            QCOMPARE(faultBtn->text(), PreviewPage::tr("故障录波 (监测中)"));

            QVERIFY(faultRecorder->setArmed(false));
            QVERIFY(!faultRecorder->isArmed());
            QCOMPARE(faultBtn->text(), PreviewPage::tr("故障录波"));

            // Re-arm and open both singleton Fluent tool windows; clicking twice must reuse existing windows.
            QVERIFY2(faultRecorder->setArmed(true, &err), qPrintable(err));
            QCOMPARE(faultBtn->text(), PreviewPage::tr("故障录波 (监测中)"));

            faultBtn->click();
            QList<QWidget *> faultWins = findTopWindows(QStringLiteral("faultRecorderWindow"));
            QCOMPARE(faultWins.size(), 1);
            faultWin = faultWins.first();
            QVERIFY(faultWin && faultWin->isVisible() && !faultWin->isModal());

            faultBtn->click();
            faultWins = findTopWindows(QStringLiteral("faultRecorderWindow"));
            QCOMPARE(faultWins.size(), 1);
            QCOMPARE(faultWins.first(), faultWin.data());

            recipeBtn->click();
            QList<QWidget *> recipeWins = findTopWindows(QStringLiteral("recipeManagerWindow"));
            QCOMPARE(recipeWins.size(), 1);
            recipeWin = recipeWins.first();
            QVERIFY(recipeWin && recipeWin->isVisible() && !recipeWin->isModal());

            recipeBtn->click();
            recipeWins = findTopWindows(QStringLiteral("recipeManagerWindow"));
            QCOMPARE(recipeWins.size(), 1);
            QCOMPARE(recipeWins.first(), recipeWin.data());

            // Stopping preview disarms recorder, restores label, hides buttons, and closes both tool windows.
            runBtn->click();
            QVERIFY(!preview.isRunning());
            QVERIFY(!faultRecorder->isArmed());
            QCOMPARE(faultBtn->text(), PreviewPage::tr("故障录波"));
            QVERIFY(!faultBtn->isVisible());
            QVERIFY(!recipeBtn->isVisible());
            QTRY_VERIFY(faultWin.isNull());
            QTRY_VERIFY(recipeWin.isNull());
        }
        QCoreApplication::processEvents();
        QVERIFY(faultWin.isNull());
        QVERIFY(recipeWin.isNull());
    }

    void faultRecorderViewWorkflowAndTwoWaySync()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const FluentQt::Theme originalTheme = FluentQt::ThemeManager::instance()->theme();
        const auto restoreTheme = qScopeGuard([originalTheme]() {
            FluentQt::ThemeManager::instance()->setTheme(originalTheme);
            QCoreApplication::processEvents();
        });

        QJsonObject logic;
        QJsonArray points;
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("voltage")},
            {QStringLiteral("group"), QStringLiteral("电源")},
            {QStringLiteral("unit"), QStringLiteral("V")},
            {QStringLiteral("initialValue"), 24.0},
        });
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("current")},
            {QStringLiteral("group"), QStringLiteral("电源")},
            {QStringLiteral("unit"), QStringLiteral("A")},
            {QStringLiteral("initialValue"), 5.0},
        });
        QJsonArray alarms;
        alarms.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("OverVolt")},
            {QStringLiteral("condition"), QStringLiteral("T[\"voltage\"] > 60")},
            {QStringLiteral("level"), 2},
            {QStringLiteral("text"), QStringLiteral("母线过压")},
        });
        logic.insert(QStringLiteral("points"), points);
        logic.insert(QStringLiteral("alarms"), alarms);

        ProjectData data;
        data.configure(logic);
        CommHub hub;
        FaultRecorder recorder(&data, &hub);
        recorder.configureProject(logic, QStringLiteral("FaultViewWorkflowTest"));

        qint64 nowMs = 1700001000000LL;
        recorder.setClock([&nowMs]() { return nowMs; });

        FaultRecorder::Config cfg;
        cfg.outputDir = dir.filePath(QStringLiteral("fault_records"));
        cfg.preTriggerSec = 10;
        cfg.postTriggerSec = 4;
        cfg.sampleIntervalMs = 5000;
        cfg.recordAllPoints = true;
        cfg.capturePackets = true;
        cfg.captureAlarms = true;
        cfg.captureOperations = true;
        cfg.triggerOnAlarm = false; // Manual trigger drives capture while alarm is captured as Alarm event.
        recorder.setConfig(cfg);

        openFaultRecorderDialog(logic, &recorder, nullptr, 0);
        QPointer<QWidget> win;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("faultRecorderWindow")) {
                win = w;
                break;
            }
        }
        QVERIFY(win && win->isVisible());
        const auto closeWin = qScopeGuard([&]() {
            if (win)
                win->close();
            recorder.stop();
            QCoreApplication::processEvents();
        });

        auto *tabNav = win->findChild<FluentQt::SegmentedWidget *>(QStringLiteral("faultTabNav"));
        auto *tabStack = win->findChild<QStackedWidget *>(QStringLiteral("faultTabStack"));
        auto *armBtn = win->findChild<QPushButton *>(QStringLiteral("faultArmButton"));
        auto *manualBtn = win->findChild<QPushButton *>(QStringLiteral("faultManualTriggerButton"));
        auto *jumpPlaybackBtn = win->findChild<QPushButton *>(QStringLiteral("faultJumpPlaybackButton"));
        QVERIFY(tabNav && tabStack && armBtn && manualBtn && jumpPlaybackBtn);
        QCOMPARE(tabStack->currentIndex(), 0);

        // Arm via UI.
        armBtn->click();
        QVERIFY(recorder.isArmed());
        QVERIFY(!recorder.isCapturingPost());

        // Push pre-trigger samples + RX packet (-2.0s) + operation event (-1.0s).
        nowMs += 1000; // t = -2.0s
        QVERIFY(data.setParameter(QStringLiteral("voltage"), QStringLiteral("24.5")));
        QVERIFY(data.setParameter(QStringLiteral("current"), QStringLiteral("5.2")));
        recorder.sampleNow();
        emit hub.rawReceived(QByteArray::fromHex("0103020064B9AF"), DataSource{QStringLiteral("plc"), 0, {}});

        nowMs += 1000; // t = -1.0s
        QVERIFY(data.setParameter(QStringLiteral("voltage"), QStringLiteral("26.0")));
        QVERIFY(data.setParameter(QStringLiteral("current"), QStringLiteral("6.0")));
        recorder.sampleNow();
        recorder.recordOperation(QStringLiteral("操作员"), QStringLiteral("启动加热"), QStringLiteral("heater=1"));

        nowMs += 1000; // t = 0.0s (trigger timestamp)
        const qint64 triggerMs = nowMs;
        QVERIFY(data.setParameter(QStringLiteral("voltage"), QStringLiteral("28.0")));
        QVERIFY(data.setParameter(QStringLiteral("current"), QStringLiteral("6.8")));
        recorder.sampleNow();

        // Trigger manual capture via UI.
        manualBtn->click();
        QVERIFY(recorder.isCapturingPost());

        // Post-trigger: raise OverVolt alarm at +1.0s, then advance to +4.0s and stepCapture() to persist.
        nowMs = triggerMs + 1000;
        QVERIFY(data.setParameter(QStringLiteral("voltage"), QStringLiteral("65.0")));
        QVERIFY(data.setParameter(QStringLiteral("current"), QStringLiteral("12.5")));
        recorder.sampleNow();

        nowMs = triggerMs + 4000;
        recorder.sampleNow();
        recorder.stepCapture();
        QCoreApplication::processEvents();

        QVERIFY(!recorder.isCapturingPost());
        QCOMPARE(recorder.status().capturedFaultCount, quint64(1));

        // Switch to Tab 1 via jump button.
        jumpPlaybackBtn->click();
        QCOMPARE(tabStack->currentIndex(), 1);

        auto *recordsTable = win->findChild<QTableWidget *>(QStringLiteral("faultRecordsTable"));
        auto *eventsTable = win->findChild<QTableWidget *>(QStringLiteral("faultEventsTable"));
        auto *slider = win->findChild<QSlider *>(QStringLiteral("faultTimelineSlider"));
        auto *playheadLabel = win->findChild<QLabel *>(QStringLiteral("faultPlayheadLabel"));
        auto *jumpZeroBtn = win->findChild<QPushButton *>(QStringLiteral("faultJumpZeroButton"));
        auto *eventFilter = win->findChild<FluentQt::ComboBox *>(QStringLiteral("faultEventFilter"));
        auto *waveformPlot = win->findChild<FluentQt::RealtimePlotWidget *>(QStringLiteral("faultWaveformPlot"));
        QVERIFY(recordsTable && eventsTable && slider && playheadLabel && jumpZeroBtn && eventFilter && waveformPlot);

        QCOMPARE(recordsTable->rowCount(), 1);
        QCOMPARE(eventsTable->rowCount(), 4); // PacketRx (-2s), Operation (-1s), Trigger (0s), Alarm (+1s)
        QVERIFY(waveformPlot->seriesCount() >= 2);

        // Initial playhead is at 0.00s.
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("0.00s")), qPrintable(playheadLabel->text()));
        const int zeroSliderVal = slider->value();

        // Two-way sync (Events -> Slider & Playhead): select row 0 (PacketRx at -2.000s).
        eventsTable->setCurrentCell(0, 0);
        QCoreApplication::processEvents();
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("-2.00s")), qPrintable(playheadLabel->text()));
        QVERIFY(slider->value() < zeroSliderVal);

        // Select row 1 (Operation at -1.000s) via click/selection.
        eventsTable->setCurrentCell(1, 0);
        QCoreApplication::processEvents();
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("-1.00s")), qPrintable(playheadLabel->text()));
        QVERIFY(slider->value() < zeroSliderVal);

        // Jump back to 0.0s via faultJumpZeroButton.
        jumpZeroBtn->click();
        QCoreApplication::processEvents();
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("0.00s")), qPrintable(playheadLabel->text()));
        QCOMPARE(slider->value(), zeroSliderVal);
        QCOMPARE(eventsTable->currentRow(), 2); // Trigger event at 0.000s

        // Two-way sync (Slider -> Events & Playhead): drag slider to end (+4.00s), nearest event is Alarm (row 3).
        slider->setValue(slider->maximum());
        QCoreApplication::processEvents();
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("+4.00s")), qPrintable(playheadLabel->text()));
        QCOMPARE(eventsTable->currentRow(), 3);

        // Jump back to 0.0s again.
        jumpZeroBtn->click();
        QCoreApplication::processEvents();
        QVERIFY2(playheadLabel->text().startsWith(QStringLiteral("0.00s")), qPrintable(playheadLabel->text()));

        // Verify faultEventFilter changes visible rows cleanly.
        const auto visibleRows = [](const QTableWidget *table) {
            int count = 0;
            for (int r = 0; r < table->rowCount(); ++r) {
                if (!table->isRowHidden(r))
                    ++count;
            }
            return count;
        };
        QCOMPARE(visibleRows(eventsTable), 4);

        const int triggerIdx = eventFilter->findData(int(FaultEventKind::Trigger));
        const int alarmIdx = eventFilter->findData(int(FaultEventKind::Alarm));
        const int packetRxIdx = eventFilter->findData(int(FaultEventKind::PacketRx));
        const int opIdx = eventFilter->findData(int(FaultEventKind::Operation));
        const int allIdx = eventFilter->findData(-1);
        QVERIFY(triggerIdx >= 0 && alarmIdx >= 0 && packetRxIdx >= 0 && opIdx >= 0 && allIdx >= 0);

        eventFilter->setCurrentIndex(alarmIdx);
        QCOMPARE(visibleRows(eventsTable), 1);
        eventFilter->setCurrentIndex(triggerIdx);
        QCOMPARE(visibleRows(eventsTable), 1);
        eventFilter->setCurrentIndex(packetRxIdx);
        QCOMPARE(visibleRows(eventsTable), 1);
        eventFilter->setCurrentIndex(opIdx);
        QCOMPARE(visibleRows(eventsTable), 1);
        eventFilter->setCurrentIndex(allIdx);
        QCOMPARE(visibleRows(eventsTable), 4);

        // Toggle FluentQt::ThemeManager Dark / Light without crash.
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Dark);
        QCoreApplication::processEvents();
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Light);
        QCoreApplication::processEvents();

        win->close();
        QTRY_VERIFY(win.isNull());
        recorder.stop();
        QCoreApplication::processEvents();
    }

    void recipeManagerViewDiffEditAndApplyWorkflow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const FluentQt::Theme originalTheme = FluentQt::ThemeManager::instance()->theme();
        const auto restoreTheme = qScopeGuard([originalTheme]() {
            FluentQt::ThemeManager::instance()->setTheme(originalTheme);
            QCoreApplication::processEvents();
        });

        QJsonObject logic;
        QJsonArray points;
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("ParamGain")},
            {QStringLiteral("group"), QStringLiteral("控制")},
            {QStringLiteral("decimals"), 1},
            {QStringLiteral("initialValue"), 10.0},
        });
        points.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("DriveSpeed")},
            {QStringLiteral("group"), QStringLiteral("驱动")},
            {QStringLiteral("unit"), QStringLiteral("rpm")},
            {QStringLiteral("decimals"), 0},
            {QStringLiteral("binding"),
             QJsonObject{{QStringLiteral("parseMode"), ParseMode::Modbus},
                         {QStringLiteral("sourceCardId"), QStringLiteral("plc")},
                         {QStringLiteral("mbArea"), ModbusArea::HoldingRegisters},
                         {QStringLiteral("mbRegIndex"), 20},
                         {QStringLiteral("mbDataType"), QStringLiteral("uint16")},
                         {QStringLiteral("mbScale"), 1.0}}},
        });
        logic.insert(QStringLiteral("points"), points);

        ProjectData data;
        data.configure(logic);
        QVERIFY(data.setParameter(QStringLiteral("ParamGain"), QStringLiteral("10.0")));
        data.setSample(QStringLiteral("DriveSpeed"), 1500.0, DataSource{QStringLiteral("plc"), 0, {}},
                       DataQuality::Current);
        data.evaluate();

        RecipeManager manager(&data);
        manager.setStorageFilePathForTest(dir.filePath(QStringLiteral("recipes.json")));
        qint64 clockMs = 1700002000000LL;
        manager.setClock([&clockMs]() { return clockMs; });
        manager.setWriteHandler([&data](const QString &pointName, const QVariant &value, QString *error) {
            if (pointName == QLatin1String("ParamGain")) {
                if (!data.setParameter(pointName, value.toString())) {
                    if (error)
                        *error = QStringLiteral("param write failed");
                    return false;
                }
                return true;
            }
            data.setSample(pointName, value, DataSource{QStringLiteral("plc"), 0, {}}, DataQuality::Current);
            data.evaluate();
            return true;
        });
        manager.configureProject(logic, QStringLiteral("RecipeViewWorkflowTest"));
        QCOMPARE(manager.writablePoints().size(), 2);

        openRecipeManagerDialog(logic, &manager, nullptr);
        QPointer<QWidget> win;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == QLatin1String("recipeManagerWindow")) {
                win = w;
                break;
            }
        }
        QVERIFY(win && win->isVisible());
        const auto closeWin = qScopeGuard([&]() {
            if (win)
                win->close();
            manager.cancelApply();
            QCoreApplication::processEvents();
        });

        auto *recipeList = win->findChild<QListWidget *>(QStringLiteral("recipeList"));
        auto *diffTable = win->findChild<QTableWidget *>(QStringLiteral("recipeDiffTable"));
        auto *selectDiffBtn = win->findChild<QPushButton *>(QStringLiteral("recipeSelectDiffButton"));
        auto *onlyDiffCheck = win->findChild<QCheckBox *>(QStringLiteral("recipeOnlyDiffCheck"));
        auto *applyBtn = win->findChild<QPushButton *>(QStringLiteral("recipeApplyButton"));
        auto *stepIntervalSpin = win->findChild<QSpinBox *>(QStringLiteral("recipeStepIntervalSpin"));
        QVERIFY(recipeList && diffTable && selectDiffBtn && onlyDiffCheck && applyBtn && stepIntervalSpin);

        // Create recipe from current values and select it in the refreshed list.
        const QString recipeId = manager.createRecipeFromCurrent(QStringLiteral("标准工艺"), QStringLiteral("初始值"));
        QVERIFY(!recipeId.isEmpty());
        QCoreApplication::processEvents();
        QCOMPARE(recipeList->count(), 1);
        recipeList->setCurrentRow(0);
        QCoreApplication::processEvents();
        QCOMPARE(diffTable->rowCount(), 2);

        int paramRow = -1;
        int driveRow = -1;
        for (int r = 0; r < diffTable->rowCount(); ++r) {
            const QString ptName = diffTable->item(r, 1)->data(Qt::UserRole).toString();
            if (ptName == QLatin1String("ParamGain"))
                paramRow = r;
            else if (ptName == QLatin1String("DriveSpeed"))
                driveRow = r;
        }
        QVERIFY(paramRow >= 0 && driveRow >= 0);

        const QString equalLabel = RecipeManager::diffStatusLabel(RecipeManager::DiffStatus::Equal);
        const QString diffLabel = RecipeManager::diffStatusLabel(RecipeManager::DiffStatus::Different);
        QCOMPARE(diffTable->item(paramRow, 6)->text(), equalLabel);
        QCOMPARE(diffTable->item(driveRow, 6)->text(), equalLabel);

        // Edit target value cell (column 5) for DriveSpeed -> DriveSpeed becomes "有差异", ParamGain stays "一致".
        diffTable->item(driveRow, 5)->setText(QStringLiteral("1800"));
        QCoreApplication::processEvents();
        QVERIFY2(diffTable->item(driveRow, 6)->text().contains(diffLabel),
                 qPrintable(diffTable->item(driveRow, 6)->text()));
        QCOMPARE(diffTable->item(paramRow, 6)->text(), equalLabel);

        // Click "仅勾选差异项" -> only DriveSpeed is checked.
        selectDiffBtn->click();
        QCOMPARE(diffTable->item(driveRow, 0)->checkState(), Qt::Checked);
        QCOMPARE(diffTable->item(paramRow, 0)->checkState(), Qt::Unchecked);

        // Toggle "仅显示差异项" -> equal row (ParamGain) is hidden, different row (DriveSpeed) stays visible.
        onlyDiffCheck->setChecked(true);
        QVERIFY(diffTable->isRowHidden(paramRow));
        QVERIFY(!diffTable->isRowHidden(driveRow));

        onlyDiffCheck->setChecked(false);
        QVERIFY(!diffTable->isRowHidden(paramRow));
        QVERIFY(!diffTable->isRowHidden(driveRow));

        // Click "写入所选参数" and verify readback verification & live ProjectData update.
        stepIntervalSpin->setValue(0);
        applyBtn->click();
        if (manager.isApplying())
            manager.stepExecution();
        QCoreApplication::processEvents();

        QVERIFY(!manager.isApplying());
        const auto summary = manager.executionSummary();
        QCOMPARE(summary.totalCount, 1);
        QCOMPARE(summary.verifiedCount, 1);
        QCOMPARE(summary.failedCount, 0);
        QCOMPARE(summary.items.size(), 1);
        QCOMPARE(summary.items.first().state, RecipeManager::ItemExecState::Verified);
        QVERIFY2(summary.items.first().message.contains(QStringLiteral("回读校验通过")),
                 qPrintable(summary.items.first().message));

        const QString driveStatusText = diffTable->item(driveRow, 6)->text();
        QVERIFY2(driveStatusText.contains(QStringLiteral("已校验通过")), qPrintable(driveStatusText));
        QCOMPARE(diffTable->item(driveRow, 4)->text(), QStringLiteral("1800"));

        QCOMPARE(data.sample(QStringLiteral("DriveSpeed")).value.toDouble(), 1800.0);
        QCOMPARE(data.sample(QStringLiteral("ParamGain")).value.toDouble(), 10.0);

        // Toggle FluentQt::ThemeManager Dark / Light cleanly and close window.
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Dark);
        QCoreApplication::processEvents();
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Light);
        QCoreApplication::processEvents();

        win->close();
        QTRY_VERIFY(win.isNull());
        QCoreApplication::processEvents();
    }

    void exportBundlesDeploymentSeedsAndRuntimeSelfCheck()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        QTemporaryDir source;
        QTemporaryDir output;
        QVERIFY(source.isValid() && output.isValid());

        RuntimePolicy policy;
        policy.deployment.deploymentId = QStringLiteral("plant-line-01");
        policy.deployment.persistLocalEndpoints = true;
        policy.deployment.autoStartDataRecorder = false;
        policy.deployment.autoArmFaultRecorder = false;

        Project project;
        project.appName = QStringLiteral("PlantRuntimeCheck");
        project.runtimePolicy = policy.toJson();
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TargetSpeed")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 1200.0}}}}};
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                        {QStringLiteral("type"), QStringLiteral("Label")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 16},
                                                                 {QStringLiteral("y"), 16},
                                                                 {QStringLiteral("w"), 180},
                                                                 {QStringLiteral("h"), 32}}},
                        {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Ready")}}}}};

        const QString projectPath = source.filePath(QStringLiteral("plant.uidp"));
        project.filePath = projectPath;
        QString error;
        QVERIFY2(project.save(projectPath, &error), qPrintable(error));

        // Seed recipes file beside the project (<stem>.recipes.json) using the real RecipeManager items schema.
        const QJsonObject seedRecipes{
            {QStringLiteral("version"), 1},
            {QStringLiteral("recipes"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("seed-1")},
                 {QStringLiteral("name"), QStringLiteral("LineStandard")},
                 {QStringLiteral("items"),
                  QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("TargetSpeed")},
                                         {QStringLiteral("targetValue"), QStringLiteral("1500")}}}}}}}};
        QVERIFY(writeFixture(source.filePath(QStringLiteral("plant.recipes.json")),
                             QJsonDocument(seedRecipes).toJson(QJsonDocument::Indented)));

        const QString exportedPath = ExportService::exportApplication(project, output.path(), &error);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(error));

#ifdef Q_OS_MACOS
        const QDir resources(exportedPath + QStringLiteral("/Contents/Resources"));
        const QString runtimeExe = exportedPath + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), output.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName));
#else
        const QDir resources(exportedPath);
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName) + QStringLiteral(".exe"));
#endif

        // 1. Verify deployment.json manifest.
        const QString deploymentJsonPath = resources.filePath(QStringLiteral("deployment.json"));
        QVERIFY2(QFileInfo::exists(deploymentJsonPath), qPrintable(deploymentJsonPath));
        QFile depFile(deploymentJsonPath);
        QVERIFY(depFile.open(QIODevice::ReadOnly));
        const QJsonObject depRoot = QJsonDocument::fromJson(depFile.readAll()).object();
        QCOMPARE(depRoot.value(QStringLiteral("deploymentId")).toString(), QStringLiteral("plant-line-01"));
        QCOMPARE(depRoot.value(QStringLiteral("deployment")).toObject().value(QStringLiteral("persistLocalEndpoints")).toBool(),
                 true);

        // 2. Verify defaults/recipes.json seed was bundled.
        const QString bundledRecipesPath = resources.filePath(QStringLiteral("defaults/recipes.json"));
        QVERIFY2(QFileInfo::exists(bundledRecipesPath), qPrintable(bundledRecipesPath));
        QFile recFile(bundledRecipesPath);
        QVERIFY(recFile.open(QIODevice::ReadOnly));
        const QJsonObject bundledRecipes = QJsonDocument::fromJson(recFile.readAll()).object();
        QCOMPARE(bundledRecipes.value(QStringLiteral("recipes")).toArray().size(), 1);
        QCOMPARE(bundledRecipes.value(QStringLiteral("recipes"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("name"))
                     .toString(),
                 QStringLiteral("LineStandard"));

        // 3. Verify exported FluentHMIRuntime exits 0 for both --check and --check-runtime.
        QVERIFY2(QFileInfo::exists(runtimeExe), qPrintable(runtimeExe));
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));

        {
            QProcess proc;
            proc.setProcessEnvironment(env);
            proc.start(runtimeExe, {QStringLiteral("--check")});
            QVERIFY(proc.waitForFinished(30000));
            const QString out = QString::fromUtf8(proc.readAllStandardOutput());
            const QString errOut = QString::fromUtf8(proc.readAllStandardError());
            QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                     qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
            QVERIFY2(out.contains(QStringLiteral("ok:")), qPrintable(out));
        }

        {
            QProcess proc;
            proc.setProcessEnvironment(env);
            proc.start(runtimeExe, {QStringLiteral("--check-runtime")});
            QVERIFY(proc.waitForFinished(30000));
            const QString out = QString::fromUtf8(proc.readAllStandardOutput());
            const QString errOut = QString::fromUtf8(proc.readAllStandardError());
            QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                     qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
            QVERIFY2(out.contains(QStringLiteral("ok-runtime:")), qPrintable(out));
        }

        // 4. P0-08 / P2-09: Verify --check-runtime left ZERO audit.sqlite or seed_state.json files
        //    inside the exported bundle or source project directory.
        const auto assertNoRuntimeSideEffects = [](const QString &rootDir) {
            QDirIterator it(rootDir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString path = it.next();
                const QString name = QFileInfo(path).fileName();
                QVERIFY2(name != QLatin1String("audit.sqlite") && name != QLatin1String("seed_state.json"),
                         qPrintable(QStringLiteral("Unexpected runtime side-effect file: %1").arg(path)));
            }
        };
        assertNoRuntimeSideEffects(exportedPath);
        assertNoRuntimeSideEffects(source.path());
    }

    void v015StudioAdversarialRegressionSuite()
    {
        // 1. P0-01: Editing runtimePolicy through DesignerPage::applyProjectEdit persists in m_project.runtimePolicy,
        //    marks dirty, survives Undo/Redo, and round-trips through save/load.
        {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());

            Project initial;
            initial.appName = QStringLiteral("PolicyUndoTest");
            initial.widgets = QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("lbl")},
                {QStringLiteral("type"), QStringLiteral("Label")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20},
                                                         {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 120},
                                                         {QStringLiteral("h"), 30}}}}};
            const QString filePath = dir.filePath(QStringLiteral("policy_roundtrip.uidp"));
            QString error;
            QVERIFY2(initial.save(filePath, &error), qPrintable(error));

            DesignerPage designer;
            QVERIFY(designer.openProject(filePath));
            QVERIFY(!designer.isModified());
            QVERIFY(RuntimePolicy::fromJson(designer.snapshot().runtimePolicy).isDefault());

            RuntimePolicy updated;
            updated.accessControl.enabled = true;
            updated.accessControl.defaultRole = AccessRole::Observer;
            updated.accessControl.autoLockMinutes = 12;
            updated.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("4321"), 10000));
            updated.kiosk.fullscreen = true;
            updated.kiosk.requirePinToExit = true;
            updated.deployment.deploymentId = QStringLiteral("bay-7");
            const QJsonObject updatedJson = updated.toJson();

            designer.applyProjectEdit([updatedJson](Project &p) { p.runtimePolicy = updatedJson; });
            QVERIFY(designer.isModified());
            QCOMPARE(RuntimePolicy::fromJson(designer.snapshot().runtimePolicy), updated);
            QVERIFY(designer.canUndo());

            // Undo restores default policy and clears dirty state.
            designer.undo();
            QVERIFY(RuntimePolicy::fromJson(designer.snapshot().runtimePolicy).isDefault());
            QVERIFY(!designer.isModified());
            QVERIFY(designer.canRedo());

            // Redo reapplies updated policy and marks dirty again.
            designer.redo();
            QCOMPARE(RuntimePolicy::fromJson(designer.snapshot().runtimePolicy), updated);
            QVERIFY(designer.isModified());

            // Save and reload via both Project::load and DesignerPage::openProject.
            QVERIFY(designer.save());
            QVERIFY(!designer.isModified());

            Project diskLoaded;
            QVERIFY2(Project::load(filePath, &diskLoaded, &error), qPrintable(error));
            QCOMPARE(RuntimePolicy::fromJson(diskLoaded.runtimePolicy), updated);

            DesignerPage reloaded;
            QVERIFY(reloaded.openProject(filePath));
            QCOMPARE(RuntimePolicy::fromJson(reloaded.snapshot().runtimePolicy), updated);
        }

        // 2. P0-02 / P2-05: PropertyEditor writes RealtimeChart curve 1 curveYAxis = "右轴" to _curve_1_yAxis
        //    (NOT top-level curveYAxis and NOT legacy _curve_1_curveYAxis).
        {
            Project project;
            const QJsonObject chartJson{
                {QStringLiteral("id"), QStringLiteral("chart1")},
                {QStringLiteral("type"), QStringLiteral("RealtimeChart")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10},
                                                         {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 420},
                                                         {QStringLiteral("h"), 260}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("yAxisLayout"), QStringLiteral("左右双轴")}, // i18n: ignore
                             {QStringLiteral("curveCount"), 2},
                             {QStringLiteral("currentCurve"), 1},
                             {QStringLiteral("_curve_0_name"), QStringLiteral("Voltage")},
                             {QStringLiteral("_curve_1_name"), QStringLiteral("Current")}}}};
            std::unique_ptr<CanvasItem> item(CanvasItem::fromJson(chartJson, QString()));
            QVERIFY(item);

            PropertyEditor editor;
            editor.setProject(&project);
            editor.resize(520, 720);
            editor.show();
            editor.showItem(item.get());
            QCoreApplication::processEvents();

            auto findFieldByLabel = [&editor](const QString &labelText) -> QWidget * {
                for (QFormLayout *form : editor.findChildren<QFormLayout *>()) {
                    for (int row = 0; row < form->rowCount(); ++row) {
                        QLayoutItem *labelItem = form->itemAt(row, QFormLayout::LabelRole);
                        QLayoutItem *fieldItem = form->itemAt(row, QFormLayout::FieldRole);
                        if (!labelItem || !fieldItem || !labelItem->widget() || !fieldItem->widget()) {
                            continue;
                        }
                        QWidget *lw = labelItem->widget();
                        if (auto *lbl = qobject_cast<QLabel *>(lw); lbl && lbl->text() == labelText) {
                            return fieldItem->widget();
                        }
                        for (QLabel *childLbl : lw->findChildren<QLabel *>()) {
                            if (childLbl->text() == labelText) {
                                return fieldItem->widget();
                            }
                        }
                    }
                }
                return nullptr;
            };

            auto *axisCombo = qobject_cast<FluentQt::ComboBox *>(findFieldByLabel(QStringLiteral("所属纵轴"))); // i18n: ignore
            QVERIFY(axisCombo);
            const int rightIdx = axisCombo->findData(QStringLiteral("右轴")); // i18n: ignore
            QVERIFY(rightIdx >= 0);
            axisCombo->setCurrentIndex(rightIdx);
            QCoreApplication::processEvents();

            const QJsonObject props = item->properties();
            QCOMPARE(props.value(QStringLiteral("_curve_1_yAxis")).toString(), QStringLiteral("右轴")); // i18n: ignore
            QVERIFY(!props.contains(QStringLiteral("curveYAxis")));
            QVERIFY(!props.contains(QStringLiteral("_curve_1_curveYAxis")));
        }

        // 3. P0-10: AiService::buildSystemPrompt redacts rolePins AND OPC UA password / MQTT defaultPassword.
        {
            RuntimePolicy policy;
            policy.accessControl.enabled = true;
            policy.accessControl.defaultRole = AccessRole::Observer;
            const PinCredential engPin = hashPin(QStringLiteral("8642"), 10000);
            policy.accessControl.rolePins.insert(AccessRole::Engineer, engPin);

            Project project;
            project.appName = QStringLiteral("AiRedactTest");
            project.runtimePolicy = policy.toJson();
            project.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("mqtt1")},
                            {QStringLiteral("type"), QStringLiteral("MqttConfigCard")},
                            {QStringLiteral("properties"),
                             QJsonObject{{QStringLiteral("defaultHost"), QStringLiteral("broker.local")},
                                         {QStringLiteral("defaultUsername"), QStringLiteral("mqttUser")},
                                         {QStringLiteral("defaultPassword"), QStringLiteral("SuperSecretMqtt!88")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("group1")},
                            {QStringLiteral("type"), QStringLiteral("GroupBox")},
                            {QStringLiteral("children"),
                             QJsonArray{QJsonObject{
                                 {QStringLiteral("id"), QStringLiteral("opc1")},
                                 {QStringLiteral("type"), QStringLiteral("OpcUaConfigCard")},
                                 {QStringLiteral("properties"),
                                  QJsonObject{{QStringLiteral("endpointUrl"), QStringLiteral("opc.tcp://127.0.0.1:4840")},
                                              {QStringLiteral("username"), QStringLiteral("opcUser")},
                                              {QStringLiteral("password"), QStringLiteral("SuperSecretOpcUa!99")}}}}}}}};

            const QString prompt = AiService::buildSystemPrompt(project, {});
            const qsizetype projectJsonPos = prompt.indexOf(QStringLiteral("## 当前工程 JSON")); // i18n: ignore
            QVERIFY(projectJsonPos >= 0);
            const QString projectJsonSection = prompt.mid(projectJsonPos);

            QVERIFY(projectJsonSection.contains(QStringLiteral("AiRedactTest")));
            QVERIFY(projectJsonSection.contains(QStringLiteral("mqtt1")));
            QVERIFY(projectJsonSection.contains(QStringLiteral("opc1")));
            QVERIFY(projectJsonSection.contains(QStringLiteral("accessControl")));

            QVERIFY(!prompt.contains(QStringLiteral("rolePins")));
            QVERIFY(!prompt.contains(engPin.saltHex));
            QVERIFY(!prompt.contains(engPin.hashHex));
            QVERIFY(!prompt.contains(QStringLiteral("SuperSecretMqtt!88")));
            QVERIFY(!prompt.contains(QStringLiteral("SuperSecretOpcUa!99")));
            QVERIFY(!projectJsonSection.contains(QStringLiteral("defaultPassword")));
            QVERIFY(!projectJsonSection.contains(QStringLiteral("\"password\"")));
        }
    }

    void checkRuntimeWriteIsolationDoesNotPersistToSettings()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        QTemporaryDir source;
        QTemporaryDir output;
        QVERIFY(source.isValid() && output.isValid());

        const QString suffix = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        RuntimePolicy policy;
        policy.deployment.deploymentId = QStringLiteral("iso-check-") + suffix;

        Project project;
        project.appName = QStringLiteral("IsoCheckApp_") + suffix;
        project.runtimePolicy = policy.toJson();
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TargetSpeed")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 1200.0}}}}};
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                        {QStringLiteral("type"), QStringLiteral("Label")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 16},
                                                                 {QStringLiteral("y"), 16},
                                                                 {QStringLiteral("w"), 180},
                                                                 {QStringLiteral("h"), 32}}},
                        {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Ready")}}}}};

        const QString projectPath = source.filePath(QStringLiteral("iso.uidp"));
        project.filePath = projectPath;
        QString error;
        QVERIFY2(project.save(projectPath, &error), qPrintable(error));

        const QString exportedPath = ExportService::exportApplication(project, output.path(), &error);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(error));

#ifdef Q_OS_MACOS
        const QDir resources(exportedPath + QStringLiteral("/Contents/Resources"));
        const QString runtimeExe = exportedPath + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), output.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName));
#else
        const QDir resources(exportedPath);
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName) + QStringLiteral(".exe"));
#endif

        Project exportedProject;
        QVERIFY2(Project::load(resources.filePath(QStringLiteral("project.uidp")), &exportedProject, &error),
                 qPrintable(error));

        const QString simKey = EndpointOverrides::storageIdentityKey(exportedProject, resources.absolutePath());
        QVERIFY(!simKey.isEmpty());
        const QString settingsKey =
            QStringLiteral("pointSimulator/") +
            QString::fromLatin1(QCryptographicHash::hash(simKey.toUtf8(), QCryptographicHash::Sha256).toHex());
        const QString payload = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("writeIsolation"), false},
                                      {QStringLiteral("loopbackWrites"), true},
                                      {QStringLiteral("channels"), QJsonObject{}}})
                .toJson(QJsonDocument::Compact));

        // 1. In-process PlayerWindow with forceWriteIsolation / SelfCheck must isolate transiently without writing QSettings.
        {
            QSettings testSettings;
            testSettings.setValue(settingsKey, payload);
            testSettings.sync();

            PlayerWindow win(exportedProject, nullptr, true, false, true, RuntimeContext::RuntimeMode::SelfCheck);
            QVERIFY(win.surface() && win.surface()->context() && win.surface()->context()->pointSimulator());
            QVERIFY(win.surface()->context()->pointSimulator()->isWriteIsolationEnabled());

            QSettings afterInProc;
            afterInProc.sync();
            const QJsonObject savedObj = QJsonDocument::fromJson(afterInProc.value(settingsKey).toString().toUtf8()).object();
            QVERIFY(savedObj.contains(QStringLiteral("writeIsolation")));
            QCOMPARE(savedObj.value(QStringLiteral("writeIsolation")).toBool(true), false);
        }

        // 2. Out-of-process FluentHMIRuntime --check-runtime must leave persisted QSettings untouched.
        const auto cleanupNative = qScopeGuard([&]() {
            QSettings s(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("FluentHMI"),
                        exportedProject.appName);
            s.remove(settingsKey);
            s.clear();
            s.sync();
        });
        {
            QSettings nativeSettings(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("FluentHMI"),
                                     exportedProject.appName);
            nativeSettings.setValue(settingsKey, payload);
            nativeSettings.sync();
        }

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        proc.setProcessEnvironment(env);
        proc.start(runtimeExe, {QStringLiteral("--check-runtime")});
        QVERIFY(proc.waitForFinished(30000));
        const QString out = QString::fromUtf8(proc.readAllStandardOutput());
        const QString errOut = QString::fromUtf8(proc.readAllStandardError());
        QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                 qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
        QVERIFY2(out.contains(QStringLiteral("ok-runtime:")), qPrintable(out));

        QSettings verifySettings(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("FluentHMI"),
                                 exportedProject.appName);
        verifySettings.sync();
        const QJsonObject persistedObj =
            QJsonDocument::fromJson(verifySettings.value(settingsKey).toString().toUtf8()).object();
        QVERIFY(persistedObj.contains(QStringLiteral("writeIsolation")));
        QCOMPARE(persistedObj.value(QStringLiteral("writeIsolation")).toBool(true), false);
    }

    void movedExportedBundleWithoutLogicIdPreservesSeededRecipes()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        QTemporaryDir source;
        QTemporaryDir parentOut;
        QVERIFY(source.isValid() && parentOut.isValid());
        const QString dirA = parentOut.filePath(QStringLiteral("dirA"));
        const QString dirB = parentOut.filePath(QStringLiteral("dirB"));
        QVERIFY(QDir().mkpath(dirA));

        const QString suffix = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        Project project;
        project.appName = QStringLiteral("MovedBundleSeed_") + suffix;
        // Intentionally omit logic.id and explicit policy.deployment.deploymentId so deployment.json carries the stable identity.
        project.logic = QJsonObject{
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("TargetSpeed")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 1000.0}}}}};
        QVERIFY(!project.logic.contains(QStringLiteral("id")));
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                        {QStringLiteral("type"), QStringLiteral("Label")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 16},
                                                                 {QStringLiteral("y"), 16},
                                                                 {QStringLiteral("w"), 180},
                                                                 {QStringLiteral("h"), 32}}},
                        {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Ready")}}}}};

        const QString projectPath = source.filePath(QStringLiteral("moved.uidp"));
        project.filePath = projectPath;
        QString error;
        QVERIFY2(project.save(projectPath, &error), qPrintable(error));

        const QJsonObject seedRecipes{
            {QStringLiteral("version"), 1},
            {QStringLiteral("recipes"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("seed-moved-1")},
                 {QStringLiteral("name"), QStringLiteral("MovedLinePreset")},
                 {QStringLiteral("items"),
                  QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("TargetSpeed")},
                                         {QStringLiteral("targetValue"), QStringLiteral("1850")}}}}}}}};
        QVERIFY(writeFixture(source.filePath(QStringLiteral("moved.recipes.json")),
                             QJsonDocument(seedRecipes).toJson(QJsonDocument::Indented)));

        const QString exportedA = ExportService::exportApplication(project, dirA, &error);
        QVERIFY2(!exportedA.isEmpty(), qPrintable(error));

#ifdef Q_OS_MACOS
        const QString resourcesRel = QFileInfo(exportedA).fileName() + QStringLiteral("/Contents/Resources");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedA, QStringLiteral("-C"), dirA});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QString resourcesRel = QFileInfo(exportedA.chopped(7)).fileName();
#else
        const QString resourcesRel = QFileInfo(exportedA).fileName();
#endif

        QString localStoreA;
        const auto cleanupStore = qScopeGuard([&localStoreA]() {
            if (!localStoreA.isEmpty()) {
                QFile::remove(localStoreA);
            }
        });

        // 1. Hydrate seeds in dirA.
        {
            Project projectA;
            const QString uidpA = QDir(dirA).filePath(resourcesRel + QStringLiteral("/project.uidp"));
            QVERIFY2(Project::load(uidpA, &projectA, &error), qPrintable(error));
            QVERIFY(!projectA.logic.contains(QStringLiteral("id")));

            PlayerWindow winA(projectA, nullptr, true, false, false);
            auto *rmA = winA.surface()->context()->recipeManager();
            QVERIFY(rmA);
            localStoreA = rmA->storageFilePath();
            QVERIFY(!localStoreA.isEmpty());
            QVERIFY(QFileInfo::exists(localStoreA));
            QCOMPARE(rmA->recipes().size(), 1);
            QCOMPARE(rmA->recipes().first().name, QStringLiteral("MovedLinePreset"));
        }

        // 2. Rename/move dirA -> dirB and open PlayerWindow on dirB: seeded recipe MUST still be present!
        QVERIFY(QDir().rename(dirA, dirB));
        {
            Project projectB;
            const QString uidpB = QDir(dirB).filePath(resourcesRel + QStringLiteral("/project.uidp"));
            QVERIFY2(Project::load(uidpB, &projectB, &error), qPrintable(error));
            QVERIFY(!projectB.logic.contains(QStringLiteral("id")));

            PlayerWindow winB(projectB, nullptr, true, false, false);
            auto *rmB = winB.surface()->context()->recipeManager();
            QVERIFY(rmB);
            QCOMPARE(rmB->storageFilePath(), localStoreA);
            QCOMPARE(rmB->recipes().size(), 1);
            QCOMPARE(rmB->recipes().first().name, QStringLiteral("MovedLinePreset"));
            QCOMPARE(rmB->recipes().first().items.size(), 1);
            QCOMPARE(rmB->recipes().first().items.first().targetValue, QStringLiteral("1850"));
        }
    }

    void checkRuntimeDoesNotWriteAlarmHistoryOrSound()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        QTemporaryDir source;
        QTemporaryDir output;
        QVERIFY(source.isValid() && output.isValid());

        const QString suffix = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        Project project;
        project.appName = QStringLiteral("AlarmCheck_") + suffix;
        project.logic = QJsonObject{
            {QStringLiteral("soundEnabled"), true},
            {QStringLiteral("points"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Temp")},
                                    {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                    {QStringLiteral("initialValue"), 100.0}}}},
            {QStringLiteral("alarms"),
             QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("overTemp")},
                                    {QStringLiteral("text"), QStringLiteral("OverTemp")},
                                    {QStringLiteral("condition"), QStringLiteral("T['Temp'] > 50")},
                                    {QStringLiteral("raiseDelayMs"), 0},
                                    {QStringLiteral("clearDelayMs"), 0},
                                    {QStringLiteral("level"), 3}}}}};
        project.widgets = QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                        {QStringLiteral("type"), QStringLiteral("Label")},
                        {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 16},
                                                                 {QStringLiteral("y"), 16},
                                                                 {QStringLiteral("w"), 180},
                                                                 {QStringLiteral("h"), 32}}},
                        {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Ready")}}}}};

        const QString projectPath = source.filePath(QStringLiteral("alarm_check.uidp"));
        project.filePath = projectPath;
        QString error;
        QVERIFY2(project.save(projectPath, &error), qPrintable(error));

        const QString exportedPath = ExportService::exportApplication(project, output.path(), &error);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(error));

#ifdef Q_OS_MACOS
        const QString runtimeExe = exportedPath + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), output.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName));
#else
        const QDir resources(exportedPath);
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName) + QStringLiteral(".exe"));
#endif

        QString childAppDataDir;
        {
            const bool prevTestMode = QStandardPaths::isTestModeEnabled();
            const QString prevOrg = QCoreApplication::organizationName();
            const QString prevApp = QCoreApplication::applicationName();
            const auto restoreIdentity = qScopeGuard([&]() {
                QCoreApplication::setOrganizationName(prevOrg);
                QCoreApplication::setApplicationName(prevApp);
                QStandardPaths::setTestModeEnabled(prevTestMode);
            });
            QStandardPaths::setTestModeEnabled(false);
            QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI"));
            QCoreApplication::setApplicationName(project.appName);
            childAppDataDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        }
        QVERIFY(!childAppDataDir.isEmpty());
        const QString alarmsDir = QDir(childAppDataDir).filePath(QStringLiteral("alarms"));
        const auto cleanupChildData = qScopeGuard([&]() {
            if (!childAppDataDir.isEmpty() && childAppDataDir.contains(project.appName)) {
                QDir(childAppDataDir).removeRecursively();
            }
        });

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        proc.setProcessEnvironment(env);
        proc.start(runtimeExe, {QStringLiteral("--check-runtime")});
        QVERIFY(proc.waitForFinished(30000));
        const QString out = QString::fromUtf8(proc.readAllStandardOutput());
        const QString errOut = QString::fromUtf8(proc.readAllStandardError());
        QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                 qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
        QVERIFY2(out.contains(QStringLiteral("ok-runtime:")), qPrintable(out));

        QStringList alarmFiles;
        if (QDir(alarmsDir).exists()) {
            QDirIterator it(alarmsDir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                alarmFiles.append(it.next());
            }
        }
        QVERIFY2(alarmFiles.isEmpty(),
                 qPrintable(QStringLiteral("Unexpected alarm history files created by --check-runtime: %1")
                                .arg(alarmFiles.join(QStringLiteral(", ")))));
    }

    void exportBundlesSeedsForDeploymentIdAndCanonicalPathFallback()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        const QString suffix = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
        QString localBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (localBase.isEmpty()) {
            localBase = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
        }

        const auto recipePathForSeed = [&localBase](const QString &seed) {
            const QString hashDir = QString::fromLatin1(
                QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
            return QDir(localBase).filePath(QStringLiteral("recipes/") + hashDir + QStringLiteral("/recipes.json"));
        };
        const auto settingsKeyForSeed = [](const QString &prefix, const QString &seed) {
            const QString digest = QString::fromLatin1(
                QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex());
            return prefix + digest;
        };
        const auto exportedResourcesDir = [](const QString &exportedPath, const QString &outRoot) -> QDir {
#ifdef Q_OS_MACOS
            Q_UNUSED(outRoot);
            return QDir(exportedPath + QStringLiteral("/Contents/Resources"));
#elif defined(Q_OS_LINUX)
            QProcess tar;
            tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), outRoot});
            if (!tar.waitForFinished(60000) || tar.exitCode() != 0) {
                return QDir();
            }
            return QDir(exportedPath.chopped(7));
#else
            Q_UNUSED(outRoot);
            return QDir(exportedPath);
#endif
        };

        QStringList filesToRemove;
        QStringList settingsKeysToRemove;
        const auto cleanupSeeds = qScopeGuard([&]() {
            for (const QString &path : std::as_const(filesToRemove)) {
                QFile::remove(path);
            }
            QSettings s;
            for (const QString &key : std::as_const(settingsKeysToRemove)) {
                s.remove(key);
            }
            s.sync();
        });

        const auto makeBaseProject = [](const QString &appName) {
            Project p;
            p.appName = appName;
            p.logic = QJsonObject{
                {QStringLiteral("points"),
                 QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Speed")},
                                        {QStringLiteral("kind"), QStringLiteral("参数")}, // i18n: ignore
                                        {QStringLiteral("initialValue"), 1000.0}}}}};
            p.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("lbl")},
                            {QStringLiteral("type"), QStringLiteral("Label")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 16},
                                                                     {QStringLiteral("y"), 16},
                                                                     {QStringLiteral("w"), 180},
                                                                     {QStringLiteral("h"), 32}}},
                            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Ready")}}}}};
            return p;
        };

        // Workflow (a): Studio Preview stored seeds under runtimePolicy.deployment.deploymentId (storageIdentityKey),
        // AND older seeds also exist under canonicalFilePath -> deploymentId MUST take precedence.
        {
            QTemporaryDir sourceA;
            QTemporaryDir outA;
            QVERIFY(sourceA.isValid() && outA.isValid());

            const QString depIdA = QStringLiteral("seed-dep-a-") + suffix;
            RuntimePolicy policyA;
            policyA.deployment.deploymentId = depIdA;

            Project projectA = makeBaseProject(QStringLiteral("SeedDepA_") + suffix);
            projectA.runtimePolicy = policyA.toJson();
            const QString pathA = sourceA.filePath(QStringLiteral("proj_a.uidp"));
            projectA.filePath = pathA;
            QString error;
            QVERIFY2(projectA.save(pathA, &error), qPrintable(error));
            const QString canonicalPathA = QFileInfo(pathA).canonicalFilePath();
            QVERIFY(!canonicalPathA.isEmpty());

            const QString recipeStoreA = recipePathForSeed(depIdA);
            const QString staleCanonRecipeStoreA = recipePathForSeed(canonicalPathA);
            filesToRemove << recipeStoreA << staleCanonRecipeStoreA;
            QVERIFY(QDir().mkpath(QFileInfo(recipeStoreA).absolutePath()));
            QVERIFY(QDir().mkpath(QFileInfo(staleCanonRecipeStoreA).absolutePath()));
            const QJsonObject recipesDocA{
                {QStringLiteral("version"), 1},
                {QStringLiteral("recipes"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("rec-a-1")},
                                        {QStringLiteral("name"), QStringLiteral("FromDeploymentId")},
                                        {QStringLiteral("items"),
                                         QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("Speed")},
                                                                {QStringLiteral("targetValue"), QStringLiteral("1500")}}}}}}}};
            const QJsonObject staleCanonRecipesDocA{
                {QStringLiteral("version"), 1},
                {QStringLiteral("recipes"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("rec-a-stale")},
                                        {QStringLiteral("name"), QStringLiteral("StaleCanonicalRecipe")},
                                        {QStringLiteral("items"),
                                         QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("Speed")},
                                                                {QStringLiteral("targetValue"), QStringLiteral("999")}}}}}}}};
            QVERIFY(writeFixture(recipeStoreA, QJsonDocument(recipesDocA).toJson(QJsonDocument::Indented)));
            QVERIFY(writeFixture(staleCanonRecipeStoreA,
                                 QJsonDocument(staleCanonRecipesDocA).toJson(QJsonDocument::Indented)));

            const QString recKeyA = settingsKeyForSeed(QStringLiteral("dataRecorder/"), depIdA);
            const QString fltKeyA = settingsKeyForSeed(QStringLiteral("faultRecorder/"), depIdA);
            const QString staleRecKeyA = settingsKeyForSeed(QStringLiteral("dataRecorder/"), canonicalPathA);
            const QString staleFltKeyA = settingsKeyForSeed(QStringLiteral("faultRecorder/"), canonicalPathA);
            settingsKeysToRemove << recKeyA << fltKeyA << staleRecKeyA << staleFltKeyA;
            QSettings settings;
            settings.setValue(recKeyA,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("filePrefix"), QStringLiteral("dep_a_rec")},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/rec_a")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.setValue(fltKeyA,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("preTriggerSec"), 25},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/flt_a")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.setValue(staleRecKeyA,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("filePrefix"), QStringLiteral("stale_canon_rec")},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/stale_rec")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.setValue(staleFltKeyA,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("preTriggerSec"), 9},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/stale_flt")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.sync();

            const QString exportedA = ExportService::exportApplication(projectA, outA.path(), &error);
            QVERIFY2(!exportedA.isEmpty(), qPrintable(error));
            const QDir resA = exportedResourcesDir(exportedA, outA.path());
            QVERIFY(resA.exists());

            QFile rfA(resA.filePath(QStringLiteral("defaults/recipes.json")));
            QVERIFY2(rfA.open(QIODevice::ReadOnly), qPrintable(rfA.fileName()));
            const QJsonObject bundledRecipesA = QJsonDocument::fromJson(rfA.readAll()).object();
            QCOMPARE(bundledRecipesA.value(QStringLiteral("recipes")).toArray().first().toObject().value(QStringLiteral("name")).toString(),
                     QStringLiteral("FromDeploymentId"));

            QFile drecA(resA.filePath(QStringLiteral("defaults/recorder.json")));
            QVERIFY2(drecA.open(QIODevice::ReadOnly), qPrintable(drecA.fileName()));
            const QJsonObject bundledRecA = QJsonDocument::fromJson(drecA.readAll()).object();
            QCOMPARE(bundledRecA.value(QStringLiteral("filePrefix")).toString(), QStringLiteral("dep_a_rec"));
            QCOMPARE(bundledRecA.value(QStringLiteral("outputDir")).toString(), QString());

            QFile frecA(resA.filePath(QStringLiteral("defaults/fault-recorder.json")));
            QVERIFY2(frecA.open(QIODevice::ReadOnly), qPrintable(frecA.fileName()));
            const QJsonObject bundledFltA = QJsonDocument::fromJson(frecA.readAll()).object();
            QCOMPARE(bundledFltA.value(QStringLiteral("preTriggerSec")).toInt(), 25);
            QCOMPARE(bundledFltA.value(QStringLiteral("outputDir")).toString(), QString());
        }

        // Workflow (b): Studio Preview stored seeds under canonicalFilePath first, and deploymentId was added right before export.
        {
            QTemporaryDir sourceB;
            QTemporaryDir outB;
            QVERIFY(sourceB.isValid() && outB.isValid());

            Project projectB = makeBaseProject(QStringLiteral("SeedCanonB_") + suffix);
            const QString pathB = sourceB.filePath(QStringLiteral("proj_b.uidp"));
            projectB.filePath = pathB;
            QString error;
            QVERIFY2(projectB.save(pathB, &error), qPrintable(error));

            const QString canonicalPathB = QFileInfo(pathB).canonicalFilePath();
            QVERIFY(!canonicalPathB.isEmpty());

            const QString recipeStoreB = recipePathForSeed(canonicalPathB);
            filesToRemove.append(recipeStoreB);
            QVERIFY(QDir().mkpath(QFileInfo(recipeStoreB).absolutePath()));
            const QJsonObject recipesDocB{
                {QStringLiteral("version"), 1},
                {QStringLiteral("recipes"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("rec-b-1")},
                                        {QStringLiteral("name"), QStringLiteral("FromCanonicalFallback")},
                                        {QStringLiteral("items"),
                                         QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("Speed")},
                                                                {QStringLiteral("targetValue"), QStringLiteral("2200")}}}}}}}};
            QVERIFY(writeFixture(recipeStoreB, QJsonDocument(recipesDocB).toJson(QJsonDocument::Indented)));

            const QString recKeyB = settingsKeyForSeed(QStringLiteral("dataRecorder/"), canonicalPathB);
            const QString fltKeyB = settingsKeyForSeed(QStringLiteral("faultRecorder/"), canonicalPathB);
            settingsKeysToRemove << recKeyB << fltKeyB;
            QSettings settings;
            settings.setValue(recKeyB,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("filePrefix"), QStringLiteral("canon_rec")},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/rec_b")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.setValue(fltKeyB,
                              QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("preTriggerSec"), 17},
                                                                          {QStringLiteral("outputDir"), QStringLiteral("/dev/local/flt_b")}})
                                                    .toJson(QJsonDocument::Compact)));
            settings.sync();

            // Add deploymentId right before exporting (no seeds stored under this new deploymentId).
            RuntimePolicy policyB;
            policyB.deployment.deploymentId = QStringLiteral("seed-dep-b-") + suffix;
            projectB.runtimePolicy = policyB.toJson();

            const QString exportedB = ExportService::exportApplication(projectB, outB.path(), &error);
            QVERIFY2(!exportedB.isEmpty(), qPrintable(error));
            const QDir resB = exportedResourcesDir(exportedB, outB.path());
            QVERIFY(resB.exists());

            QFile rfB(resB.filePath(QStringLiteral("defaults/recipes.json")));
            QVERIFY2(rfB.open(QIODevice::ReadOnly), qPrintable(rfB.fileName()));
            const QJsonObject bundledRecipesB = QJsonDocument::fromJson(rfB.readAll()).object();
            QCOMPARE(bundledRecipesB.value(QStringLiteral("recipes")).toArray().first().toObject().value(QStringLiteral("name")).toString(),
                     QStringLiteral("FromCanonicalFallback"));

            QFile drecB(resB.filePath(QStringLiteral("defaults/recorder.json")));
            QVERIFY2(drecB.open(QIODevice::ReadOnly), qPrintable(drecB.fileName()));
            const QJsonObject bundledRecB = QJsonDocument::fromJson(drecB.readAll()).object();
            QCOMPARE(bundledRecB.value(QStringLiteral("filePrefix")).toString(), QStringLiteral("canon_rec"));
            QCOMPARE(bundledRecB.value(QStringLiteral("outputDir")).toString(), QString());

            QFile frecB(resB.filePath(QStringLiteral("defaults/fault-recorder.json")));
            QVERIFY2(frecB.open(QIODevice::ReadOnly), qPrintable(frecB.fileName()));
            const QJsonObject bundledFltB = QJsonDocument::fromJson(frecB.readAll()).object();
            QCOMPARE(bundledFltB.value(QStringLiteral("preTriggerSec")).toInt(), 17);
            QCOMPARE(bundledFltB.value(QStringLiteral("outputDir")).toString(), QString());
        }

        // Workflow (c): Explicitly empty deploymentId recipe store (recipes: []) MUST NOT resurrect an old canonicalPath recipe.
        {
            QTemporaryDir sourceC;
            QTemporaryDir outC;
            QVERIFY(sourceC.isValid() && outC.isValid());

            const QString depIdC = QStringLiteral("seed-dep-c-") + suffix;
            RuntimePolicy policyC;
            policyC.deployment.deploymentId = depIdC;

            Project projectC = makeBaseProject(QStringLiteral("SeedEmptyC_") + suffix);
            projectC.runtimePolicy = policyC.toJson();
            const QString pathC = sourceC.filePath(QStringLiteral("proj_c.uidp"));
            projectC.filePath = pathC;
            QString error;
            QVERIFY2(projectC.save(pathC, &error), qPrintable(error));

            const QString canonicalPathC = QFileInfo(pathC).canonicalFilePath();
            QVERIFY(!canonicalPathC.isEmpty());

            const QString emptyDepRecipeStoreC = recipePathForSeed(depIdC);
            const QString oldCanonRecipeStoreC = recipePathForSeed(canonicalPathC);
            filesToRemove << emptyDepRecipeStoreC << oldCanonRecipeStoreC;
            QVERIFY(QDir().mkpath(QFileInfo(emptyDepRecipeStoreC).absolutePath()));
            QVERIFY(QDir().mkpath(QFileInfo(oldCanonRecipeStoreC).absolutePath()));

            const QJsonObject emptyDocC{{QStringLiteral("version"), 1}, {QStringLiteral("recipes"), QJsonArray{}}};
            const QJsonObject oldDocC{
                {QStringLiteral("version"), 1},
                {QStringLiteral("recipes"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("rec-c-old")},
                                        {QStringLiteral("name"), QStringLiteral("OldCanonicalRecipe")},
                                        {QStringLiteral("items"),
                                         QJsonArray{QJsonObject{{QStringLiteral("pointName"), QStringLiteral("Speed")},
                                                                {QStringLiteral("targetValue"), QStringLiteral("777")}}}}}}}};
            QVERIFY(writeFixture(emptyDepRecipeStoreC, QJsonDocument(emptyDocC).toJson(QJsonDocument::Indented)));
            QVERIFY(writeFixture(oldCanonRecipeStoreC, QJsonDocument(oldDocC).toJson(QJsonDocument::Indented)));

            const QString exportedC = ExportService::exportApplication(projectC, outC.path(), &error);
            QVERIFY2(!exportedC.isEmpty(), qPrintable(error));
            const QDir resC = exportedResourcesDir(exportedC, outC.path());
            QVERIFY(resC.exists());
            QVERIFY2(!QFileInfo::exists(resC.filePath(QStringLiteral("defaults/recipes.json"))),
                     "Empty deploymentId recipe store must not fall back and resurrect older canonicalPath recipes");
        }
    }

    void v016ExportBundlesSvgWidgetPacksAndPassesIsolatedSelfCheck()
    {
        if (ExportService::runtimePath().isEmpty()) {
            QSKIP("FluentHMIRuntime binary not available");
        }

        const QString demoPath = QFINDTESTDATA("../examples/vision-forensics-demo.uidp");
        QVERIFY2(!demoPath.isEmpty() && QFileInfo::exists(demoPath), qPrintable(demoPath));

        auto &packs = SvgWidgetPackRegistry::instance();
        QTemporaryDir isolatedUserDir;
        QTemporaryDir outDir;
        QVERIFY(isolatedUserDir.isValid() && outDir.isValid());
        const auto cleanupPacks = qScopeGuard([&packs] {
            packs.clearDynamicPacksForTest();
            packs.clearUserPackDirForTest();
        });
        packs.setUserPackDirForTest(isolatedUserDir.path());

        Project project;
        QString error;
        QVERIFY2(Project::load(demoPath, &project, &error), qPrintable(error));

        const QString exportedPath = ExportService::exportApplication(project, outDir.path(), &error);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(error));

#ifdef Q_OS_MACOS
        const QDir resources(exportedPath + QStringLiteral("/Contents/Resources"));
        const QString runtimeExe = exportedPath + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), outDir.path()});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName));
#else
        const QDir resources(exportedPath);
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName) + QStringLiteral(".exe"));
#endif

        // 1. Verify widget-packs/fhmi.vision.fhmipack was automatically bundled.
        const QString bundledPackPath = resources.filePath(QStringLiteral("widget-packs/fhmi.vision.fhmipack"));
        QVERIFY2(QFileInfo::exists(bundledPackPath), qPrintable(bundledPackPath));
        QFile packFile(bundledPackPath);
        QVERIFY(packFile.open(QIODevice::ReadOnly));
        const QJsonObject packRoot = QJsonDocument::fromJson(packFile.readAll()).object();
        QCOMPARE(packRoot.value(QStringLiteral("packId")).toString(), QStringLiteral("fhmi.vision"));

        // 2. Run out-of-process FluentHMIRuntime --check AND --check-runtime (which isolates user pack dir!).
        QVERIFY2(QFileInfo::exists(runtimeExe), qPrintable(runtimeExe));
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));

        {
            QProcess proc;
            proc.setProcessEnvironment(env);
            proc.start(runtimeExe, {QStringLiteral("--check")});
            QVERIFY(proc.waitForFinished(30000));
            const QString out = QString::fromUtf8(proc.readAllStandardOutput());
            const QString errOut = QString::fromUtf8(proc.readAllStandardError());
            QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                     qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
            QVERIFY2(out.contains(QStringLiteral("ok:")), qPrintable(out));
        }

        {
            QProcess proc;
            proc.setProcessEnvironment(env);
            proc.start(runtimeExe, {QStringLiteral("--check-runtime")});
            QVERIFY(proc.waitForFinished(30000));
            const QString out = QString::fromUtf8(proc.readAllStandardOutput());
            const QString errOut = QString::fromUtf8(proc.readAllStandardError());
            QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
                     qPrintable(QStringLiteral("exit=%1 stdout=%2 stderr=%3").arg(proc.exitCode()).arg(out, errOut)));
            QVERIFY2(out.contains(QStringLiteral("ok-runtime:")), qPrintable(out));
        }
    }

    void v016SaveAsPreservesProjectLocalWidgetPacks()
    {
        auto &packs = SvgWidgetPackRegistry::instance();
        QTemporaryDir isolatedUserDir;
        QTemporaryDir srcDir;
        QTemporaryDir dstDir;
        QVERIFY(isolatedUserDir.isValid() && srcDir.isValid() && dstDir.isValid());

        const auto cleanupPacks = qScopeGuard([&packs] {
            packs.clearDynamicPacksForTest();
            packs.clearUserPackDirForTest();
            packs.discoverPacksForProjectDir({});
        });
        packs.clearDynamicPacksForTest();
        packs.setUserPackDirForTest(isolatedUserDir.path());
        packs.discoverDefaultPacks();

        // 1. Create a project-local widget pack in <srcDir>/widget-packs/acme.localpack.fhmipack.
        const QString srcPackDir = srcDir.filePath(QStringLiteral("widget-packs"));
        QVERIFY(QDir().mkpath(srcPackDir));
        const QJsonObject packManifest{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("packId"), QStringLiteral("acme.localpack")},
            {QStringLiteral("name"), QStringLiteral("Local SaveAs Pack")},
            {QStringLiteral("version"), QStringLiteral("1.0.0")},
            {QStringLiteral("widgets"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("type"), QStringLiteral("CustomValve")},
                 {QStringLiteral("name"), QStringLiteral("Custom Valve")},
                 {QStringLiteral("group"), QStringLiteral("equipment")},
                 {QStringLiteral("mode"), QStringLiteral("number")},
                 {QStringLiteral("svg"),
                  QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 80 80\">"
                                 "<rect x=\"8\" y=\"8\" width=\"64\" height=\"64\" fill=\"{{body}}\" stroke=\"{{edge}}\"/>"
                                 "</svg>")}}}}};
        const QByteArray packBytes = QJsonDocument(packManifest).toJson(QJsonDocument::Indented);
        const QString srcPackPath = QDir(srcPackDir).filePath(QStringLiteral("acme.localpack.fhmipack"));
        {
            QFile pf(srcPackPath);
            QVERIFY(pf.open(QIODevice::WriteOnly));
            QCOMPARE(pf.write(packBytes), packBytes.size());
        }

        // 2. Create and save <srcDir>/source.uidp referencing acme.localpack.CustomValve.
        const QString srcProjectPath = srcDir.filePath(QStringLiteral("source.uidp"));
        {
            packs.discoverPacksForProjectDir(srcDir.path());
            Project srcProject;
            srcProject.appName = QStringLiteral("LocalPackSaveAsTest");
            srcProject.widgets = QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("valve1")},
                            {QStringLiteral("type"), QStringLiteral("acme.localpack.CustomValve")},
                            {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20},
                                                                     {QStringLiteral("y"), 20},
                                                                     {QStringLiteral("w"), 120},
                                                                     {QStringLiteral("h"), 100}}},
                            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("V1")}}}}};
            QString err;
            QVERIFY2(srcProject.save(srcProjectPath, &err), qPrintable(err));
        }

        // 3. Open in MainWindow, verify custom widget is live, then Save As to brand-new folder dstDir.
        MainWindow window;
        window.openProject(srcProjectPath);
        QCoreApplication::processEvents();

        auto *scene = window.designer()->findChild<DesignScene *>();
        QVERIFY(scene);
        CanvasItem *beforeItem = scene->findItem(QStringLiteral("valve1"));
        QVERIFY(beforeItem);
        QVERIFY2(!beforeItem->meta().missingPackPlaceholder,
                 "Custom widget should be live after opening source project");

        const QString dstProjectPath = dstDir.filePath(QStringLiteral("moved_copy.uidp"));
        QVERIFY(window.designer()->saveTo(dstProjectPath));
        QCoreApplication::processEvents();

        // 4. Verify <dstDir>/widget-packs/acme.localpack.fhmipack was copied and is valid.
        const QString dstPackPath = dstDir.filePath(QStringLiteral("widget-packs/acme.localpack.fhmipack"));
        QVERIFY2(QFileInfo::exists(dstPackPath), qPrintable(dstPackPath));
        {
            QFile pf(dstPackPath);
            QVERIFY(pf.open(QIODevice::ReadOnly));
            const QByteArray copiedBytes = pf.readAll();
            WidgetPackInfo info;
            QString parseErr;
            QVERIFY2(SvgWidgetPackRegistry::validatePackBytes(copiedBytes, dstPackPath, QStringLiteral("project"),
                                                              &info, &parseErr),
                     qPrintable(parseErr));
            QCOMPARE(info.packId, QStringLiteral("acme.localpack"));
        }

        // 5. Verify canvas item remains live (not downgraded to a missing-pack placeholder).
        CanvasItem *afterItem = scene->findItem(QStringLiteral("valve1"));
        QVERIFY(afterItem);
        QVERIFY2(!afterItem->meta().missingPackPlaceholder,
                 "Custom widget must remain live after Save As to another folder");

        // 6. Verify pre-existing unrelated file at <conflictDir>/widget-packs/acme.localpack.fhmipack causes saveTo()
        //    to fail cleanly WITHOUT overwriting or deleting the pre-existing file.
        {
            QTemporaryDir conflictDir;
            QVERIFY(conflictDir.isValid());
            const QString conflictPackDir = conflictDir.filePath(QStringLiteral("widget-packs"));
            QVERIFY(QDir().mkpath(conflictPackDir));
            const QString existingFile = QDir(conflictPackDir).filePath(QStringLiteral("acme.localpack.fhmipack"));
            const QByteArray sentinel("UNRELATED PRE-EXISTING PACK FILE");
            {
                QFile f(existingFile);
                QVERIFY(f.open(QIODevice::WriteOnly));
                QCOMPARE(f.write(sentinel), sentinel.size());
            }
            const QString conflictProjPath = conflictDir.filePath(QStringLiteral("conflict_save.uidp"));
            QVERIFY(!window.designer()->saveTo(conflictProjPath));
            QVERIFY(!QFileInfo::exists(conflictProjPath));
            QVERIFY2(QFileInfo::exists(existingFile), "Pre-existing file must not be deleted on rollback");
            QFile checkF(existingFile);
            QVERIFY(checkF.open(QIODevice::ReadOnly));
            QCOMPARE(checkF.readAll(), sentinel);
        }

        // 7. Verify an older incompatible destination pack matching packId but missing CustomValve causes saveTo()
        //    to fail cleanly without overwriting or deleting the destination pack.
        {
            QTemporaryDir incompatDir;
            QVERIFY(incompatDir.isValid());
            const QString incompatPackDir = incompatDir.filePath(QStringLiteral("widget-packs"));
            QVERIFY(QDir().mkpath(incompatPackDir));
            const QJsonObject olderManifest{
                {QStringLiteral("formatVersion"), 1},
                {QStringLiteral("packId"), QStringLiteral("acme.localpack")},
                {QStringLiteral("name"), QStringLiteral("Older Local Pack")},
                {QStringLiteral("version"), QStringLiteral("0.9.0")},
                {QStringLiteral("widgets"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("OtherWidget")},
                     {QStringLiteral("name"), QStringLiteral("Other Widget")},
                     {QStringLiteral("group"), QStringLiteral("equipment")},
                     {QStringLiteral("mode"), QStringLiteral("number")},
                     {QStringLiteral("svg"),
                      QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 80 80\">"
                                     "<circle cx=\"40\" cy=\"40\" r=\"30\" fill=\"{{body}}\" stroke=\"{{edge}}\"/>"
                                     "</svg>")}}}}};
            const QByteArray olderBytes = QJsonDocument(olderManifest).toJson(QJsonDocument::Indented);
            const QString olderPackPath = QDir(incompatPackDir).filePath(QStringLiteral("acme.localpack.fhmipack"));
            {
                QFile f(olderPackPath);
                QVERIFY(f.open(QIODevice::WriteOnly));
                QCOMPARE(f.write(olderBytes), olderBytes.size());
            }
            const QString incompatProjPath = incompatDir.filePath(QStringLiteral("incompat_save.uidp"));
            QVERIFY(!window.designer()->saveTo(incompatProjPath));
            QVERIFY(!QFileInfo::exists(incompatProjPath));
            QVERIFY(QFileInfo::exists(olderPackPath));
            QFile checkF(olderPackPath);
            QVERIFY(checkF.open(QIODevice::ReadOnly));
            QCOMPARE(checkF.readAll(), olderBytes);
        }

        // 8. Simulate a clean restart and verify strict Project::load(dstProjectPath) passes.
        packs.clearDynamicPacksForTest();
        packs.discoverPacksForProjectDir({});
        Project reloaded;
        QString loadErr;
        QVERIFY2(Project::load(dstProjectPath, &reloaded, &loadErr), qPrintable(loadErr));
        QCOMPARE(reloaded.appName, QStringLiteral("LocalPackSaveAsTest"));
        QCOMPARE(reloaded.widgets.size(), 1);
        QCOMPARE(reloaded.widgets.first().toObject().value(QStringLiteral("type")).toString(),
                 QStringLiteral("acme.localpack.CustomValve"));
    }
};

QTEST_MAIN(TestStudio)
#include "tst_studio.moc"
