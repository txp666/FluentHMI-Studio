#include "core/binding.h"
#include "core/can_channels.h"
#include "core/frame_templates.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "designer/can_signal_editor.h"
#include "designer/canvas_item.h"
#include "designer/design_scene.h"
#include "designer/point_table_model.h"
#include "designer/project_logic_workspace.h"
#include "designer/property_editor.h"
#include "designer/widget_palette.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"
#include "studio/ai_assistant_panel.h"
#include "studio/designer_page.h"
#include "studio/export_service.h"
#include "studio/main_window.h"
#include "studio/preview_page.h"
#include "studio/project_data_page.h"
#include "studio/update_controller.h"

#include <FluentQtWidgets/Navigation/SegmentedWidget.h>
#include <FluentQtWidgets/Views/ItemViews.h>
#include <FluentQtWidgets/Widgets/Menu.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>

#include <QtCore/QDir>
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
#include <QtGui/QDropEvent>
#include <QtTest/QAbstractItemModelTester>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidget>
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
        QStandardPaths::setTestModeEnabled(true);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        UpdateController::setCheckAtStartup(false);
        Q_INIT_RESOURCE(fluentqtwidgets);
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

    void exportBundlesDbcsFromCanChannels()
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
        const auto original = project.toJson();
        QString error;
        QVERIFY(ExportService::exportApplication(project, output.path(), &error).isEmpty());
        QVERIFY2(error.contains("network.dbc"), qPrintable(error));
        QVERIFY(!QFileInfo::exists(ExportService::targetPath(project, output.path()) + QStringLiteral(".partial")));
        QVERIFY(writeFixture(source.filePath("bus1/network.dbc"), fdDbc));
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
        QTest::newRow("migrate") << QStringLiteral("appDialogAccept");
        QTest::newRow("defer") << QStringLiteral("applyCardOnly");
        QTest::newRow("cancel") << QStringLiteral("appDialogCancel");
    }

    void cardMigrationPreset()
    {
        QFETCH(QString, action);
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
        auto preset = [&] { return editor->widget()->findChild<FluentQt::ComboBox *>("canChannelPreset"); };
        QVERIFY(preset());
        bool reviewed = false;
        QTimer::singleShot(0, &designer, [&] {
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
            reviewed = true;
            close.dismiss();
            dlg->findChild<QPushButton *>(action)->click();
        });
        QVERIFY(selectValue(preset(), "2"));
        QVERIFY(reviewed);
        if (action == u"appDialogCancel") {
            QCOMPARE(designer.snapshot().toJson(), original);
            QCOMPARE(selectedValue(preset()), "0");
            QVERIFY(!designer.canUndo());
            return;
        }
        const auto item = [&](const char *id) { return designer.findChild<DesignScene *>()->findItem(id); };
        QCOMPARE(configuredCanChannels(item("can")->properties()).size(), 2);
        const auto migrated = designer.snapshot();
        const auto point = findDataPoint(migrated.logic, "Speed").value("binding").toObject();
        if (action == u"applyCardOnly") {
            QVERIFY(point.value("sourceEndpoint").toString().isEmpty());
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
};

QTEST_MAIN(TestStudio)
#include "tst_studio.moc"
