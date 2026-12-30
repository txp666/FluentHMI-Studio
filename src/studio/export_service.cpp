#include "studio/export_service.h"

#include "core/binding.h"
#include "core/runtime_policy.h"
#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"
#include "runtime/appearance.h"
#include "runtime/endpoint_overrides.h"

#include "monocypher.h"

#include <FluentQtWidgets/Config.h>

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QtEndian>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QPainter>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fhmi {

namespace {

void wipeByteArray(QByteArray &buf)
{
    if (!buf.isEmpty()) {
        crypto_wipe(buf.data(), size_t(buf.size()));
        buf.clear();
    }
}

void wipeString(QString &str)
{
    if (!str.isEmpty()) {
        crypto_wipe(str.data(), size_t(str.size()) * sizeof(QChar));
        str.clear();
    }
}

bool hasExternalExtensionDependencies(const Project &project)
{
    if (SidecarPlugin::usesSidecarPlugin(project.widgets, project.logic)) {
        return true;
    }
    bool found = false;
    visitWidgets(project.widgets, [&found](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
        const QJsonObject binding = widget.value(QStringLiteral("binding")).toObject();
        if (isExtensionPackWidgetType(type) || type == QLatin1String("PluginConfigCard") ||
            binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin ||
            props.value(QStringLiteral("commandMode")).toString() == ParseMode::Plugin) {
            found = true;
            return false;
        }
        return true;
    });
    return found;
}

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

// Recursive copy that keeps symbolic links as links (macOS frameworks rely on them).
bool copyTree(const QString &source, const QString &target, QString *error)
{
    const QFileInfo info(source);
    if (info.isSymLink()) {
        return QFile::link(info.symLinkTarget().startsWith(info.absolutePath())
                               ? QDir(info.absolutePath()).relativeFilePath(info.symLinkTarget())
                               : info.symLinkTarget(),
                           target) ||
               fail(error, QCoreApplication::translate("fhmi", "无法创建链接: %1").arg(target));
    }
    if (info.isDir()) {
        if (!QDir().mkpath(target)) {
            return fail(error,
                        QCoreApplication::translate("fhmi", "无法创建目录: %1").arg(QDir::toNativeSeparators(target)));
        }
        const QStringList entries =
            QDir(source).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QString &entry : entries) {
            if (!copyTree(QDir(source).filePath(entry), QDir(target).filePath(entry), error)) {
                return false;
            }
        }
        return true;
    }
    if (!QFile::copy(source, target)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法复制: %1").arg(QDir::toNativeSeparators(source)));
    }
    QFile::setPermissions(target, QFile::permissions(source));
    return true;
}

#if defined(Q_OS_WIN)
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif

bool isSymLinkOrJunction(const QFileInfo &fi)
{
    return fi.isSymLink() || fi.isJunction();
}

bool isCanonicalInsideRoot(const QString &canonicalRoot, const QString &candidateCanonical)
{
    if (canonicalRoot.isEmpty() || candidateCanonical.isEmpty()) {
        return false;
    }
    if (candidateCanonical.compare(canonicalRoot, kFsCase) == 0) {
        return true;
    }
    const QString prefix =
        canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    return candidateCanonical.startsWith(prefix, kFsCase);
}

// Copies a validated .fhmiplugin directory while preserving executable permissions and refusing
// any symlink or path escaping the plugin root.
bool copyValidatedPluginTree(const QString &sourceDir, const QString &targetDir, QString *error)
{
    const QFileInfo srcFi(sourceDir);
    if (isSymLinkOrJunction(srcFi)) {
        return fail(error, QCoreApplication::translate("fhmi", "协议插件目录不允许为符号链接: %1")
                               .arg(QDir::toNativeSeparators(sourceDir)));
    }
    const QString canonicalRoot = srcFi.canonicalFilePath();
    if (canonicalRoot.isEmpty() || !QFileInfo(canonicalRoot).isDir()) {
        return fail(error,
                    QCoreApplication::translate("fhmi", "协议插件目录不存在: %1").arg(QDir::toNativeSeparators(sourceDir)));
    }
    QDir dst(targetDir);
    if (!dst.exists() && !dst.mkpath(QStringLiteral("."))) {
        return fail(error,
                    QCoreApplication::translate("fhmi", "无法创建目录: %1").arg(QDir::toNativeSeparators(targetDir)));
    }
    QDirIterator it(canonicalRoot, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (isSymLinkOrJunction(fi)) {
            return fail(error, QCoreApplication::translate("fhmi", "协议插件不允许包含符号链接: %1").arg(fi.fileName()));
        }
        const QString entryCanonical = fi.canonicalFilePath();
        if (entryCanonical.isEmpty() || !isCanonicalInsideRoot(canonicalRoot, entryCanonical)) {
            return fail(error, QCoreApplication::translate("fhmi", "协议插件包含越界符号链接或非法路径: %1")
                                   .arg(fi.fileName()));
        }
        const QString rel = QDir(canonicalRoot).relativeFilePath(fi.absoluteFilePath());
        const QString targetPath = dst.filePath(rel);
        if (fi.isDir()) {
            if (!QDir().mkpath(targetPath)) {
                return fail(error, QCoreApplication::translate("fhmi", "无法创建目录: %1")
                                       .arg(QDir::toNativeSeparators(targetPath)));
            }
        } else if (fi.isFile()) {
            const QString parent = QFileInfo(targetPath).absolutePath();
            if (!QDir().mkpath(parent)) {
                return fail(error, QCoreApplication::translate("fhmi", "无法创建目录: %1")
                                       .arg(QDir::toNativeSeparators(parent)));
            }
            if (!QFile::copy(entryCanonical, targetPath)) {
                return fail(error, QCoreApplication::translate("fhmi", "无法复制: %1")
                                       .arg(QDir::toNativeSeparators(entryCanonical)));
            }
            QFile::setPermissions(targetPath, fi.permissions());
        }
    }
    return true;
}

// A name in assets/ that no other copied file has taken.
QString assetName(const QString &source, QSet<QString> &used)
{
    const QFileInfo info(source);
    QString name = info.fileName();
    constexpr QStringView mapSuffix = u".mbmap.json";
    const QString stem = name.endsWith(mapSuffix, Qt::CaseInsensitive) ? name.chopped(mapSuffix.size()) : info.completeBaseName();
    const QString suffix = name.mid(stem.size());
    for (int n = 1; used.contains(name); ++n) {
        name = QStringLiteral("%1_%2%3").arg(stem).arg(n).arg(suffix);
    }
    used.insert(name);
    return name;
}

// The largest image in the file (an .ico holds several), or a null image when it cannot be read.
QImage largestImage(const QString &path)
{
    QImageReader reader(path);
    QImage largest;
    for (int i = 0; i < std::max(1, reader.imageCount()); ++i) {
        if (i > 0 && !reader.jumpToImage(i)) {
            break;
        }
        const QImage image = reader.read();
        if (image.width() * image.height() > largest.width() * largest.height()) {
            largest = image;
        }
    }
    return largest;
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
// The image scaled into a square of `side` pixels, centred on a transparent background.
QImage squared(const QImage &image, int side)
{
    QImage canvas(side, side, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    const QImage scaled = image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&canvas);
    painter.drawImage((side - scaled.width()) / 2, (side - scaled.height()) / 2, scaled);
    return canvas;
}
#endif

struct BundledAssetKind
{
    const char *type;
    const char *property;
    const char *unreadable;
    const char *uncopyable;
    const char *rows = nullptr;
};

constexpr auto mapUnreadable = QT_TRANSLATE_NOOP("fhmi", "Modbus 点表不存在或不可读: %1");
constexpr auto mapUncopyable = QT_TRANSLATE_NOOP("fhmi", "无法复制 Modbus 点表: %1");
constexpr BundledAssetKind kBundledAssetKinds[] = {
    {"ImageDisplay", "imagePath", QT_TRANSLATE_NOOP("fhmi", "图片不存在或不可读: %1"),
     QT_TRANSLATE_NOOP("fhmi", "无法复制图片: %1")},
    {"VisionView", "sourceUrl", QT_TRANSLATE_NOOP("fhmi", "图片不存在或不可读: %1"),
     QT_TRANSLATE_NOOP("fhmi", "无法复制图片: %1")},
    {"CanConfigCard", "dbcFile", QT_TRANSLATE_NOOP("fhmi", "DBC 文件不存在或不可读: %1"),
     QT_TRANSLATE_NOOP("fhmi", "无法复制 DBC 文件: %1"), "canChannels"},
    {"SerialConfigCard", "modbusMapFile", mapUnreadable, mapUncopyable},
    {"TcpConfigCard", "modbusMapFile", mapUnreadable, mapUncopyable, "tcpTargets"},
    {"UdpConfigCard", "modbusMapFile", mapUnreadable, mapUncopyable},
    {"MqttConfigCard", "modbusMapFile", mapUnreadable, mapUncopyable},
};

template <typename Map>
bool mapAssetPaths(QJsonObject &widget, const Map &map)
{
    const auto original = widget.value(QStringLiteral("properties")).toObject();
    auto props = original;
    const auto type = widget.value(QStringLiteral("type")).toString();
    for (const auto &kind : kBundledAssetKinds) {
        if (type != QLatin1String(kind.type))
            continue;
        if (type == QLatin1String("VisionView")) {
            const QString mode = props.value(QStringLiteral("sourceMode"))
                                     .toString(QStringLiteral("本地图像/测试源")) // i18n: value
                                     .trimmed();
            const QString url = props.value(QStringLiteral("sourceUrl")).toString().trimmed();
            if (mode != QStringLiteral("本地图像/测试源") || url.isEmpty() || // i18n: value
                url.compare(QStringLiteral("sim://inspection"), Qt::CaseInsensitive) == 0) {
                continue;
            }
        }
        const auto apply = [&](QJsonObject &object) {
            const auto key = QLatin1String(kind.property);
            const auto file = object.value(key).toString();
            auto path = type == QLatin1String("VisionView") ? file.trimmed() : file;
            if (!path.isEmpty() && !map(path, kind))
                return false;
            if (path != file)
                object.insert(key, path);
            return true;
        };
        if (!apply(props))
            return false;
        if (kind.rows) {
            const auto key = QLatin1String(kind.rows);
            auto rows = props.value(key).toArray();
            for (qsizetype i = 0; i < rows.size(); ++i) {
                auto row = rows.at(i).toObject();
                if (!apply(row))
                    return false;
                rows[i] = row;
            }
            if (!rows.isEmpty())
                props.insert(key, rows);
        }
    }
    if (props != original)
        widget.insert(QStringLiteral("properties"), props);
    return true;
}

bool readableAsset(const QString &path, const BundledAssetKind &kind, QString *error)
{
    const QFileInfo source(path);
    return (source.isFile() && source.isReadable()) ||
           fail(error, QCoreApplication::translate("fhmi", kind.unreadable).arg(QDir::toNativeSeparators(path)));
}

// Verifies every referenced asset exists and is readable before copying the runtime.
bool validateAssets(const QJsonArray &widgets, const QDir &base, QString *error)
{
    return visitWidgets(widgets, [&](QJsonObject widget) {
        return mapAssetPaths(widget, [&](QString &path, const BundledAssetKind &kind) {
            return readableAsset(base.absoluteFilePath(path), kind, error);
        });
    });
}

// Copy referenced assets and point the exported widgets at the copies.
bool bundleAssets(QJsonArray &widgets, const QDir &base, const QDir &assets, QSet<QString> &used, QString *error)
{
    for (int i = 0; i < widgets.size(); ++i) {
        QJsonObject widget = widgets.at(i).toObject();
        if (!mapAssetPaths(widget, [&](QString &path, const BundledAssetKind &kind) {
            const auto source = base.absoluteFilePath(path);
            if (!readableAsset(source, kind, error))
                return false;
            const QString name = assetName(source, used);
            if (!assets.mkpath(QStringLiteral(".")) || !QFile::copy(source, assets.filePath(name))) {
                return fail(error, QCoreApplication::translate("fhmi", kind.uncopyable)
                                       .arg(QDir::toNativeSeparators(source)));
            }
            path = QStringLiteral("assets/") + name;
            return true;
        }))
            return false;
        QJsonArray children = widget.value(QStringLiteral("children")).toArray();
        if (!children.isEmpty()) {
            if (!bundleAssets(children, base, assets, used, error)) {
                return false;
            }
            widget.insert(QStringLiteral("children"), children);
        }
        widgets[i] = widget;
    }
    return true;
}

bool removePath(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        return true;
    }
    return info.isDir() && !info.isSymLink() ? QDir(path).removeRecursively() : QFile::remove(path);
}

bool movePath(const QString &from, const QString &to)
{
    const QFileInfo info(from);
    return info.isDir() && !info.isSymLink() ? QDir().rename(from, to) : QFile::rename(from, to);
}

bool projectUsesCanCard(const QJsonArray &widgets)
{
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        return widget.value(QStringLiteral("type")).toString() != QLatin1String("CanConfigCard");
    });
}

