// FluentHMI Runtime: what every exported application runs. It looks for its project
// next to itself (or inside its .app bundle), so an export is just a copy of this
// program with a project.uidp beside it, and the studio's appearance.json.
#include "comm/can/can_diagnostics.h"
#include "core/runtime_policy.h"
#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"
#include "player/player_window.h"
#include "runtime/appearance.h"
#include "runtime/audit_store.h"
#include "runtime/endpoint_overrides.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/ui_helpers.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/Theme.h>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QLockFile>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QStyleFactory>

#include <memory>
#include <optional>

namespace {

QString projectArgument(const QStringList &args)
{
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i).endsWith(QLatin1String(".uidp"), Qt::CaseInsensitive)) {
            return args.at(i);
        }
    }
    return QString();
}

// The project an exported application carries.
QString bundledProject()
{
    const QDir dir(QCoreApplication::applicationDirPath());
    for (const QString &candidate : {dir.filePath(QStringLiteral("project.uidp")),
                                     dir.filePath(QStringLiteral("../Resources/project.uidp"))}) {
        if (QFileInfo(candidate).isFile()) {
            return QDir::cleanPath(candidate);
        }
    }
    return QString();
}

std::optional<fhmi::RuntimePolicy> peekRuntimePolicy(const QString &projectPath, QString *errorOut)
{
    QFile file(projectPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = file.errorString();
        }
        return std::nullopt;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) {
            *errorOut = parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                     : QStringLiteral("invalid project JSON");
        }
        return std::nullopt;
    }
    const QJsonValue policyVal = doc.object().value(QStringLiteral("runtimePolicy"));
    if (!policyVal.isUndefined() && !policyVal.isObject()) {
        if (errorOut) {
            *errorOut = QStringLiteral("invalid runtimePolicy object");
        }
        return std::nullopt;
    }
    return fhmi::RuntimePolicy::fromJson(policyVal.toObject());
}

