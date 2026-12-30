#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"
#include "runtime/appearance.h"
#include "studio/export_service.h"
#include "studio/main_window.h"
#include "studio/update_controller.h"
#include "comm/can/can_diagnostics.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Theme.h>

#include <QtCore/QCommandLineParser>
#include <QtCore/QDir>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QStandardPaths>
#include <QtWidgets/QApplication>
#include <QtWidgets/QStyleFactory>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    Q_INIT_RESOURCE(app);
    Q_INIT_RESOURCE(fluentqtwidgets);
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI"));
    QCoreApplication::setApplicationName(QStringLiteral("FluentHMI Studio"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FHMI_VERSION));
#ifdef FHMI_CAN_DIAGNOSTICS
    fhmi::CanDiagnostics::logFilePath();
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, []() { fhmi::CanDiagnostics::flush(); });
#endif
#ifdef Q_OS_LINUX
    // The id of the package's desktop entry (and the macOS bundle): Wayland docks find the entry, and with it the
    // icon and name, by this id.
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.txp666.FluentHMIStudio"));
#endif

    // Exports take their theme mode and colour from here too, also when made with --export.
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
                              QStringLiteral("/FluentHMI");
    QDir().mkpath(configDir);
    FluentQt::FluentConfig::instance()->setFileName(QDir(configDir).filePath(QStringLiteral("fluent.json")));
    FluentQt::FluentConfig::instance()->setThemeMode(FluentQt::Theme::Auto);
    FluentQt::FluentConfig::instance()->load();
    // The language setting takes effect here, before the first window exists; FluentQtWidgets' own texts
    // (On/Off, the colour dialog) follow it.
    fhmi::installLanguage(&app, FluentQt::FluentConfig::instance()->localeName());
    FluentQt::ThemeManager::instance()->setTheme(FluentQt::FluentConfig::instance()->themeMode());
    FluentQt::ThemeManager::instance()->setAccentColor(FluentQt::FluentConfig::instance()->themeColor());
    fhmi::SvgWidgetPackRegistry::instance().discoverDefaultPacks();
    fhmi::SidecarPluginRegistry::instance().discoverDefaultPlugins();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("FluentHMI Studio"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption exportOption(
        QStringLiteral("export"), QStringLiteral("Export <project> as a standalone application into <dir>, then exit."),
        QStringLiteral("dir"));
    parser.addOption(exportOption);
    const QCommandLineOption updateOption(
        QStringLiteral("update"),
        QStringLiteral("Install the latest release if it is newer, then exit. The installation is replaced once "
                       "this process has ended."));
    parser.addOption(updateOption);
    parser.addPositionalArgument(QStringLiteral("project"), QStringLiteral("A .uidp project to open."));
    parser.process(app);
    const QStringList projects = parser.positionalArguments();

    if (parser.isSet(updateOption)) {
        return fhmi::UpdateController::runHeadless();
    }
    if (parser.isSet(exportOption)) {
        // Headless export, for scripts and CI.
        QTextStream err(stderr);
        if (projects.isEmpty()) {
            err << "--export needs a project file\n";
            return 2;
        }
        fhmi::Project project;
        QString error;
        if (!fhmi::Project::load(projects.first(), &project, &error)) {
            err << error << '\n';
            return 1;
        }
        const QString created = fhmi::ExportService::exportApplication(project, parser.value(exportOption), &error);
        if (created.isEmpty()) {
            err << error << '\n';
            return 1;
        }
        QTextStream(stdout) << QDir::toNativeSeparators(created) << '\n';
        return 0;
    }

    fhmi::MainWindow window;
    window.show();
    if (!projects.isEmpty()) {
        if (!window.checkAutoRecovery(projects.first()))
            window.openProject(projects.first());
    } else {
        QTimer::singleShot(0, &window, [&window]() { window.checkAutoRecovery(); });
    }
    return app.exec();
}