#ifdef Q_OS_MACOS
const QString pcanBundlePath = QStringLiteral("Contents/Frameworks/libPCBUSB.dylib");

bool bundlePcanDriver(const QString &runtime, const QString &staging, bool usesCan, QString *error)
{
    const QFileInfo target(QDir(staging).filePath(pcanBundlePath));
    if (!target.exists() && !target.isSymLink() && !usesCan) {
        return true;
    }
    if (!target.isFile() || target.isSymLink()) {
        const QStringList candidates{QDir(runtime).filePath(pcanBundlePath),
                                     QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../Frameworks/libPCBUSB.dylib")),
                                     QStringLiteral("/usr/local/lib/libPCBUSB.dylib")};
        QString source;
        QString brokenLink;
        for (const QString &candidate : candidates) {
            const QFileInfo info(candidate);
            if (info.isFile()) {
                source = info.canonicalFilePath();
                break;
            }
            if (info.isSymLink()) {
                brokenLink = candidate;
            }
        }
        if (source.isEmpty()) {
            return brokenLink.isEmpty() || fail(error, QCoreApplication::translate("fhmi", "无法复制: %1").arg(brokenLink));
        }
        if (!QDir().mkpath(target.absolutePath()) || (target.isSymLink() && !QFile::remove(target.filePath())) ||
            !QFile::copy(source, target.filePath())) {
            return fail(error, QCoreApplication::translate("fhmi", "无法复制: %1").arg(source));
        }
    }

    const QDir notices(QDir(staging).filePath(QStringLiteral("Contents/Resources/licenses/pcbusb")));
    if (!notices.mkpath(QStringLiteral("."))) {
        return fail(error, QCoreApplication::translate("fhmi", "无法创建目录: %1").arg(notices.path()));
    }
    for (const QString &name : {QStringLiteral("LICENSE"), QStringLiteral("NOTICE")}) {
        const QString path = notices.filePath(name);
        if (!QFileInfo::exists(path) && !QFile::copy(QStringLiteral(":/fluenthmi/licenses/pcbusb/") + name, path)) {
            return fail(error, QCoreApplication::translate("fhmi", "无法复制: %1").arg(path));
        }
    }
    return true;
}
#endif

// Copies vendor CAN driver files and folders (ZLG's zlgcan.dll + kerneldlls/ or zlgcan/, PEAK's PCANBasic.dll,
// ControlCAN.dll) placed beside Studio or the runtime into `targetDir` so exported applications work out of the box.
[[maybe_unused]] bool bundleCanDrivers(const QList<QDir> &sourceDirs, const QString &targetDir, QString *error)
{
    static const QStringList kDriverFilePatterns{
        QStringLiteral("zlgcan.dll"),
        QStringLiteral("PCANBasic.dll"),
        QStringLiteral("ControlCAN.dll"),
    };
    static const QStringList kDriverDirNames{
        QStringLiteral("kerneldlls"),
        QStringLiteral("zlgcan"),
    };

    for (const QDir &dir : sourceDirs) {
        if (!dir.exists()) {
            continue;
        }
        QStringList entries = dir.entryList(kDriverFilePatterns, QDir::Files);
        for (const QString &subDir : dir.entryList(kDriverDirNames, QDir::Dirs | QDir::NoDotAndDotDot)) {
            entries.append(subDir);
        }
        // If kerneldlls/dll_cfg.ini names companion kernel DLLs that were placed directly in `dir`, include them too.
        QFile ini(dir.filePath(QStringLiteral("kerneldlls/dll_cfg.ini")));
        if (ini.open(QIODevice::ReadOnly)) {
            const QStringList lines = QString::fromLocal8Bit(ini.readAll()).split(QLatin1Char('\n'));
            for (const QString &raw : lines) {
                const QString line = raw.trimmed();
                const qsizetype eq = line.indexOf(QLatin1Char('='));
                if (eq < 0 || line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#'))) {
                    continue;
                }
                const QStringList fields = line.mid(eq + 1).simplified().split(QLatin1Char(' '));
                if (!fields.isEmpty() && !fields.first().isEmpty()) {
                    for (const QString &matched : dir.entryList({fields.first()}, QDir::Files)) {
                        if (!entries.contains(matched)) {
                            entries.append(matched);
                        }
                    }
                }
            }
        }
        for (const QString &entry : std::as_const(entries)) {
            const QString dst = QDir(targetDir).filePath(entry);
            if (QFileInfo::exists(dst)) {
                continue;
            }
            if (!copyTree(dir.filePath(entry), dst, error)) {
                return false;
            }
        }
    }
    return true;
}

#ifdef Q_OS_MACOS
QString plistEscape(const QString &text)
{
    return text.toHtmlEscaped();
}

// Sets the name the Finder and Dock show, an identifier of the app's own and, if given, its icon file.
bool rebrandInfoPlist(const QString &plistPath, const QString &appName, const QString &iconFile, QString *error)
{
    QFile file(plistPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法读取 Info.plist"));
    }
    QString plist = QString::fromUtf8(file.readAll());
    file.close();
    const auto setKey = [&plist](const QString &key, const QString &value) {
        const QString tag = QStringLiteral("<key>%1</key>").arg(key);
        const auto at = plist.indexOf(tag);
        const QString entry = QStringLiteral("<string>%1</string>").arg(plistEscape(value));
        if (at < 0) {
            plist.replace(QStringLiteral("</dict>\n</plist>"), QStringLiteral("\t%1\n\t%2\n</dict>\n</plist>").arg(tag, entry));
            return;
        }
        const auto start = plist.indexOf(QStringLiteral("<string>"), at);
        const auto end = plist.indexOf(QStringLiteral("</string>"), start);
        if (start >= 0 && end > start) {
            plist.replace(start, end + 9 - start, entry);
        }
    };
    const QByteArray hash = QCryptographicHash::hash(appName.toUtf8(), QCryptographicHash::Sha1).toHex().left(10);
    setKey(QStringLiteral("CFBundleName"), appName);
    setKey(QStringLiteral("CFBundleDisplayName"), appName);
    setKey(QStringLiteral("CFBundleIdentifier"), QStringLiteral("io.github.txp666.fluenthmi.app") + QString::fromLatin1(hash));
    if (!iconFile.isEmpty()) {
        setKey(QStringLiteral("CFBundleIconFile"), iconFile);
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法写入 Info.plist"));
    }
    file.write(plist.toUtf8());
    return true;
}