bool isSamePath(const QString &a, const QString &b)
{
    if (a.isEmpty() || b.isEmpty()) {
        return false;
    }
    const QString ca = QFileInfo(a).canonicalFilePath();
    const QString cb = QFileInfo(b).canonicalFilePath();
    if (!ca.isEmpty() && !cb.isEmpty()) {
        return ca == cb;
    }
    return QFileInfo(a).absoluteFilePath() == QFileInfo(b).absoluteFilePath();
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    Q_INIT_RESOURCE(app);
    Q_INIT_RESOURCE(fluentqtwidgets);
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QCoreApplication::setOrganizationName(QStringLiteral("FluentHMI"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FHMI_VERSION));
#ifdef FHMI_CAN_DIAGNOSTICS
    fhmi::CanDiagnostics::logFilePath();
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, []() { fhmi::CanDiagnostics::flush(); });
#endif

    const QString configFile = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
                               QStringLiteral("/FluentHMI/fluent.json");
    if (QFileInfo::exists(configFile)) {
        FluentQt::FluentConfig::instance()->setFileName(configFile);
        FluentQt::FluentConfig::instance()->load();
    }
    FluentQt::ThemeManager::instance()->setTheme(FluentQt::FluentConfig::instance()->themeMode());
    FluentQt::ThemeManager::instance()->setAccentColor(FluentQt::FluentConfig::instance()->themeColor());

    const QStringList args = app.arguments();
    const auto optionValue = [&args](const QString &name) {
        const int at = int(args.indexOf(name));
        return at >= 0 && at + 1 < args.size() ? args.at(at + 1) : QString();
    };
    const bool check = args.contains(QStringLiteral("--check"));
    const bool checkRuntime = args.contains(QStringLiteral("--check-runtime"));
    const bool kioskFlag = args.contains(QStringLiteral("--kiosk"));
    const bool allowMultiple = args.contains(QStringLiteral("--allow-multiple"));
    const QString theme = optionValue(QStringLiteral("--theme"));
    const QString screenshot = optionValue(QStringLiteral("--screenshot"));

    // Inspect bundled project.uidp FIRST before accepting any external .uidp CLI argument:
    // fail closed if the bundled project.uidp cannot be read/parsed; if lockExternalProjectArg is enabled,
    // ignore external CLI .uidp args, --allow-multiple, and --screenshot.
    const QString bundledPath = bundledProject();
    const QString cliProject = projectArgument(args);
    bool usingBundled = false;
    std::optional<fhmi::RuntimePolicy> bundledPolicy;
    QString path;
    if (!bundledPath.isEmpty()) {
        QString peekError;
        bundledPolicy = peekRuntimePolicy(bundledPath, &peekError);
        if (!bundledPolicy) {
            const QString msg = QCoreApplication::translate("fhmi", "内置工程文件损坏或无法读取：%1").arg(peekError);
            const QString platform = QGuiApplication::platformName();
            if (check || checkRuntime || platform == QLatin1String("offscreen") ||
                platform == QLatin1String("minimal")) {
                QTextStream(stderr) << msg << '\n';
            } else {
                FluentQt::MessageBox box(QCoreApplication::translate("fhmi", "无法加载工程"), msg, nullptr);
                box.hideCancelButton();
                box.exec();
            }
            return 1;
        }
        if (cliProject.isEmpty() || bundledPolicy->kiosk.lockExternalProjectArg ||
            isSamePath(cliProject, bundledPath)) {
            path = bundledPath;
            usingBundled = true;
        } else {
            path = cliProject;
        }
    } else {
        path = cliProject;
    }

    // The language goes first, before any widget exists: the exported one, else the studio's setting, else Auto
    // (FluentConfig's default when there is no fluent.json).
    QString language = usingBundled ? fhmi::appearanceLanguage(QFileInfo(bundledPath).absolutePath()) : QString();
    if (language.isEmpty()) {
        language = FluentQt::FluentConfig::instance()->localeName();
    }
    fhmi::installLanguage(&app, language);
    if (usingBundled) {
        fhmi::applyAppearance(QFileInfo(path).absolutePath());
#ifdef Q_OS_LINUX
        // Wayland docks show an application's icon only through its desktop entry, which they find by this id: an
        // entry named after the program (<App>.desktop, as the README shows) then matches the exported application.
        QGuiApplication::setDesktopFileName(QFileInfo(QCoreApplication::applicationFilePath()).fileName());
#endif
    }

    // Developer options: --theme light|dark overrides the saved theme, and
    // --screenshot <png> renders the whole surface to an image, then exits.
    if (theme == QLatin1String("dark") || theme == QLatin1String("light")) {
        FluentQt::ThemeManager::instance()->setTheme(theme == QLatin1String("dark") ? FluentQt::Theme::Dark
                                                                                   : FluentQt::Theme::Light);
    }

    // --check / --check-runtime / --screenshot: isolate settings/packs so checks & screenshots never touch live state.
    const bool headlessCheck = check || checkRuntime;
    if (path.isEmpty() && (headlessCheck || !screenshot.isEmpty())) {
        QTextStream(stderr) << "no project.uidp found\n";
        return 1;
    }
    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(nullptr, QCoreApplication::translate("fhmi", "打开工程"), QString(),
                                            QCoreApplication::translate("fhmi", "FluentHMI 工程 (*.uidp)"));
        if (path.isEmpty()) {
            return 0;
        }
    }
    const std::optional<fhmi::RuntimePolicy> preloadedPolicy =
        usingBundled ? bundledPolicy : peekRuntimePolicy(path, nullptr);
    const bool preLockExternal = (bundledPolicy && bundledPolicy->kiosk.lockExternalProjectArg) ||
                                 (preloadedPolicy && preloadedPolicy->kiosk.lockExternalProjectArg);
    const bool screenshotSelfCheck = !screenshot.isEmpty() && !preLockExternal;
    std::unique_ptr<QTemporaryDir> selfCheckDir;
    if (headlessCheck || screenshotSelfCheck) {
        selfCheckDir = std::make_unique<QTemporaryDir>();
        if (!selfCheckDir->isValid()) {
            QTextStream(stderr) << "failed to create temporary directory for runtime self-check\n";
            return 1;
        }
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, selfCheckDir->path());
        fhmi::EndpointOverrides::setBaseDirForTest(selfCheckDir->filePath(QStringLiteral("local")));
        fhmi::SvgWidgetPackRegistry::instance().clearDynamicPacksForTest();
        fhmi::SvgWidgetPackRegistry::instance().setUserPackDirForTest(
            selfCheckDir->filePath(QStringLiteral("widget-packs")));
        fhmi::SidecarPluginRegistry::instance().clearDynamicPluginsForTest();
        fhmi::SidecarPluginRegistry::instance().setUserPluginDirForTest(
            selfCheckDir->filePath(QStringLiteral("plugins")));
    } else {
        fhmi::SvgWidgetPackRegistry::instance().discoverDefaultPacks();
        fhmi::SidecarPluginRegistry::instance().discoverDefaultPlugins();
    }

    fhmi::Project project;
    QString error;
    if (!fhmi::Project::load(path, &project, &error)) {
        if (headlessCheck || screenshotSelfCheck) {
            QTextStream(stderr) << error << '\n';
            return 1;
        }
        FluentQt::MessageBox box(QCoreApplication::translate("fhmi", "无法加载工程"), error, nullptr);
        box.hideCancelButton();
        box.exec();
        return 1;
    }
    QCoreApplication::setApplicationName(project.appName);

    const fhmi::RuntimePolicy policy = fhmi::RuntimePolicy::fromJson(project.runtimePolicy);
    const bool lockExternal =
        (bundledPolicy && bundledPolicy->kiosk.lockExternalProjectArg) || policy.kiosk.lockExternalProjectArg;
    const bool effectiveAllowMultiple = lockExternal ? false : allowMultiple;
    const QString effectiveScreenshot = lockExternal ? QString() : screenshot;

    // Single-instance guard for bundled applications (unless disabled by policy or CLI override/checks).
    std::unique_ptr<QLockFile> instanceLock;
    if (usingBundled && policy.kiosk.singleInstance && !headlessCheck && effectiveScreenshot.isEmpty() &&
        !effectiveAllowMultiple) {
        const QString depDir = QFileInfo(path).absolutePath();
        const QString depKey = fhmi::EndpointOverrides::deploymentKey(project, depDir);
        const QString safeKey = fhmi::EndpointOverrides::safeDeploymentId(depKey);
        const QString lockDir = QDir(fhmi::EndpointOverrides::baseDir()).filePath(QStringLiteral("locks"));
        const auto showLockError = [&](const QString &title, const QString &detail) {
            const QString platform = QGuiApplication::platformName();
            if (platform == QLatin1String("offscreen") || platform == QLatin1String("minimal")) {
                QTextStream(stderr) << detail << '\n';
            } else {
                FluentQt::MessageBox box(title, detail, nullptr);
                box.hideCancelButton();
                box.exec();
            }
        };
        if (!QDir().mkpath(lockDir)) {
            showLockError(
                QCoreApplication::translate("fhmi", "无法创建单实例锁"),
                QCoreApplication::translate("fhmi", "无法创建锁目录：%1").arg(QDir::toNativeSeparators(lockDir)));
            return 1;
        }
        const QString lockPath = QDir(lockDir).filePath(safeKey + QStringLiteral(".lock"));
        instanceLock = std::make_unique<QLockFile>(lockPath);
        instanceLock->setStaleLockTime(0);
        if (!instanceLock->tryLock(0)) {
            if (instanceLock->error() == QLockFile::LockFailedError) {
                const QString platform = QGuiApplication::platformName();
                if (platform == QLatin1String("offscreen") || platform == QLatin1String("minimal")) {
                    QTextStream(stdout) << "already-running: " << project.appName << '\n';
                } else {
                    FluentQt::MessageBox box(
                        QCoreApplication::translate("fhmi", "应用已在运行"),
                        QCoreApplication::translate("fhmi", "%1 已经在运行，无法重复启动。").arg(project.appName),
                        nullptr);
                    box.hideCancelButton();
                    box.exec();
                }
                return 0;
            }
            const QString reason =
                instanceLock->error() == QLockFile::PermissionError
                    ? QCoreApplication::translate("fhmi", "没有权限创建或访问单实例锁文件：%1").arg(QDir::toNativeSeparators(lockPath))
                    : QCoreApplication::translate("fhmi", "无法锁定单实例锁文件：%1").arg(QDir::toNativeSeparators(lockPath));
            showLockError(QCoreApplication::translate("fhmi", "无法创建单实例锁"), reason);
            return 1;
        }
    }

    if (checkRuntime) {
        fhmi::PlayerWindow window(project, nullptr, true, false, true,
                                  fhmi::RuntimeContext::RuntimeMode::SelfCheck);
        auto *ctx = window.surface() ? window.surface()->context() : nullptr;
        if (!ctx || !ctx->isActive()) {
            QTextStream(stderr) << "runtime context failed to activate\n";
            return 1;
        }
        auto *audit = ctx->auditStore();
        if (!audit) {
            QTextStream(stderr) << "audit store unavailable\n";
            return 1;
        }
        const QString tempAuditDb = selfCheckDir->filePath(QStringLiteral("selfcheck-audit.sqlite"));
        bool auditStorageFailed = false;
        QString auditError;
        QObject::connect(audit, &fhmi::AuditStore::storageError, &window, [&](const QString &msg) {
            auditStorageFailed = true;
            auditError = msg;
        });
        audit->configureProject(project.appName, QStringLiteral("self-check"), tempAuditDb);
        fhmi::AuditLogEntry probe;
        probe.operationId = audit->nextOperationId();
        probe.actorRole = QStringLiteral("system");
        probe.actorSource = QStringLiteral("SelfCheck");
        probe.actionKind = QStringLiteral("self_check");
        probe.target = project.appName;
        probe.outcome = fhmi::WriteOutcome::Verified;
        probe.detail = QStringLiteral("--check-runtime");
        audit->record(probe);
        audit->flush();
        QString queryError;
        const auto rows = fhmi::AuditStore::queryLogs(tempAuditDb, {}, {}, {}, 10, &queryError);
        audit->configureProject({}, {});
        if (auditStorageFailed || !queryError.isEmpty() || rows.isEmpty()) {
            QTextStream(stderr) << "audit store self-check failed: "
                                << (!auditError.isEmpty() ? auditError : queryError) << '\n';
            return 1;
        }
        QTextStream(stdout) << "ok-runtime: " << project.appName << '\n';
        return 0;
    }

    const bool kiosk = kioskFlag || policy.kiosk.fullscreen;
    const bool isScreenshot = !effectiveScreenshot.isEmpty();
    fhmi::PlayerWindow window(
        project, nullptr, !check, kiosk, isScreenshot,
        isScreenshot ? fhmi::RuntimeContext::RuntimeMode::SelfCheck : fhmi::RuntimeContext::RuntimeMode::Normal);
    // The project's icon for the whole application too: the Dock and the taskbar show it.
    if (!project.icon.isEmpty()) {
        QApplication::setWindowIcon(window.windowIcon());
    }
    if (check) {
        QTextStream(stdout) << "ok: " << project.appName << '\n';
        return 0;
    }
    if (kiosk && effectiveScreenshot.isEmpty()) {
        window.showFullScreen();
    } else {
        window.show();
    }
    if (!effectiveScreenshot.isEmpty()) {
        QTimer::singleShot(1000, &window, [&window, effectiveScreenshot]() {
            const bool saved = window.surface()->grab().save(effectiveScreenshot);
            QTextStream(saved ? stdout : stderr) << (saved ? "saved " : "cannot save ") << effectiveScreenshot << '\n';
            QCoreApplication::exit(saved ? 0 : 1);
        });
    }
    return app.exec();
}
