#include "core/binding.h"
#include "core/can_channels.h"
#include "core/project.h"
#include "designer/can_signal_editor.h"
#include "designer/canvas_item.h"
#include "designer/property_editor.h"
#include "runtime/app_dialog.h"
#include "runtime/ui_helpers.h"
#include "studio/export_service.h"

#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtTest/QtTest>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>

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

} // namespace

class TestStudio : public QObject
{
    Q_OBJECT

  private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI Tests"));
        Q_INIT_RESOURCE(fluentqtwidgets);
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

        QTimer watchdog;
        connect(&watchdog, &QTimer::timeout, &editor, [&] {
            if (auto *details = editor.findChild<AppDialog *>("canChannelParametersEditor"))
                details->reject();
            if (auto *channels = editor.findChild<AppDialog *>("canChannelsEditor"))
                channels->reject();
        });
        watchdog.start(3000);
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
        watchdog.stop();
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