// The bundle's icon, made by iconutil (part of every macOS) from an iconset of the image.
bool writeIcns(const QImage &image, const QString &target, QString *error)
{
    const QString cannot = QCoreApplication::translate("fhmi", "无法生成应用图标");
    QTemporaryDir dir;
    const QString iconset = dir.filePath(QStringLiteral("icon.iconset"));
    if (!dir.isValid() || !QDir().mkpath(iconset)) {
        return fail(error, cannot);
    }
    for (const int side : {16, 32, 128, 256, 512}) {
        if (!squared(image, side).save(QStringLiteral("%1/icon_%2x%2.png").arg(iconset).arg(side), "PNG") ||
            !squared(image, side * 2).save(QStringLiteral("%1/icon_%2x%2@2x.png").arg(iconset).arg(side), "PNG")) {
            return fail(error, cannot);
        }
    }
    QProcess iconutil;
    iconutil.start(QStringLiteral("/usr/bin/iconutil"),
                   {QStringLiteral("-c"), QStringLiteral("icns"), QStringLiteral("-o"), target, iconset});
    if (!iconutil.waitForFinished(60000) || iconutil.exitStatus() != QProcess::NormalExit || iconutil.exitCode() != 0 ||
        !QFileInfo(target).isFile()) {
        return fail(error, QStringLiteral("%1: %2").arg(
                               cannot, QString::fromLocal8Bit(iconutil.readAllStandardError()).trimmed()));
    }
    return true;
}

#endif

#ifdef Q_OS_LINUX
// How an exported application starts: from its own folder, wherever it is called from, and on a desktop through X11
// (XWayland under Wayland) unless QT_QPA_PLATFORM says otherwise, which is where the frameless title bar is proven.
bool writeStartScript(const QString &folder, const QString &program, QString *error)
{
    static const char script[] = R"SH(#!/bin/sh
cd "$(dirname "$(readlink -f "$0")")" || exit 1
if [ -z "${QT_QPA_PLATFORM:-}" ] && [ -n "${DISPLAY:-}" ]; then
    QT_QPA_PLATFORM=xcb
    export QT_QPA_PLATFORM
fi
exec './%1' "$@"
)SH";
    QString quoted = program;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    const QString path = QDir(folder).filePath(QStringLiteral("start.sh"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(QString::fromUtf8(script).arg(quoted).toUtf8()) < 0) {
        return fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(path));
    }
    file.close();
    return QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup |
                                           QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther) ||
           fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(path));
}

// `folder` inside `parent` as a tar.gz, which keeps the program's executable bit wherever it is copied to. The
// system's tar makes it; every Linux has one.
bool packFolder(const QString &parent, const QString &folder, const QString &archive, QString *error)
{
    QProcess tar;
    tar.setProcessChannelMode(QProcess::MergedChannels);
    tar.start(QStringLiteral("tar"), {QStringLiteral("-czf"), archive, QStringLiteral("-C"), parent,
                                      QStringLiteral("--"), folder});
    // Long enough for a slow board to compress the runtime's Qt.
    const bool finished = tar.waitForFinished(600000);
    if (!finished || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
        const QString reason = tar.error() == QProcess::FailedToStart ? tar.errorString()
                                                                      : QString::fromLocal8Bit(tar.readAll()).trimmed();
        tar.kill();
        tar.waitForFinished(5000);
        return fail(error, QCoreApplication::translate("fhmi", "无法打包应用: %1").arg(reason));
    }
    return true;
}
#endif

#ifdef Q_OS_WIN
// The exported program's icon on Windows. Explorer shows the first icon group in an .exe, and Qt's windows
// start with the one named IDI_ICON1 (resources/app_icon.rc.in); the runtime's groups and their images are
// replaced by one group of the project's icon, under the name and language the runtime's first group had.

// One image of an icon: its directory entry and its data (a DIB or a PNG), as an RT_ICON resource holds it.
struct IconImage
{
    quint8 width = 0; // 0 means 256
    quint8 height = 0;
    quint8 colors = 0;
    quint16 planes = 1;
    quint16 bitCount = 32;
    QByteArray data;
};

// The images of an .ico file, or none if it is not one.
QList<IconImage> icoImages(const QByteArray &ico)
{
    if (ico.size() < 6 || qFromLittleEndian<quint16>(ico.constData()) != 0 ||
        qFromLittleEndian<quint16>(ico.constData() + 2) != 1) {
        return {};
    }
    QList<IconImage> images;
    const int count = qFromLittleEndian<quint16>(ico.constData() + 4);
    for (int i = 0; i < count; ++i) {
        if (6 + 16 * (i + 1) > ico.size()) {
            return {};
        }
        const char *entry = ico.constData() + 6 + 16 * i;
        const quint32 size = qFromLittleEndian<quint32>(entry + 8);
        const quint32 offset = qFromLittleEndian<quint32>(entry + 12);
        if (size == 0 || quint64(offset) + size > quint64(ico.size())) {
            return {};
        }
        IconImage image;
        image.width = quint8(entry[0]);
        image.height = quint8(entry[1]);
        image.colors = quint8(entry[2]);
        // Some writers leave these 0 for PNG images.
        image.planes = std::max<quint16>(1, qFromLittleEndian<quint16>(entry + 4));
        image.bitCount = qFromLittleEndian<quint16>(entry + 6) ? qFromLittleEndian<quint16>(entry + 6) : quint16(32);
        image.data = ico.mid(offset, size);
        images.append(image);
    }
    return images;
}

// The image at the usual icon sizes, each written by Qt's ICO writer.
QList<IconImage> iconImagesOf(const QImage &image)
{
    QList<IconImage> images;
    for (const int side : {16, 24, 32, 48, 64, 128, 256}) {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, "ico");
        const QList<IconImage> one = writer.write(squared(image, side)) ? icoImages(buffer.data()) : QList<IconImage>();
        if (one.size() != 1) {
            return {};
        }
        images.append(one.first());
    }
    return images;
}

// A group icon resource of the program, with each language it exists in and the RT_ICON ids it uses.
struct IconGroup
{
    std::wstring name; // empty for a numeric id
    WORD id = 0;
    WORD language = 0;
    QList<WORD> icons;

    LPCWSTR key() const { return name.empty() ? MAKEINTRESOURCEW(id) : name.c_str(); }
};

const LPCWSTR kIconType = MAKEINTRESOURCEW(3);       // RT_ICON
const LPCWSTR kGroupIconType = MAKEINTRESOURCEW(14); // RT_GROUP_ICON

BOOL CALLBACK collectGroupName(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR groups)
{
    IconGroup group;
    if (IS_INTRESOURCE(name)) {
        group.id = WORD(reinterpret_cast<ULONG_PTR>(name));
    } else {
        group.name = name;
    }
    reinterpret_cast<QList<IconGroup> *>(groups)->append(group);
    return TRUE;
}

BOOL CALLBACK collectLanguage(HMODULE, LPCWSTR, LPCWSTR, WORD language, LONG_PTR languages)
{
    reinterpret_cast<QList<WORD> *>(languages)->append(language);
    return TRUE;
}

bool replaceProgramIcon(const QString &exe, const QList<IconImage> &images, QString *error)
{
    const QString cannot =
        QCoreApplication::translate("fhmi", "无法写入程序图标: %1").arg(QDir::toNativeSeparators(exe));
    const std::wstring path = QDir::toNativeSeparators(exe).toStdWString();
    QList<IconGroup> groups;
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) {
        return fail(error, cannot);
    }
    QList<IconGroup> named;
    EnumResourceNamesW(module, kGroupIconType, collectGroupName, reinterpret_cast<LONG_PTR>(&named));
    for (const IconGroup &name : std::as_const(named)) {
        QList<WORD> languages;
        EnumResourceLanguagesW(module, kGroupIconType, name.key(), collectLanguage,
                               reinterpret_cast<LONG_PTR>(&languages));
        for (const WORD language : std::as_const(languages)) {
            IconGroup group = name;
            group.language = language;
            // GRPICONDIR: 6 bytes, then 14 per image, each ending in its RT_ICON id.
            HRSRC found = FindResourceExW(module, kGroupIconType, group.key(), language);
            HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
            const auto *data = loaded ? static_cast<const uchar *>(LockResource(loaded)) : nullptr;
            const DWORD size = found ? SizeofResource(module, found) : 0;
            const int count = data && size >= 6 ? qFromLittleEndian<quint16>(data + 4) : 0;
            for (int i = 0; i < count && DWORD(6 + 14 * (i + 1)) <= size; ++i) {
                group.icons.append(qFromLittleEndian<quint16>(data + 6 + 14 * i + 12));
            }
            groups.append(group);
        }
    }
    FreeLibrary(module); // a mapped file cannot be rewritten

    HANDLE update = BeginUpdateResourceW(path.c_str(), FALSE);
    if (!update) {
        return fail(error, cannot);
    }
    // Removing what is not there only fails; the writes below are what must succeed.
    for (const IconGroup &group : std::as_const(groups)) {
        UpdateResourceW(update, kGroupIconType, group.key(), group.language, nullptr, 0);
        for (const WORD icon : group.icons) {
            UpdateResourceW(update, kIconType, MAKEINTRESOURCEW(icon), group.language, nullptr, 0);
        }
    }
    const IconGroup target = groups.isEmpty()
                                 ? IconGroup{L"IDI_ICON1", 0, WORD(MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL)), {}}
                                 : groups.first();
    QByteArray directory(6, '\0');
    qToLittleEndian<quint16>(1, directory.data() + 2);
    qToLittleEndian<quint16>(quint16(images.size()), directory.data() + 4);
    bool ok = true;
    for (int i = 0; i < images.size(); ++i) {
        const IconImage &image = images.at(i);
        const WORD id = WORD(i + 1);
        ok = ok && UpdateResourceW(update, kIconType, MAKEINTRESOURCEW(id), target.language,
                                   const_cast<char *>(image.data.constData()), DWORD(image.data.size()));
        char entry[14] = {};
        entry[0] = char(image.width);
        entry[1] = char(image.height);
        entry[2] = char(image.colors);
        qToLittleEndian<quint16>(image.planes, entry + 4);
        qToLittleEndian<quint16>(image.bitCount, entry + 6);
        qToLittleEndian<quint32>(quint32(image.data.size()), entry + 8);
        qToLittleEndian<quint16>(id, entry + 12);
        directory.append(entry, sizeof entry);
    }
    ok = ok && UpdateResourceW(update, kGroupIconType, target.key(), target.language, directory.data(),
                               DWORD(directory.size()));
    // On a failed write, discard every change rather than leave the program without an icon.
    const bool written = EndUpdateResourceW(update, ok ? FALSE : TRUE) && ok;
    return written || fail(error, cannot);
}

const LPCWSTR kVersionType = MAKEINTRESOURCEW(16); // RT_VERSION

void align4(QByteArray &data)
{
    while (data.size() % 4) {
        data.append('\0');
    }
}

// One node of a VS_VERSIONINFO tree: header, key, then its value and children, each on a 32-bit boundary.
// Its length leaves out any padding after it, as the format asks.
QByteArray versionNode(const QString &key, quint16 type, const QByteArray &value, quint16 valueLength,
                       const QList<QByteArray> &children = {})
{
    QByteArray node(6, '\0');
    node.append(reinterpret_cast<const char *>(key.utf16()), (key.size() + 1) * 2);
    if (!value.isEmpty()) {
        align4(node);
        node.append(value);
    }
    for (const QByteArray &child : children) {
        align4(node);
        node.append(child);
    }
    qToLittleEndian<quint16>(quint16(node.size()), node.data());
    qToLittleEndian<quint16>(valueLength, node.data() + 2);
    qToLittleEndian<quint16>(type, node.data() + 4);
    return node;
}

QByteArray versionString(const QString &key, const QString &text)
{
    const QByteArray value(reinterpret_cast<const char *>(text.utf16()), (text.size() + 1) * 2);
    return versionNode(key, 1, value, quint16(text.size() + 1));
}

// The exported program's version information names the app; the runtime's names FluentHMI Studio. The
// version numbers stay the runtime's, and like PyQt UI Designer's exports it names no company or copyright.
bool renameProgram(const QString &exe, const QString &appName, QString *error)
{
    const QString cannot =
        QCoreApplication::translate("fhmi", "无法写入程序信息: %1").arg(QDir::toNativeSeparators(exe));
    const std::wstring path = QDir::toNativeSeparators(exe).toStdWString();
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) {
        return fail(error, cannot);
    }
    QList<WORD> languages;
    EnumResourceLanguagesW(module, kVersionType, MAKEINTRESOURCEW(1), collectLanguage,
                           reinterpret_cast<LONG_PTR>(&languages));
    QByteArray fixed;
    if (!languages.isEmpty()) {
        HRSRC found = FindResourceExW(module, kVersionType, MAKEINTRESOURCEW(1), languages.first());
        HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
        const auto *data = loaded ? static_cast<const char *>(LockResource(loaded)) : nullptr;
        const DWORD size = found ? SizeofResource(module, found) : 0;
        // VS_FIXEDFILEINFO follows the 6-byte header and the key L"VS_VERSION_INFO", 32-bit aligned.
        if (data && size >= 40 + 52 && qFromLittleEndian<quint32>(data + 40) == 0xFEEF04BD) {
            fixed = QByteArray(data + 40, 52);
        }
    }
    FreeLibrary(module);
    if (fixed.isEmpty()) {
        return true; // no version information to rename
    }

    const quint32 high = qFromLittleEndian<quint32>(fixed.constData() + 8);
    const quint32 low = qFromLittleEndian<quint32>(fixed.constData() + 12);
    const QString version = QStringLiteral("%1.%2.%3").arg(high >> 16).arg(high & 0xFFFF).arg(low >> 16);
    const QByteArray strings = versionNode(
        QStringLiteral("StringFileInfo"), 1, {}, 0,
        {versionNode(QStringLiteral("040904b0"), 1, {}, 0,
                     {versionString(QStringLiteral("FileDescription"), appName),
                      versionString(QStringLiteral("FileVersion"), version),
                      versionString(QStringLiteral("InternalName"), appName),
                      versionString(QStringLiteral("OriginalFilename"), QFileInfo(exe).fileName()),
                      versionString(QStringLiteral("ProductName"), appName),
                      versionString(QStringLiteral("ProductVersion"), version)})});
    QByteArray translation(4, '\0'); // US English, UTF-16, as the string table's key says
    qToLittleEndian<quint16>(0x0409, translation.data());
    qToLittleEndian<quint16>(1200, translation.data() + 2);
    const QByteArray variables = versionNode(QStringLiteral("VarFileInfo"), 1, {}, 0,
                                             {versionNode(QStringLiteral("Translation"), 0, translation, 4)});
    const QByteArray info = versionNode(QStringLiteral("VS_VERSION_INFO"), 0, fixed, 52, {strings, variables});

    HANDLE update = BeginUpdateResourceW(path.c_str(), FALSE);
    if (!update) {
        return fail(error, cannot);
    }
    for (qsizetype i = 1; i < languages.size(); ++i) {
        UpdateResourceW(update, kVersionType, MAKEINTRESOURCEW(1), languages.at(i), nullptr, 0);
    }
    const bool ok = UpdateResourceW(update, kVersionType, MAKEINTRESOURCEW(1), languages.first(),
                                    const_cast<char *>(info.constData()), DWORD(info.size()));
    const bool written = EndUpdateResourceW(update, ok ? FALSE : TRUE) && ok;
    return written || fail(error, cannot);
}
#endif
bool writeJsonAtomic(const QString &path, const QByteArray &payload, QString *error)
{
    const QString dirPath = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dirPath)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法创建目录: %1").arg(QDir::toNativeSeparators(dirPath)));
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(QDir::toNativeSeparators(path)));
    }
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(QDir::toNativeSeparators(path)));
    }
    return file.commit() ||
           fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(QDir::toNativeSeparators(path)));
}

bool isValidNonEmptyRecipeObject(const QJsonObject &obj)
{
    if (obj.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
        return false;
    }
    const QJsonValue itemsVal = obj.value(QStringLiteral("items"));
    if (!itemsVal.isArray()) {
        return false;
    }
    const QJsonArray items = itemsVal.toArray();
    if (items.isEmpty()) {
        return false;
    }
    for (const QJsonValue &entry : items) {
        if (!entry.isObject()) {
            return false;
        }
        const QJsonObject itemObj = entry.toObject();
        QString pointName = itemObj.value(QStringLiteral("pointName")).toString().trimmed();
        if (pointName.isEmpty()) {
            pointName = itemObj.value(QStringLiteral("point")).toString().trimmed();
        }
        if (pointName.isEmpty()) {
            return false;
        }
    }
    return true;
}

enum class RecipeSeedState { Invalid, Empty, NonEmpty };

RecipeSeedState classifyRecipesJson(const QByteArray &bytes)
{
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseErr);
    if (parseErr.error != QJsonParseError::NoError) {
        return RecipeSeedState::Invalid;
    }
    if (doc.isArray()) {
        const QJsonArray arr = doc.array();
        if (arr.isEmpty()) {
            return RecipeSeedState::Empty;
        }
        for (const QJsonValue &entry : arr) {
            if (!entry.isObject() || !isValidNonEmptyRecipeObject(entry.toObject())) {
                return RecipeSeedState::Invalid;
            }
        }
        return RecipeSeedState::NonEmpty;
    }
    if (!doc.isObject()) {
        return RecipeSeedState::Invalid;
    }
    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("recipes"))) {
        const QJsonValue recipesVal = root.value(QStringLiteral("recipes"));
        if (!recipesVal.isArray()) {
            return RecipeSeedState::Invalid;
        }
        const QJsonArray arr = recipesVal.toArray();
        if (arr.isEmpty()) {
            return RecipeSeedState::Empty;
        }
        for (const QJsonValue &entry : arr) {
            if (!entry.isObject() || !isValidNonEmptyRecipeObject(entry.toObject())) {
                return RecipeSeedState::Invalid;
            }
        }
        return RecipeSeedState::NonEmpty;
    }
    if (root.contains(QStringLiteral("recipe")) && root.value(QStringLiteral("recipe")).isObject()) {
        return isValidNonEmptyRecipeObject(root.value(QStringLiteral("recipe")).toObject())
                   ? RecipeSeedState::NonEmpty
                   : RecipeSeedState::Invalid;
    }
    return isValidNonEmptyRecipeObject(root) ? RecipeSeedState::NonEmpty : RecipeSeedState::Invalid;
}

#ifdef Q_OS_MACOS
bool isMachOBinary(const QString &filePath)
{
    const QFileInfo fi(filePath);
    if (!fi.isFile() || fi.isSymLink() || fi.size() < 4) {
        return false;
    }
    // Java .class files share 0xCAFEBABE with Mach-O universal fat binaries.
    if (fi.fileName().endsWith(QLatin1String(".class"), Qt::CaseInsensitive)) {
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray head = file.read(4);
    if (head.size() < 4) {
        return false;
    }
    const quint32 magic = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(head.constData()));
    return magic == 0xFEEDFACEu || magic == 0xFEEDFACFu || magic == 0xCEFAEDFEu || magic == 0xCFFAEDFEu ||
           magic == 0xCAFEBABEu || magic == 0xBEBAFECAu;
}

bool signMachOPluginBinaries(const QString &codesign, const QString &pluginsRoot, QString *error)
{
    if (!QFileInfo(pluginsRoot).isDir()) {
        return true;
    }
    QStringList binaries;
    QDirIterator it(pluginsRoot, QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString candidate = it.next();
        const QFileInfo fi = it.fileInfo();
        if (fi.isSymLink()) {
            continue;
        }
        // Never re-sign vendor-signed PCBUSB binaries.
        if (fi.fileName().contains(QStringLiteral("PCBUSB"), Qt::CaseInsensitive)) {
            continue;
        }
        if (isMachOBinary(candidate)) {
            binaries.append(candidate);
        }
    }
    // Inner-to-outer: deepest path first; shared libraries before executables at the same depth.
    std::sort(binaries.begin(), binaries.end(), [](const QString &a, const QString &b) {
        const qsizetype depthA = a.count(QLatin1Char('/'));
        const qsizetype depthB = b.count(QLatin1Char('/'));
        if (depthA != depthB) {
            return depthA > depthB;
        }
        const bool libA = a.endsWith(QLatin1String(".dylib"), Qt::CaseInsensitive) ||
                          a.endsWith(QLatin1String(".so"), Qt::CaseInsensitive);
        const bool libB = b.endsWith(QLatin1String(".dylib"), Qt::CaseInsensitive) ||
                          b.endsWith(QLatin1String(".so"), Qt::CaseInsensitive);
        if (libA != libB) {
            return libA;
        }
        return a < b;
    });

    for (const QString &binary : std::as_const(binaries)) {
        QProcess sign;
        sign.setProcessChannelMode(QProcess::MergedChannels);
        sign.start(codesign, {QStringLiteral("--force"), QStringLiteral("--sign"), QStringLiteral("-"), binary});
        if (!sign.waitForFinished(60000) || sign.exitStatus() != QProcess::NormalExit || sign.exitCode() != 0) {
            const QString detail = QString::fromLocal8Bit(sign.readAll()).trimmed();
            return fail(error, detail.isEmpty()
                                   ? QCoreApplication::translate("fhmi", "为协议插件二进制签名失败: %1")
                                         .arg(QFileInfo(binary).fileName())
                                   : QCoreApplication::translate("fhmi", "为协议插件二进制签名失败 (%1): %2")
                                         .arg(QFileInfo(binary).fileName(), detail));
        }
    }
    return true;
}
#endif

bool bundleDeploymentAndSeeds(const Project &project, const QString &stagedResources, QString *error,
                              const QByteArray &expectedPublicKey = {})
{
    const RuntimePolicy policy = RuntimePolicy::fromJson(project.runtimePolicy);
    const QString deploymentId = ExportService::resolveDeploymentId(project);

    const QJsonObject deploymentDefaults{
        {QStringLiteral("deploymentId"), deploymentId},
        {QStringLiteral("persistLocalEndpoints"), policy.deployment.persistLocalEndpoints},
        {QStringLiteral("autoStartDataRecorder"), policy.deployment.autoStartDataRecorder},
        {QStringLiteral("autoArmFaultRecorder"), policy.deployment.autoArmFaultRecorder},
    };
    QJsonObject manifest{
        {QStringLiteral("version"), 1},
        {QStringLiteral("deploymentId"), deploymentId},
        {QStringLiteral("appName"), project.appName},
        {QStringLiteral("deployment"), deploymentDefaults},
    };
    if (!expectedPublicKey.isEmpty()) {
        manifest.insert(QStringLiteral("expectedPublicKey"), QString::fromLatin1(expectedPublicKey.toBase64()));
    }
    if (!writeJsonAtomic(QDir(stagedResources).filePath(QStringLiteral("deployment.json")),
                         QJsonDocument(manifest).toJson(QJsonDocument::Indented), error)) {
        return false;
    }

    const QDir defaultsDir(QDir(stagedResources).filePath(QStringLiteral("defaults")));
    const QString explicitDeploymentId = policy.deployment.deploymentId.trimmed();
    const QString trimmedPath = project.filePath.trimmed();
    const QString canonicalPath =
        trimmedPath.isEmpty() ? QString() : QFileInfo(trimmedPath).canonicalFilePath();
    const QString simKey = EndpointOverrides::storageIdentityKey(project);

    // 1. Seed defaults/recipes.json from <projectBase>/<stem>.recipes.json or Studio's local RecipeManager store.
    QStringList recipeCandidates;
    if (!trimmedPath.isEmpty()) {
        const QFileInfo pf(trimmedPath);
        recipeCandidates.append(pf.dir().filePath(pf.completeBaseName() + QStringLiteral(".recipes.json")));
    }
    {
        QString localBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (localBase.isEmpty()) {
            localBase = QDir::tempPath() + QStringLiteral("/FluentHMIStudio");
        }
        const auto appendRecipeStoreCandidate = [&](const QString &keySeed) {
            const QString trimmedSeed = keySeed.trimmed();
            if (trimmedSeed.isEmpty()) {
                return;
            }
            const QString hashDir = QString::fromLatin1(
                QCryptographicHash::hash(trimmedSeed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
            const QString path =
                QDir(localBase).filePath(QStringLiteral("recipes/") + hashDir + QStringLiteral("/recipes.json"));
            if (!recipeCandidates.contains(path)) {
                recipeCandidates.append(path);
            }
        };
        const QString primaryRecipeSeed =
            !simKey.isEmpty() ? simKey : (!trimmedPath.isEmpty() ? trimmedPath : project.appName);
        for (const QString &seed :
             {primaryRecipeSeed, explicitDeploymentId, canonicalPath, trimmedPath,
              trimmedPath.isEmpty() ? project.appName : QString()}) {
            appendRecipeStoreCandidate(seed);
        }
    }
    for (const QString &candidate : std::as_const(recipeCandidates)) {
        QFile f(candidate);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray bytes = f.readAll();
        const RecipeSeedState state = classifyRecipesJson(bytes);
        if (state == RecipeSeedState::NonEmpty) {
            if (!writeJsonAtomic(defaultsDir.filePath(QStringLiteral("recipes.json")), bytes, error)) {
                return false;
            }
            break;
        }
        if (state == RecipeSeedState::Empty) {
            // An explicitly empty higher-priority recipe store overrides older fallback stores.
            break;
        }
    }

    // 2. Seed defaults/recorder.json & defaults/fault-recorder.json from Studio QSettings (outputDir sanitized!).
    QStringList settingsSeeds;
    const auto appendSettingsSeed = [&](const QString &seed) {
        const QString trimmedSeed = seed.trimmed();
        if (!trimmedSeed.isEmpty() && !settingsSeeds.contains(trimmedSeed)) {
            settingsSeeds.append(trimmedSeed);
        }
    };
    const QString primarySettingsSeed = !simKey.isEmpty() ? simKey : trimmedPath;
    for (const QString &seed : {primarySettingsSeed, explicitDeploymentId, canonicalPath, trimmedPath}) {
        appendSettingsSeed(seed);
    }
    if (!settingsSeeds.isEmpty()) {
        QSettings settings;
        const auto seedRecorderFromSettings = [&](const QString &prefix, const QString &fileName) -> bool {
            for (const QString &seed : std::as_const(settingsSeeds)) {
                const QByteArray digest = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex();
                const QString raw = settings.value(prefix + QString::fromLatin1(digest)).toString();
                if (raw.isEmpty()) {
                    continue;
                }
                const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
                if (!doc.isObject()) {
                    continue;
                }
                QJsonObject obj = doc.object();
                // Always strip developer's local outputDir so target machines use their own AppLocalDataLocation.
                obj.insert(QStringLiteral("outputDir"), QString());
                return writeJsonAtomic(defaultsDir.filePath(fileName),
                                       QJsonDocument(obj).toJson(QJsonDocument::Indented), error);
            }
            return true;
        };

        if (!seedRecorderFromSettings(QStringLiteral("dataRecorder/"), QStringLiteral("recorder.json"))) {
            return false;
        }
        if (!seedRecorderFromSettings(QStringLiteral("faultRecorder/"), QStringLiteral("fault-recorder.json"))) {
            return false;
        }
    }

    return true;
}

} // namespace

ExportService::SealExportConfig::SealExportConfig(const SealExportConfig &other)
    : enabled(other.enabled), protection(other.protection), publisher(other.publisher),
      passphrase(other.passphrase.isEmpty() ? QString()
                                            : QString(other.passphrase.constData(), other.passphrase.size())),
      signingSecretKey(other.signingSecretKey.isEmpty()
                           ? QByteArray()
                           : QByteArray(other.signingSecretKey.constData(), other.signingSecretKey.size())),
      kdfBlocks(other.kdfBlocks), kdfIterations(other.kdfIterations)
{
}

ExportService::SealExportConfig &ExportService::SealExportConfig::operator=(const SealExportConfig &other)
{
    if (this != &other) {
        wipeSecrets();
        enabled = other.enabled;
        protection = other.protection;
        publisher = other.publisher;
        passphrase = other.passphrase.isEmpty() ? QString()
                                                : QString(other.passphrase.constData(), other.passphrase.size());
        signingSecretKey = other.signingSecretKey.isEmpty()
                               ? QByteArray()
                               : QByteArray(other.signingSecretKey.constData(), other.signingSecretKey.size());
        kdfBlocks = other.kdfBlocks;
        kdfIterations = other.kdfIterations;
    }
    return *this;
}

ExportService::SealExportConfig::SealExportConfig(SealExportConfig &&other) noexcept
    : enabled(other.enabled), protection(other.protection), publisher(std::move(other.publisher)),
      passphrase(std::move(other.passphrase)), signingSecretKey(std::move(other.signingSecretKey)),
      kdfBlocks(other.kdfBlocks), kdfIterations(other.kdfIterations)
{
    other.enabled = false;
    other.passphrase.clear();
    other.signingSecretKey.clear();
}

ExportService::SealExportConfig &ExportService::SealExportConfig::operator=(SealExportConfig &&other) noexcept
{
    if (this != &other) {
        wipeSecrets();
        enabled = other.enabled;
        protection = other.protection;
        publisher = std::move(other.publisher);
        passphrase = std::move(other.passphrase);
        signingSecretKey = std::move(other.signingSecretKey);
        kdfBlocks = other.kdfBlocks;
        kdfIterations = other.kdfIterations;
        other.enabled = false;
        other.passphrase.clear();
        other.signingSecretKey.clear();
    }
    return *this;
}

ExportService::SealExportConfig::~SealExportConfig()
{
    wipeSecrets();
}

void ExportService::SealExportConfig::wipeSecrets()
{
    wipeByteArray(signingSecretKey);
    wipeString(passphrase);
}

QString ExportService::resolveDeploymentId(const Project &project)
{
    const RuntimePolicy policy = RuntimePolicy::fromJson(project.runtimePolicy);
    if (const QString explicitId = policy.deployment.deploymentId.trimmed(); !explicitId.isEmpty()) {
        return explicitId;
    }
    if (const QString logicId = project.logic.value(QStringLiteral("id")).toString().trimmed(); !logicId.isEmpty()) {
        return logicId;
    }
    const QString canonicalPath =
        project.filePath.isEmpty() ? QString() : QFileInfo(project.filePath).canonicalFilePath();
    const QString pathSeed = !canonicalPath.isEmpty() ? canonicalPath : project.filePath.trimmed();
    const QString nameSeed =
        project.appName.trimmed().isEmpty() ? QStringLiteral("FluentHMI App") : project.appName.trimmed();
    const QString seed = !pathSeed.isEmpty() ? (pathSeed + QLatin1Char('\n') + nameSeed) : nameSeed;
    return QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}

QString ExportService::safeName(const QString &appName)
{
    QString name = appName.trimmed();
    static const QString forbidden = QStringLiteral("\\/:*?\"<>|");
    for (QChar &c : name) {
        if (forbidden.contains(c) || c.unicode() < 32) {
            c = QLatin1Char('_');
        }
    }
    while (name.endsWith(QLatin1Char('.'))) {
        name.chop(1);
    }
    return name.isEmpty() ? QStringLiteral("FluentHMI App") : name;
}

QString ExportService::runtimePath()
{
    const QDir appDir(QCoreApplication::applicationDirPath());
    QStringList candidates;
#ifdef Q_OS_MACOS
    // Packaged: FluentHMI Studio.app/Contents/Helpers/FluentHMIRuntime.app
    candidates << appDir.absoluteFilePath(QStringLiteral("../Helpers/FluentHMIRuntime.app"));
    // Build tree: both bundles side by side.
    candidates << appDir.absoluteFilePath(QStringLiteral("../../../FluentHMIRuntime.app"));
#ifdef FHMI_RUNTIME_BUILD_PATH
    candidates << QDir(QStringLiteral(FHMI_RUNTIME_BUILD_PATH)).absoluteFilePath(QStringLiteral("../../.."));
#endif
#else
#ifdef Q_OS_WIN
    const QString exe = QStringLiteral("FluentHMIRuntime.exe");
#else
    const QString exe = QStringLiteral("FluentHMIRuntime");
#endif
    // Packaged: beside the studio, sharing its Qt libraries.
    candidates << appDir.absoluteFilePath(exe);
#ifdef FHMI_RUNTIME_BUILD_PATH
    candidates << QStringLiteral(FHMI_RUNTIME_BUILD_PATH);
#endif
#endif
    for (const QString &candidate : std::as_const(candidates)) {
        const QString clean = QDir::cleanPath(candidate);
        if (QFileInfo::exists(clean)) {
            return clean;
        }
    }
    return QString();
}

ExportService::Appearance ExportService::currentAppearance()
{
    const auto *config = FluentQt::FluentConfig::instance();
    return {config->themeMode(), config->themeColor(), config->localeName()};
}

QString ExportService::targetPath(const Project &project, const QString &outputDir)
{
    const QString name = safeName(project.appName);
#ifdef Q_OS_MACOS
    return QDir(outputDir).filePath(name + QStringLiteral(".app"));
#elif defined(Q_OS_LINUX)
    return QDir(outputDir).filePath(name + QStringLiteral(".tar.gz"));
#else
    return QDir(outputDir).filePath(name);
#endif
}

QString ExportService::exportApplication(const Project &project, const QString &outputDir, QString *error,
                                         bool overwrite, const std::optional<Appearance> &appearance,
                                         const std::optional<SealExportConfig> &sealConfig)
{
    if (sealConfig && sealConfig->enabled &&
        sealConfig->protection == SealedProject::Protection::PassphraseAead && sealConfig->passphrase.isEmpty()) {
        fail(error, QCoreApplication::translate("fhmi", "口令加密签封模式必须提供解锁口令"));
        return QString();
    }
    const QString runtime = runtimePath();
    if (runtime.isEmpty()) {
        fail(error, QCoreApplication::translate("fhmi", "找不到 FluentHMI Runtime，请确认它与 Studio 一同安装"));
        return QString();
    }
    // Collect and validate every .fhmipack referenced by extension pack widgets into a local snapshot
    // using read-only filesystem lookup + stateless byte validation (zero global registry mutation, zero TOCTOU).
    QSet<QString> requiredPackSet;
    QSet<QString> requiredWidgetTypes;
    visitWidgets(project.widgets, [&requiredPackSet, &requiredWidgetTypes](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        if (isExtensionPackWidgetType(type)) {
            requiredWidgetTypes.insert(type);
            const QString packId = packIdFromWidgetType(type);
            if (!packId.isEmpty()) {
                requiredPackSet.insert(packId);
            }
        }
        return true;
    });
    QStringList requiredPackIds(requiredPackSet.cbegin(), requiredPackSet.cend());
    requiredPackIds.sort();
    QHash<QString, QByteArray> requiredPackPayloads;
    QHash<QString, WidgetPackInfo> requiredPackInfos;
    if (!requiredPackSet.isEmpty()) {
        const auto &registry = SvgWidgetPackRegistry::instance();
        const auto tryReadPackFile = [&](const QString &filePath, const QString &tier, const QString &expectedPackId) {
            const QFileInfo fi(filePath);
            if (filePath.isEmpty() || !fi.isFile() || !fi.isReadable() ||
                fi.size() > SvgWidgetPackRegistry::MaxPackFileBytes) {
                return;
            }
            QFile f(filePath);
            if (!f.open(QIODevice::ReadOnly)) {
                return;
            }
            const QByteArray raw = f.read(SvgWidgetPackRegistry::MaxPackFileBytes + 1);
            f.close();
            WidgetPackInfo info;
            QString parseErr;
            if (!SvgWidgetPackRegistry::validatePackBytes(raw, fi.absoluteFilePath(), tier, &info, &parseErr)) {
                return;
            }
            if (!requiredPackSet.contains(info.packId)) {
                return;
            }
            if (!expectedPackId.isEmpty() && info.packId != expectedPackId) {
                return;
            }
            requiredPackPayloads.insert(info.packId, raw);
            requiredPackInfos.insert(info.packId, std::move(info));
        };
        const auto scanPackDir = [&](const QString &dirPath, const QString &tier) {
            if (dirPath.isEmpty()) {
                return;
            }
            const QDir dir(dirPath);
            if (!dir.exists()) {
                return;
            }
            const QFileInfoList entries =
                dir.entryInfoList({QStringLiteral("*.fhmipack")}, QDir::Files | QDir::Readable, QDir::Name);
            for (const QFileInfo &entry : entries) {
                tryReadPackFile(entry.absoluteFilePath(), tier, {});
            }
        };

        // Precedence matches SvgWidgetPackRegistry::syncEffectivePacks(): user < bundled < project < explicit("file").
        scanPackDir(registry.userPackDir(), QStringLiteral("user"));
        for (const QString &bundledDir : registry.bundledPackDirs()) {
            scanPackDir(bundledDir, QStringLiteral("bundled"));
        }
        if (!project.filePath.trimmed().isEmpty()) {
            scanPackDir(registry.projectPackDir(project.filePath), QStringLiteral("project"));
        } else if (QDir(project.assetBaseDir()).exists(QStringLiteral("widget-packs"))) {
            scanPackDir(registry.projectPackDir(project.assetBaseDir()), QStringLiteral("project"));
        }
        for (const QString &packId : std::as_const(requiredPackIds)) {
            const auto packInfo = registry.findPack(packId);
            if (packInfo && !packInfo->filePath.isEmpty() &&
                (packInfo->sourceTier == QLatin1String("file") || !requiredPackPayloads.contains(packId))) {
                tryReadPackFile(packInfo->filePath, packInfo->sourceTier, packId);
            }
        }

        for (const QString &packId : std::as_const(requiredPackIds)) {
            if (!requiredPackPayloads.contains(packId)) {
                fail(error, QCoreApplication::translate("fhmi", "缺少控件扩展包 %1，无法导出应用，请先导入对应的 .fhmipack 文件")
                                .arg(packId));
                return QString();
            }
        }
        for (const QString &widgetType : std::as_const(requiredWidgetTypes)) {
            const QString packId = packIdFromWidgetType(widgetType);
            if (!requiredPackInfos.value(packId).widgetTypes.contains(widgetType)) {
                fail(error, QCoreApplication::translate("fhmi", "缺少控件扩展包 %1 中的控件 %2，无法导出应用")
                                .arg(packId, widgetType));
                return QString();
            }
        }
    }

    // Collect and validate every .fhmiplugin directory referenced by PluginConfigCard widgets,
    // ParseMode::Plugin bindings/curves/points, and pluginCommand properties (read-only snapshot,
    // zero global registry mutation on worker thread).
    QSet<QString> requiredPluginSet;
    const auto collectPluginId = [&requiredPluginSet](const QString &raw) {
        const QString trimmed = raw.trimmed();
        if (!trimmed.isEmpty()) {
            requiredPluginSet.insert(trimmed);
        }
    };
    visitWidgets(project.widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const QJsonObject props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("PluginConfigCard")) {
            collectPluginId(props.value(QStringLiteral("pluginId")).toString());
        }
        const QJsonObject binding = widget.value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin) {
            collectPluginId(binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
        }
        if (props.value(QStringLiteral("commandMode")).toString() == ParseMode::Plugin) {
            collectPluginId(
                props.value(QStringLiteral("pluginCommand")).toObject().value(QStringLiteral("pluginId")).toString());
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin) {
                    collectPluginId(
                        curve.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
                }
            }
        }
        return true;
    });
    for (const QJsonValue &entry : project.logic.value(QStringLiteral("points")).toArray()) {
        const QJsonObject binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin) {
            collectPluginId(binding.value(QStringLiteral("plugin")).toObject().value(QStringLiteral("pluginId")).toString());
        }
    }
    QStringList requiredPluginIds(requiredPluginSet.cbegin(), requiredPluginSet.cend());
    requiredPluginIds.sort();
    QHash<QString, SidecarPluginInfo> requiredPluginInfos;
    if (!requiredPluginSet.isEmpty()) {
        const auto &pluginRegistry = SidecarPluginRegistry::instance();
        const auto scanPluginDir = [&](const QString &dirPath, const QString &tier) {
            if (dirPath.isEmpty()) {
                return;
            }
            const QDir dir(dirPath);
            if (!dir.exists()) {
                return;
            }
            const QFileInfoList entries =
                dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
            for (const QFileInfo &entry : entries) {
                if (!QFileInfo::exists(QDir(entry.absoluteFilePath()).filePath(QStringLiteral("plugin.json")))) {
                    continue;
                }
                SidecarPluginInfo info;
                if (SidecarPluginRegistry::validatePluginDir(entry.absoluteFilePath(), tier, &info, nullptr) &&
                    requiredPluginSet.contains(info.pluginId)) {
                    requiredPluginInfos.insert(info.pluginId, std::move(info));
                }
            }
        };

        // Precedence: user < bundled < project (so project-local plugins override bundled/user).
        scanPluginDir(pluginRegistry.userPluginDir(), QStringLiteral("user"));
        for (const QString &bundledDir : pluginRegistry.bundledPluginDirs()) {
            scanPluginDir(bundledDir, QStringLiteral("bundled"));
        }
        QString projectPluginAnchor = project.filePath.trimmed();
        if (projectPluginAnchor.isEmpty()) {
            const QString assetBase = project.assetBaseDir();
            const QFileInfo assetPluginsFi(QDir(assetBase).filePath(QStringLiteral("plugins")));
            if (assetPluginsFi.exists() || isSymLinkOrJunction(assetPluginsFi)) {
                projectPluginAnchor = assetBase;
            }
        }
        if (!projectPluginAnchor.isEmpty()) {
            const QString projectPluginsDir = pluginRegistry.projectPluginDir(projectPluginAnchor);
            if (isSymLinkOrJunction(QFileInfo(projectPluginsDir))) {
                fail(error, QCoreApplication::translate("fhmi", "导出失败：工程协议插件目录不允许为符号链接: %1")
                                .arg(QDir::toNativeSeparators(projectPluginsDir)));
                return QString();
            }
            scanPluginDir(projectPluginsDir, QStringLiteral("project"));
            for (const QString &pluginId : std::as_const(requiredPluginIds)) {
                const QString candidate = QDir(projectPluginsDir).filePath(pluginId + QStringLiteral(".fhmiplugin"));
                const QFileInfo candidateFi(candidate);
                if (candidateFi.exists() || isSymLinkOrJunction(candidateFi)) {
                    SidecarPluginInfo projInfo;
                    QString valErr;
                    if (isSymLinkOrJunction(candidateFi) ||
                        !SidecarPluginRegistry::validatePluginDir(candidate, QStringLiteral("project"), &projInfo,
                                                                  &valErr) ||
                        projInfo.pluginId != pluginId) {
                        fail(error, QCoreApplication::translate("fhmi", "导出失败：工程内协议插件 %1 校验失败：%2")
                                        .arg(pluginId, valErr.isEmpty()
                                                           ? QCoreApplication::translate("fhmi", "目录无效或包含符号链接")
                                                           : valErr));
                        return QString();
                    }
                    requiredPluginInfos.insert(pluginId, std::move(projInfo));
                }
            }
        }
        for (const QString &pluginId : std::as_const(requiredPluginIds)) {
            if (requiredPluginInfos.contains(pluginId)) {
                continue;
            }
            const auto found = pluginRegistry.findPlugin(pluginId);
            if (found && !found->pluginDir.isEmpty()) {
                if (found->sourceTier == QLatin1String("project") && !projectPluginAnchor.isEmpty()) {
                    continue;
                }
                SidecarPluginInfo validatedInfo;
                if (SidecarPluginRegistry::validatePluginDir(found->pluginDir, found->sourceTier, &validatedInfo,
                                                             nullptr) &&
                    validatedInfo.pluginId == pluginId) {
                    requiredPluginInfos.insert(pluginId, std::move(validatedInfo));
                }
            }
        }

        // Fail Closed Gate: refuse export if ANY required plugin is missing or invalid.
        for (const QString &pluginId : std::as_const(requiredPluginIds)) {
            if (!requiredPluginInfos.contains(pluginId)) {
                fail(error,
                     QCoreApplication::translate("fhmi", "导出失败：缺少工程所需的协议插件 %1，请先在「协议插件管理」中安装")
                         .arg(pluginId));
                return QString();
            }
        }
    }
    // Validate the project schema, icon, and every referenced asset before copying the runtime.
    Project validated;
    if (!Project::fromJson(project.toJson(), &validated, error)) {
        return QString();
    }
    const QString name = safeName(project.appName);
    QJsonArray widgets = project.widgets;
    // Read before anything is copied: a set icon that cannot be read fails the export, as images do.
    const QString iconSource = project.iconPath();
    const QImage icon = iconSource.isEmpty() ? QImage() : largestImage(iconSource);
    if (!iconSource.isEmpty() && icon.isNull()) {
        fail(error,
             QCoreApplication::translate("fhmi", "图标不存在或不可读: %1").arg(QDir::toNativeSeparators(iconSource)));
        return QString();
    }
    if (!validateAssets(widgets, QDir(project.assetBaseDir()), error)) {
        return QString();
    }

    const QString target = targetPath(project, outputDir);
#ifdef Q_OS_MACOS
    const QString resources = QDir(target).filePath(QStringLiteral("Contents/Resources"));
#else
    const QString resources = target;
#endif
    if (!overwrite && QFileInfo::exists(target)) {
        fail(error, QCoreApplication::translate("fhmi", "目标已存在: %1").arg(QDir::toNativeSeparators(target)));
        return QString();
    }
    const Appearance resolvedAppearance = appearance ? *appearance : currentAppearance();

    // Stage beside the target, so a failure never leaves a half-built application.
    const QString staging = target + QStringLiteral(".partial");
    QDir(staging).removeRecursively();
    const auto abort = [&staging](const QString &) {
        QDir(staging).removeRecursively();
        return QString();
    };
    (void)abort;

#ifdef Q_OS_MACOS
    if (!copyTree(runtime, staging, error) || !bundlePcanDriver(runtime, staging, projectUsesCanCard(widgets), error)) {
        return abort(QString());
    }
    const QString stagedResources = QDir(staging).filePath(QStringLiteral("Contents/Resources"));
    const QString icnsName = QStringLiteral("AppIcon.icns");
    if (!rebrandInfoPlist(QDir(staging).filePath(QStringLiteral("Contents/Info.plist")), project.appName,
                          icon.isNull() ? QString() : icnsName, error)) {
        return abort(QString());
    }
    if (!icon.isNull()) {
        if (!writeIcns(icon, QDir(stagedResources).filePath(icnsName), error)) {
            return abort(QString());
        }
        // The runtime's own icon, which the bundle no longer names.
        QFile::remove(QDir(stagedResources).filePath(QStringLiteral("app_icon.icns")));
    }
#else
#ifdef Q_OS_LINUX
    // The folder the archive holds, made inside the staging folder, which also takes the archive until it is done.
    const QString appDir = QDir(staging).filePath(name);
#else
    const QString appDir = staging;
#endif
    // A packaged runtime shares its folder, and Qt, with the studio; runtime-files.txt beside
    // it names the files that are the runtime's. A build tree holds everything else too, so
    // there only the executable is taken. Any other folder is the runtime's own; take all of it.
    const QFileInfo runtimeInfo(runtime);
    // Multi-config generators put the executable one level below the cache (build/Release).
    const QDir runtimeDir(runtimeInfo.absolutePath());
    const bool buildTree = QFileInfo::exists(runtimeDir.filePath(QStringLiteral("CMakeCache.txt"))) ||
                           QFileInfo::exists(runtimeDir.filePath(QStringLiteral("../CMakeCache.txt")));
    QStringList files;
    QFile list(runtimeDir.filePath(QStringLiteral("runtime-files.txt")));
    if (list.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList lines = QString::fromUtf8(list.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            if (!line.trimmed().isEmpty()) {
                files << line.trimmed();
            }
        }
    } else if (buildTree) {
        files << runtimeInfo.fileName();
        // Third-party runtime dependencies are needed even for a build-tree export.
        files += runtimeDir.entryList({QStringLiteral("snap7.dll"),QStringLiteral("libsnap7.so*")},QDir::Files);
        if(QFileInfo::exists(runtimeDir.filePath(QStringLiteral("licenses"))))files << QStringLiteral("licenses");

    }
    if (files.isEmpty()) {
        if (!copyTree(runtimeDir.absolutePath(), appDir, error)) {
            return abort(QString());
        }
        // Drop the studio itself if it shares the folder.
        for (const QString &studio : {QStringLiteral("FluentHMIStudio"), QStringLiteral("FluentHMIStudio.exe")}) {
            QFile::remove(QDir(appDir).filePath(studio));
        }
    }
    for (const QString &file : std::as_const(files)) {
        const QString target = QDir(appDir).filePath(file);
        if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
            fail(error, QCoreApplication::translate("fhmi", "无法创建目录: %1")
                            .arg(QDir::toNativeSeparators(QFileInfo(target).absolutePath())));
            return abort(QString());
        }
        if (!copyTree(runtimeDir.filePath(file), target, error)) {
            return abort(QString());
        }
    }
    if (!bundleCanDrivers({runtimeDir, QDir(QCoreApplication::applicationDirPath())}, appDir, error)) {
        return abort(QString());
    }
    const QString stagedResources = appDir;
    const QString exe = QDir(appDir).filePath(runtimeInfo.fileName());
    const QString renamed = QDir(appDir).filePath(name + (runtimeInfo.suffix().isEmpty() ? QString() : QStringLiteral(".") + runtimeInfo.suffix()));
    if (exe != renamed && !QFile::rename(exe, renamed)) {
        fail(error, QCoreApplication::translate("fhmi", "无法重命名程序"));
        return abort(QString());
    }
#ifdef Q_OS_WIN
    if (!renameProgram(renamed, name, error)) {
        return abort(QString());
    }
    if (!icon.isNull()) {
        // An .ico goes in as it is, with all its sizes; anything else (or an .ico that is not one) as made here.
        QList<IconImage> images;
        QFile iconFile(iconSource);
        if (iconSource.endsWith(QLatin1String(".ico"), Qt::CaseInsensitive) && iconFile.open(QIODevice::ReadOnly)) {
            images = icoImages(iconFile.readAll());
        }
        if (images.isEmpty()) {
            images = iconImagesOf(icon);
        }
        if (images.isEmpty()) {
            fail(error, QCoreApplication::translate("fhmi", "无法生成应用图标"));
            return abort(QString());
        }
        if (!replaceProgramIcon(renamed, images, error)) {
            return abort(QString());
        }
    }
#endif
#ifdef Q_OS_LINUX
    // A program file carries no icon on Linux; this one is for a desktop entry, through which docks show one. The
    // project's icon, else the runner's own logo, which the studio's resources hold too (a test program without
    // them gets none).
    const QImage desktopIcon = icon.isNull() ? QImage(QStringLiteral(":/fluenthmi/logo.png")) : icon;
    if (!desktopIcon.isNull() &&
        !squared(desktopIcon, 256).save(QDir(appDir).filePath(name + QStringLiteral(".png")), "PNG")) {
        fail(error, QCoreApplication::translate("fhmi", "无法生成应用图标"));
        return abort(QString());
    }
#endif
#endif
    Q_UNUSED(resources);

    if (!QDir().mkpath(stagedResources)) {
        fail(error,
             QCoreApplication::translate("fhmi", "无法创建目录: %1").arg(QDir::toNativeSeparators(stagedResources)));
        return abort(QString());
    }
    QSet<QString> used;
    if (!bundleAssets(widgets, QDir(project.assetBaseDir()), QDir(QDir(stagedResources).filePath(QStringLiteral("assets"))),
                      used, error)) {
        return abort(QString());
    }
    Project exported = project;
    exported.widgets = widgets;
    // A copy beside the project, for the runtime's window icon.
    if (!icon.isNull()) {
        const QString copy = assetName(iconSource, used);
        const QDir assets(QDir(stagedResources).filePath(QStringLiteral("assets")));
        if (!assets.mkpath(QStringLiteral(".")) || !QFile::copy(iconSource, assets.filePath(copy))) {
            fail(error,
                 QCoreApplication::translate("fhmi", "无法复制图标: %1").arg(QDir::toNativeSeparators(iconSource)));
            return abort(QString());
        }
        exported.icon = QStringLiteral("assets/") + copy;
    }
    QByteArray usedPublicKey;
    if (sealConfig && sealConfig->enabled) {
        SealedProject::SealOptions sealOpts;
        sealOpts.protection = sealConfig->protection;
        sealOpts.publisher = sealConfig->publisher;
        sealOpts.passphrase = sealConfig->passphrase;
        sealOpts.signingSecretKey = sealConfig->signingSecretKey;
        sealOpts.embedRelativeAssets = false;
        sealOpts.kdfBlocks = sealConfig->kdfBlocks;
        sealOpts.kdfIterations = sealConfig->kdfIterations;
        // Guarantee zero plaintext project.uidp inside staged resources when exporting sealed.
        QFile::remove(QDir(stagedResources).filePath(QStringLiteral("project.uidp")));
        if (!SealedProject::sealProjectToFile(exported,
                                              QDir(stagedResources).filePath(QStringLiteral("project.uidpk")), sealOpts,
                                              error, &usedPublicKey)) {
            return abort(QString());
        }
    } else if (!exported.save(QDir(stagedResources).filePath(QStringLiteral("project.uidp")), error)) {
        return abort(QString());
    }
    for (const QString &packId : std::as_const(requiredPackIds)) {
        const QString destPath =
            QDir(stagedResources).filePath(QStringLiteral("widget-packs/") + packId + QStringLiteral(".fhmipack"));
        if (!writeJsonAtomic(destPath, requiredPackPayloads.value(packId), error)) {
            return abort(QString());
        }
    }
    for (const QString &pluginId : std::as_const(requiredPluginIds)) {
        const QString destPluginDir =
            QDir(stagedResources).filePath(QStringLiteral("plugins/") + pluginId + QStringLiteral(".fhmiplugin"));
        if (!copyValidatedPluginTree(requiredPluginInfos.value(pluginId).pluginDir, destPluginDir, error)) {
            return abort(QString());
        }
    }
    // The studio's theme mode and colour, as its preview shows them, and its language setting.
    if (!writeAppearance(stagedResources, resolvedAppearance.themeMode, resolvedAppearance.themeColor,
                         resolvedAppearance.localeName, error)) {
        return abort(QString());
    }
    if (!bundleDeploymentAndSeeds(exported, stagedResources, error, usedPublicKey)) {
        return abort(QString());
    }

#ifdef Q_OS_MACOS
    // Editing the bundle invalidates its signature; re-sign ad hoc inner-to-outer so it still launches.
    const QString codesign = QStandardPaths::findExecutable(QStringLiteral("codesign"));
    if (codesign.isEmpty()) {
        fail(error, QCoreApplication::translate("fhmi", "未找到 codesign，无法为导出的 macOS 应用签名"));
        return abort(QString());
    }
    if (!signMachOPluginBinaries(codesign, QDir(stagedResources).filePath(QStringLiteral("plugins")), error)) {
        return abort(QString());
    }
    {
        QProcess sign;
        sign.setProcessChannelMode(QProcess::MergedChannels);
        QStringList arguments{QStringLiteral("--force"), QStringLiteral("--sign"), QStringLiteral("-"), staging};
        // Leave the vendor signature on PCBUSB intact. Inner plugin Mach-O binaries were signed above.
        if (!QFileInfo::exists(QDir(staging).filePath(pcanBundlePath))) {
            arguments.prepend(QStringLiteral("--deep"));
        }
        sign.start(codesign, arguments);
        if (!sign.waitForFinished(60000) || sign.exitStatus() != QProcess::NormalExit || sign.exitCode() != 0) {
            const QString detail = QString::fromLocal8Bit(sign.readAll()).trimmed();
            fail(error, detail.isEmpty()
                            ? QCoreApplication::translate("fhmi", "为导出的 macOS 应用签名失败")
                            : QCoreApplication::translate("fhmi", "为导出的 macOS 应用签名失败: %1").arg(detail));
            return abort(QString());
        }
    }
#endif
#ifdef Q_OS_LINUX
    // Only the finished archive leaves the staging folder, so the target is never half written.
    const QString archive = QDir(staging).filePath(QFileInfo(target).fileName());
    if (!writeStartScript(appDir, QFileInfo(renamed).fileName(), error) || !packFolder(staging, name, archive, error)) {
        return abort(QString());
    }
    const QString commitSource = archive;
#else
    const QString commitSource = staging;
#endif
    QString backup;
    if (overwrite && QFileInfo::exists(target)) {
        backup = target + QStringLiteral(".old");
        for (int n = 1; QFileInfo::exists(backup); ++n) {
            backup = QStringLiteral("%1.old.%2").arg(target).arg(n);
        }
        if (!movePath(target, backup)) {
            fail(error, QCoreApplication::translate("fhmi", "无法覆盖已存在的目标: %1")
                            .arg(QDir::toNativeSeparators(target)));
            return abort(QString());
        }
    }
    if (!movePath(commitSource, target)) {
        if (!backup.isEmpty()) {
            movePath(backup, target);
        }
        fail(error, QCoreApplication::translate("fhmi", "无法写入 %1").arg(QDir::toNativeSeparators(target)));
        return abort(QString());
    }
    if (!backup.isEmpty()) {
        removePath(backup);
    }
#ifdef Q_OS_LINUX
    QDir(staging).removeRecursively();
#endif
    return target;
}

bool ExportService::exportSealedPackage(const Project &project, const QString &targetUidpkPath,
                                        const SealExportConfig &sealConfig, QString *error,
                                        QString *fingerprintOut)
{
    if (targetUidpkPath.trimmed().isEmpty()) {
        return fail(error, QCoreApplication::translate("fhmi", "未指定只读运行包输出路径"));
    }
    if (hasExternalExtensionDependencies(project)) {
        return fail(error, QCoreApplication::translate("fhmi", "当前工程依赖外部控件包或协议插件（.fhmipack / .fhmiplugin），请使用“导出独立应用程序（含 .uidpk 加密签封）”以完整打包依赖。"));
    }
    Project validated;
    if (!Project::fromJson(project.toJson(), &validated, error)) {
        return false;
    }
    SealedProject::SealOptions opts;
    opts.protection = sealConfig.protection;
    opts.publisher = sealConfig.publisher;
    opts.passphrase = sealConfig.passphrase;
    opts.signingSecretKey = sealConfig.signingSecretKey;
    opts.embedRelativeAssets = true;
    opts.kdfBlocks = sealConfig.kdfBlocks;
    opts.kdfIterations = sealConfig.kdfIterations;

    QByteArray usedPublicKey;
    if (!SealedProject::sealProjectToFile(project, targetUidpkPath, opts, error, &usedPublicKey)) {
        return false;
    }
    if (fingerprintOut) {
        *fingerprintOut = SealedProject::publicKeyFingerprint(usedPublicKey);
    }
    return true;
}

} // namespace fhmi
