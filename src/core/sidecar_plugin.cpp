#include "core/sidecar_plugin.h"

#include "core/binding.h"
#include "core/project.h"
#include "core/project_logic.h"
#include "core/widget_meta.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QLocale>
#include <QtCore/QMutexLocker>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fhmi {
namespace {

QString tr(const char *source) { return QCoreApplication::translate("fhmi", source); }

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool isStrictInt(const QJsonValue &value)
{
    if (!value.isDouble())
        return false;
    const double d = value.toDouble();
    return std::isfinite(d) && d == std::floor(d);
}

bool integerField(const QJsonObject &object, const char *key, int fallback, int lo, int hi, int *out)
{
    const auto value = object.value(QLatin1String(key));
    if (value.isUndefined() || value.isNull()) {
        *out = fallback;
        return true;
    }
    if (!isStrictInt(value) || value.toDouble() < lo || value.toDouble() > hi)
        return false;
    *out = value.toInt();
    return true;
}

bool isWindowsReservedDeviceName(QStringView segment)
{
    const QString lower = segment.toString().toLower();
    if (lower == QLatin1String("con") || lower == QLatin1String("prn") || lower == QLatin1String("aux") ||
        lower == QLatin1String("nul"))
        return true;
    if (lower.size() == 4 && (lower.startsWith(QLatin1String("com")) || lower.startsWith(QLatin1String("lpt")))) {
        const QChar digit = lower.at(3);
        return digit >= QLatin1Char('1') && digit <= QLatin1Char('9');
    }
    return false;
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

bool isPathStrictlyInside(const QString &canonicalRoot, const QString &candidateCanonical)
{
    if (canonicalRoot.isEmpty() || candidateCanonical.isEmpty())
        return false;
    if (candidateCanonical.compare(canonicalRoot, kFsCase) == 0)
        return true;
    const QString prefix = canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    return candidateCanonical.startsWith(prefix, kFsCase);
}

bool isStrictChildPath(const QString &canonicalRoot, const QString &candidateCanonical)
{
    if (canonicalRoot.isEmpty() || candidateCanonical.isEmpty() ||
        candidateCanonical.compare(canonicalRoot, kFsCase) == 0)
        return false;
    const QString prefix = canonicalRoot.endsWith(QLatin1Char('/')) ? canonicalRoot : (canonicalRoot + QLatin1Char('/'));
    return candidateCanonical.startsWith(prefix, kFsCase);
}

bool validateRelativeEntryPath(const QString &rawPath, QString *error)
{
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty())
        return fail(error, tr("插件入口命令路径不能为空"));
    if (trimmed.size() > SidecarPluginRegistry::MaxFieldLength)
        return fail(error, tr("插件入口命令路径过长"));
    for (QChar ch : trimmed) {
        if (ch.unicode() < 0x20 || ch.unicode() == 0x7F)
            return fail(error, tr("插件入口命令路径包含非法控制字符"));
    }
    if (trimmed.startsWith(QLatin1Char('/')) || trimmed.startsWith(QLatin1Char('\\')) ||
        QDir::isAbsolutePath(trimmed))
        return fail(error, tr("插件入口命令必须是相对路径：%1").arg(trimmed));
    if (trimmed.contains(QLatin1Char(':')))
        return fail(error, tr("插件入口命令不允许包含冒号 ':'：%1").arg(trimmed));
    if (trimmed.startsWith(QLatin1String("//")) || trimmed.startsWith(QLatin1String("\\\\")))
        return fail(error, tr("插件入口命令不允许使用 UNC 路径：%1").arg(trimmed));

    const QString normalized = QString(trimmed).replace(QLatin1Char('\\'), QLatin1Char('/'));
    const QStringList segments = normalized.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    if (segments.isEmpty())
        return fail(error, tr("插件入口命令路径无效：%1").arg(trimmed));
    for (const QString &seg : segments) {
        if (seg.isEmpty() || seg == QLatin1String("..") || seg == QLatin1String("."))
            return fail(error, tr("插件入口命令不允许包含相对跳转段或空路径段：%1").arg(trimmed));
        if (seg.endsWith(QLatin1Char('.')) || seg.endsWith(QLatin1Char(' ')))
            return fail(error, tr("插件入口命令路径段不能以句点或空格结尾：%1").arg(trimmed));
        const qsizetype dot = seg.indexOf(QLatin1Char('.'));
        const QStringView stem = dot < 0 ? QStringView(seg) : QStringView(seg).left(dot);
        if (isWindowsReservedDeviceName(stem))
            return fail(error, tr("插件入口命令不允许使用保留设备名：%1").arg(trimmed));
    }
    return true;
}

QString currentPlatformKey()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

QString normalizedFilesystemPath(const QString &path)
{
    const QString cleaned = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (cleaned.isEmpty())
        return {};
    const QFileInfo fi(cleaned);
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty())
        return canon;
    const QString parentCanon = QFileInfo(fi.absolutePath()).canonicalFilePath();
    if (!parentCanon.isEmpty())
        return QDir::cleanPath(QDir(parentCanon).filePath(fi.fileName()));
    return cleaned;
}

bool isSameFilesystemPath(const QString &a, const QString &b)
{
    const QString na = normalizedFilesystemPath(a);
    const QString nb = normalizedFilesystemPath(b);
    return !na.isEmpty() && na.compare(nb, kFsCase) == 0;
}

bool copyDirectorySafe(const QString &srcCanonical, const QString &dstDir, QString *error)
{
    QDir dst(dstDir);
    if (!dst.exists() && !dst.mkpath(QStringLiteral(".")))
        return fail(error, tr("无法创建插件目录：%1").arg(QDir::toNativeSeparators(dstDir)));

    QDirIterator it(srcCanonical, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (isSymLinkOrJunction(fi))
            return fail(error, tr("协议插件目录不允许包含符号链接：%1").arg(fi.fileName()));
        if (!fi.isDir() && !fi.isFile())
            return fail(error, tr("协议插件目录不允许包含特殊系统文件：%1").arg(fi.fileName()));
        const QString canonical = fi.canonicalFilePath();
        if (!isPathStrictlyInside(srcCanonical, canonical))
            return fail(error, tr("协议插件文件路径越界：%1").arg(fi.fileName()));
        const QString rel = QDir(srcCanonical).relativeFilePath(canonical);
        const QString targetPath = dst.filePath(rel);
        if (fi.isDir()) {
            if (!QDir().mkpath(targetPath))
                return fail(error, tr("无法创建插件子目录：%1").arg(rel));
        } else if (fi.isFile()) {
            const QString parent = QFileInfo(targetPath).absolutePath();
            if (!QDir().mkpath(parent))
                return fail(error, tr("无法创建插件子目录：%1").arg(rel));
            if (QFile::exists(targetPath))
                QFile::remove(targetPath);
            if (!QFile::copy(canonical, targetPath))
                return fail(error, tr("无法复制插件文件：%1").arg(rel));
            QFile::setPermissions(targetPath, fi.permissions());
        }
    }
    return true;
}

bool bindsPlugin(const QJsonObject &widget, const WidgetMeta *meta)
{
    return meta && !meta->bindProperty().isEmpty() &&
           widgetReadsStoredBinding(*meta, widget.value(QStringLiteral("properties")).toObject()) &&
           widget.value(QStringLiteral("binding")).toObject().value(QStringLiteral("parseMode")).toString() ==
               ParseMode::Plugin;
}

bool sendsPlugin(const QJsonObject &props, const WidgetMeta *meta)
{
    return meta && meta->prop(QStringLiteral("commandMode")) && widgetSendsCommands(meta->typeName, props) &&
           props.value(QStringLiteral("commandMode")).toString() == ParseMode::Plugin;
}

} // namespace

QString SidecarPointBinding::key() const
{
    return pluginId + QLatin1Char('|') + address + QLatin1Char('|') + dataType + QLatin1Char('|') +
           QString::number(periodMs);
}

bool SidecarPointBinding::operator==(const SidecarPointBinding &other) const
{
    return pluginId == other.pluginId && address == other.address && dataType == other.dataType &&
           periodMs == other.periodMs && access == other.access;
}

SidecarPluginRegistry &SidecarPluginRegistry::instance()
{
    static SidecarPluginRegistry registry;
    return registry;
}

bool SidecarPluginRegistry::isValidPluginId(QStringView pluginId)
{
    if (pluginId.isEmpty() || pluginId.size() > MaxPluginIdLength)
        return false;
    static const QRegularExpression re(QStringLiteral(R"(^[a-z][a-z0-9_-]*(\.[a-z][a-z0-9_-]*)+$)"));
    if (!re.matchView(pluginId).hasMatch())
        return false;
    qsizetype start = 0;
    while (start <= pluginId.size()) {
        const qsizetype dot = pluginId.indexOf(u'.', start);
        const QStringView segment = dot < 0 ? pluginId.mid(start) : pluginId.mid(start, dot - start);
        if (isWindowsReservedDeviceName(segment))
            return false;
        if (dot < 0)
            break;
        start = dot + 1;
    }
    return true;
}

bool SidecarPluginRegistry::validatePluginDir(const QString &dirPath, const QString &sourceTier,
                                              SidecarPluginInfo *infoOut, QString *error)
{
    const QFileInfo dirInfo(dirPath);
    if (isSymLinkOrJunction(dirInfo))
        return fail(error, tr("协议插件目录不允许是符号链接：%1").arg(QDir::toNativeSeparators(dirPath)));
    if (!dirInfo.exists() || !dirInfo.isDir())
        return fail(error, tr("找不到协议插件目录：%1").arg(QDir::toNativeSeparators(dirPath)));
    const QString canonicalDir = dirInfo.canonicalFilePath();
    if (canonicalDir.isEmpty())
        return fail(error, tr("无法解析协议插件目录：%1").arg(QDir::toNativeSeparators(dirPath)));

    int fileCount = 0;
    qint64 totalBytes = 0;
    QDirIterator it(canonicalDir, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo entry = it.fileInfo();
        if (isSymLinkOrJunction(entry))
            return fail(error, tr("协议插件目录不允许包含符号链接：%1").arg(entry.fileName()));
        if (!entry.isDir() && !entry.isFile())
            return fail(error, tr("协议插件目录不允许包含特殊系统文件：%1").arg(entry.fileName()));
        const QString entryCanonical = entry.canonicalFilePath();
        if (entryCanonical.isEmpty() || !isPathStrictlyInside(canonicalDir, entryCanonical))
            return fail(error, tr("协议插件目录包含越界路径或非法符号链接：%1").arg(entry.fileName()));
        if (entry.isFile()) {
            ++fileCount;
            if (fileCount > MaxPluginFiles)
                return fail(error, tr("协议插件目录文件数量超过上限（%1）").arg(MaxPluginFiles));
            totalBytes += entry.size();
            if (totalBytes > MaxPluginDirBytes)
                return fail(error, tr("协议插件目录总大小超过上限（64 MiB）"));
        }
    }

    const QString manifestPath = QDir(canonicalDir).filePath(QStringLiteral("plugin.json"));
    const QFileInfo manifestInfo(manifestPath);
    if (isSymLinkOrJunction(manifestInfo))
        return fail(error, tr("协议插件 plugin.json 不允许是符号链接"));
    if (!manifestInfo.exists() || !manifestInfo.isFile())
        return fail(error, tr("协议插件目录缺少 plugin.json 清单：%1").arg(QDir::toNativeSeparators(dirPath)));
    if (!isPathStrictlyInside(canonicalDir, manifestInfo.canonicalFilePath()))
        return fail(error, tr("协议插件 plugin.json 路径越界"));
    if (manifestInfo.size() > MaxManifestBytes)
        return fail(error, tr("协议插件 plugin.json 大小超过上限（512 KiB）"));

    QFile manifestFile(manifestPath);
    if (!manifestFile.open(QIODevice::ReadOnly))
        return fail(error, tr("无法读取 plugin.json：%1").arg(manifestFile.errorString()));
    const QByteArray raw = manifestFile.read(MaxManifestBytes + 1);
    if (raw.size() > MaxManifestBytes)
        return fail(error, tr("协议插件 plugin.json 大小超过上限（512 KiB）"));

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(error, tr("协议插件 plugin.json JSON 格式错误：%1").arg(parseError.errorString()));
    const QJsonObject root = doc.object();

    const QJsonValue fmtVal = root.value(QStringLiteral("formatVersion"));
    if (!isStrictInt(fmtVal) || fmtVal.toInt() != FormatVersion)
        return fail(error, tr("协议插件 formatVersion 必须是 %1").arg(FormatVersion));

    const QString protocolVersion = root.value(QStringLiteral("protocolVersion")).toString().trimmed();
    if (protocolVersion != QLatin1String("1.0"))
        return fail(error, tr("不支持的协议插件通信协议版本：%1").arg(protocolVersion));

    const QString pluginId = root.value(QStringLiteral("pluginId")).toString().trimmed();
    if (!isValidPluginId(pluginId))
        return fail(error, tr("协议插件 pluginId 无效：%1（需为至少两段小写标识，如 acme.beckhoff）").arg(pluginId));

    const QString name = root.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty())
        return fail(error, tr("协议插件 %1 缺少有效的名称 name").arg(pluginId));
    const QString nameEn = root.value(QStringLiteral("nameEn")).toString().trimmed();
    const QString version = root.value(QStringLiteral("version")).toString(QStringLiteral("1.0.0")).trimmed();
    const QString author = root.value(QStringLiteral("author")).toString().trimmed();
    const QString description = root.value(QStringLiteral("description")).toString().trimmed();
    if (name.size() > MaxFieldLength || nameEn.size() > MaxFieldLength || version.size() > MaxFieldLength ||
        author.size() > MaxFieldLength || description.size() > MaxFieldLength)
        return fail(error, tr("协议插件 %1 元数据字段长度超过上限（%2 字符）").arg(pluginId).arg(MaxFieldLength));

    const QJsonValue entryVal = root.value(QStringLiteral("entry"));
    if (!entryVal.isObject())
        return fail(error, tr("协议插件 %1 缺少 entry 对象").arg(pluginId));
    const QJsonObject entryObj = entryVal.toObject();
    const QString entryType = entryObj.value(QStringLiteral("type")).toString().trimmed();
    if (entryType != QLatin1String("python3") && entryType != QLatin1String("executable"))
        return fail(error, tr("协议插件 %1 的 entry.type 必须是 python3 或 executable").arg(pluginId));

    const QString entryCommand = entryObj.value(QStringLiteral("command")).toString().trimmed();
    if (!validateRelativeEntryPath(entryCommand, error))
        return false;

    QStringList entryArgs;
    if (entryObj.contains(QStringLiteral("args"))) {
        const QJsonValue argsVal = entryObj.value(QStringLiteral("args"));
        if (!argsVal.isArray())
            return fail(error, tr("协议插件 %1 的 entry.args 必须是字符串列表").arg(pluginId));
        for (const QJsonValue &arg : argsVal.toArray()) {
            if (!arg.isString())
                return fail(error, tr("协议插件 %1 的 entry.args 必须是字符串列表").arg(pluginId));
            entryArgs.append(arg.toString());
        }
    }

    QJsonObject platformCommands;
    for (const char *plat : {"windows", "macos", "linux"}) {
        const QString key = QLatin1String(plat);
        if (!entryObj.contains(key))
            continue;
        const QJsonValue pv = entryObj.value(key);
        if (!pv.isString())
            return fail(error, tr("协议插件 %1 的 entry.%2 必须是文本路径").arg(pluginId, key));
        const QString relPath = pv.toString().trimmed();
        if (!validateRelativeEntryPath(relPath, error))
            return false;
        const QFileInfo pInfo(QDir(canonicalDir).filePath(relPath));
        if (isSymLinkOrJunction(pInfo))
            return fail(error, tr("协议插件 %1 的 entry.%2 不允许是符号链接").arg(pluginId, key));
        if (pInfo.exists() && !isPathStrictlyInside(canonicalDir, pInfo.canonicalFilePath()))
            return fail(error, tr("协议插件 %1 的 entry.%2 路径越界").arg(pluginId, key));
        platformCommands.insert(key, relPath);
    }

    SidecarPluginInfo info;
    info.pluginId = pluginId;
    info.name = name;
    info.nameEn = nameEn;
    info.version = version;
    info.author = author;
    info.description = description;
    info.protocolVersion = protocolVersion;
    info.entryType = entryType;
    info.entryCommand = entryCommand;
    info.entryArgs = std::move(entryArgs);
    info.platformCommands = std::move(platformCommands);
    info.defaultEndpoint = root.value(QStringLiteral("defaultEndpoint")).toString().trimmed();
    if (!integerField(root, "defaultPeriodMs", 250, 10, 60000, &info.defaultPeriodMs))
        return fail(error, tr("协议插件 %1 的 defaultPeriodMs 须为 10–60000 毫秒").arg(pluginId));
    info.pluginDir = canonicalDir;
    info.sourceTier = sourceTier;

    // Verify the active platform's entry executable/script exists strictly inside canonicalDir.
    QString resolvedEntry;
    if (!resolveEntryExecutablePath(info, &resolvedEntry, error))
        return false;

    if (root.contains(QStringLiteral("points"))) {
        const QJsonValue ptsVal = root.value(QStringLiteral("points"));
        if (!ptsVal.isArray())
            return fail(error, tr("协议插件 %1 的 points 必须是数组").arg(pluginId));
        for (const QJsonValue &item : ptsVal.toArray()) {
            if (!item.isObject())
                return fail(error, tr("协议插件 %1 的 points 元素必须是对象").arg(pluginId));
            const QJsonObject po = item.toObject();
            SidecarPointDecl decl;
            decl.address = po.value(QStringLiteral("address")).toString().trimmed();
            if (decl.address.isEmpty())
                return fail(error, tr("协议插件 %1 的预设点位缺少 address").arg(pluginId));
            decl.label = po.value(QStringLiteral("label")).toString().trimmed();
            decl.dataType = po.value(QStringLiteral("dataType")).toString(QStringLiteral("float64")).trimmed();
            if (!SidecarPlugin::dataTypes().contains(decl.dataType))
                return fail(error, tr("协议插件 %1 的预设点位数据类型无效：%2").arg(pluginId, decl.dataType));
            decl.access = po.value(QStringLiteral("access")).toString(QStringLiteral("RW")).trimmed();
            if (!SidecarPlugin::accessModes().contains(decl.access))
                return fail(error, tr("协议插件 %1 的预设点位读写权限无效：%2").arg(pluginId, decl.access));
            decl.unit = po.value(QStringLiteral("unit")).toString().trimmed();
            info.points.append(std::move(decl));
        }
    }

    if (infoOut)
        *infoOut = std::move(info);
    return true;
}

bool SidecarPluginRegistry::resolveEntryExecutablePath(const SidecarPluginInfo &info, QString *resolvedPath,
                                                       QString *error)
{
    const QFileInfo dirInfo(info.pluginDir);
    if (isSymLinkOrJunction(dirInfo))
        return fail(error, tr("协议插件目录不允许是符号链接：%1").arg(QDir::toNativeSeparators(info.pluginDir)));
    if (!dirInfo.exists() || !dirInfo.isDir())
        return fail(error, tr("找不到协议插件目录：%1").arg(QDir::toNativeSeparators(info.pluginDir)));
    const QString canonicalDir = dirInfo.canonicalFilePath();

    const QString platKey = currentPlatformKey();
    const QString relCmd = info.platformCommands.contains(platKey)
                               ? info.platformCommands.value(platKey).toString().trimmed()
                               : info.entryCommand.trimmed();
    if (!validateRelativeEntryPath(relCmd, error))
        return false;

    const QString absPath = QDir(canonicalDir).filePath(relCmd);
    const QFileInfo fi(absPath);
    if (!fi.exists() || !fi.isFile())
        return fail(error, tr("找不到协议插件入口文件：%1").arg(relCmd));
    if (isSymLinkOrJunction(fi))
        return fail(error, tr("协议插件入口文件不允许是符号链接：%1").arg(relCmd));
    const QString canonicalTarget = fi.canonicalFilePath();
    if (!isPathStrictlyInside(canonicalDir, canonicalTarget))
        return fail(error, tr("协议插件入口文件路径越界：%1").arg(relCmd));

    if (resolvedPath)
        *resolvedPath = canonicalTarget;
    return true;
}

bool SidecarPluginRegistry::writeStarterPluginTemplate(const QString &targetParentDir, const QString &pluginId,
                                                       QString *createdDir, QString *error)
{
    const QString id = pluginId.trimmed();
    if (!isValidPluginId(id))
        return fail(error, tr("协议插件 pluginId 无效：%1（需为至少两段小写标识，如 acme.demo）").arg(id));
    if (targetParentDir.trimmed().isEmpty())
        return fail(error, tr("目标目录不能为空"));

    QDir parent(targetParentDir);
    const QString dirName = id + QStringLiteral(".fhmiplugin");
    const QString pluginPath = parent.filePath(dirName);
    const QFileInfo destInfo(pluginPath);
    if (destInfo.exists() || isSymLinkOrJunction(destInfo))
        return fail(error,
                    tr("目标插件目录已存在，为避免覆盖现有代码已取消：%1").arg(QDir::toNativeSeparators(pluginPath)));
    if (!QDir().mkpath(pluginPath))
        return fail(error, tr("无法创建插件模板目录：%1").arg(QDir::toNativeSeparators(pluginPath)));

    const QJsonObject manifest{
        {QStringLiteral("formatVersion"), FormatVersion},
        {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
        {QStringLiteral("pluginId"), id},
        {QStringLiteral("name"), QStringLiteral("自定义协议插件 (%1)").arg(id)}, // i18n: ignore
        {QStringLiteral("nameEn"), QStringLiteral("Custom Protocol Plugin (%1)").arg(id)},
        {QStringLiteral("version"), QStringLiteral("1.0.0")},
        {QStringLiteral("author"), QStringLiteral("FluentHMI")},
        {QStringLiteral("description"), QStringLiteral("NDJSON-RPC 2.0 sidecar protocol plugin starter template")},
        {QStringLiteral("defaultEndpoint"), QStringLiteral("sim://local")},
        {QStringLiteral("defaultPeriodMs"), 250},
        {QStringLiteral("entry"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                     {QStringLiteral("command"), QStringLiteral("main.py")},
                     {QStringLiteral("args"), QJsonArray{}}}},
        {QStringLiteral("points"),
         QJsonArray{
             QJsonObject{{QStringLiteral("address"), QStringLiteral("temp.ch1")},
                         {QStringLiteral("label"), QStringLiteral("通道 1 温度")}, // i18n: ignore
                         {QStringLiteral("dataType"), QStringLiteral("float64")},
                         {QStringLiteral("access"), QStringLiteral("R")},
                         {QStringLiteral("unit"), QStringLiteral("°C")}},
             QJsonObject{{QStringLiteral("address"), QStringLiteral("setpoint.ch1")},
                         {QStringLiteral("label"), QStringLiteral("通道 1 设定值")}, // i18n: ignore
                         {QStringLiteral("dataType"), QStringLiteral("float64")},
                         {QStringLiteral("access"), QStringLiteral("RW")},
                         {QStringLiteral("unit"), QStringLiteral("°C")}},
         }},
    };

    const QString manifestPath = QDir(pluginPath).filePath(QStringLiteral("plugin.json"));
    {
        QSaveFile f(manifestPath);
        if (!f.open(QIODevice::WriteOnly))
            return fail(error, tr("无法写入 plugin.json：%1").arg(f.errorString()));
        const QByteArray bytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
        if (f.write(bytes) != bytes.size() || !f.commit())
            return fail(error, tr("保存 plugin.json 失败：%1").arg(f.errorString()));
    }

    const QByteArray pySource = QByteArrayLiteral(
        "#!/usr/bin/env python3\n"
        "\"\"\"FluentHMI Sidecar Protocol Plugin (NDJSON-RPC 2.0 over stdio).\"\"\"\n"
        "import json\n"
        "import math\n"
        "import sys\n"
        "import time\n"
        "\n"
        "for _stream in (sys.stdin, sys.stdout):\n"
        "    _reconf = getattr(_stream, 'reconfigure', None)\n"
        "    if callable(_reconf):\n"
        "        _reconf(encoding='utf-8')\n"
        "\n"
        "state = {'connected': False, 'setpoint.ch1': 25.0, 'start': time.monotonic()}\n"
        "\n"
        "def send(obj):\n"
        "    sys.stdout.write(json.dumps(obj, ensure_ascii=True) + '\\n')\n"
        "    sys.stdout.flush()\n"
        "\n"
        "for raw in sys.stdin:\n"
        "    raw = raw.strip()\n"
        "    if not raw:\n"
        "        continue\n"
        "    req = json.loads(raw)\n"
        "    req_id = req.get('id')\n"
        "    method = req.get('method', '')\n"
        "    params = req.get('params') or {}\n"
        "    if method == 'hello':\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'protocolVersion': '1.0', 'capabilities': ['read', 'write']}})\n"
        "    elif method == 'connect':\n"
        "        state['connected'] = True\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'connected': True}})\n"
        "    elif method == 'disconnect':\n"
        "        state['connected'] = False\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'disconnected': True}})\n"
        "    elif method == 'read':\n"
        "        t = time.monotonic() - state['start']\n"
        "        values = []\n"
        "        for pt in params.get('points') or []:\n"
        "            addr = pt.get('address', '')\n"
        "            if addr == 'temp.ch1':\n"
        "                val = round(state['setpoint.ch1'] + 1.5 * math.sin(t), 3)\n"
        "            else:\n"
        "                val = state.get(addr, 0.0)\n"
        "            values.append({'address': addr, 'value': val, 'quality': 'good'})\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'samples': values}})\n"
        "    elif method == 'write':\n"
        "        addr = params.get('address', '')\n"
        "        state[addr] = params.get('value')\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'ok': True}})\n"
        "    elif method == 'shutdown':\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'ok': True}})\n"
        "        break\n"
        "    else:\n"
        "        send({'jsonrpc': '2.0', 'id': req_id, 'error': {'code': -32601, 'message': 'Method not found'}})\n");

    const QString scriptPath = QDir(pluginPath).filePath(QStringLiteral("main.py"));
    {
        QSaveFile f(scriptPath);
        if (!f.open(QIODevice::WriteOnly))
            return fail(error, tr("无法写入 main.py：%1").arg(f.errorString()));
        if (f.write(pySource) != pySource.size() || !f.commit())
            return fail(error, tr("保存 main.py 失败：%1").arg(f.errorString()));
    }

    if (createdDir)
        *createdDir = QFileInfo(pluginPath).absoluteFilePath();
    return true;
}

QString SidecarPluginRegistry::userPluginDir() const
{
    QMutexLocker locker(&m_mutex);
    if (m_hasUserDirOverride)
        return m_userPluginDirOverride;
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!base.isEmpty())
        return QDir(base).filePath(QStringLiteral("FluentHMI/plugins"));
    return QDir(QDir::tempPath()).filePath(QStringLiteral("FluentHMI/plugins"));
}

QStringList SidecarPluginRegistry::bundledPluginDirs() const
{
    QMutexLocker locker(&m_mutex);
    QStringList dirs;
    const auto addUnique = [&dirs](const QString &candidate) {
        if (candidate.isEmpty())
            return;
        const QString abs = QFileInfo(candidate).absoluteFilePath();
        if (!dirs.contains(abs))
            dirs.append(abs);
    };
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        addUnique(QDir(appDir).filePath(QStringLiteral("plugins")));
        addUnique(QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/plugins")));
        addUnique(QDir(appDir).filePath(QStringLiteral("examples/plugins")));
        addUnique(QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/examples/plugins")));
        // Source-tree discovery (at most 2 ancestor levels) only when confirmed to be inside a local dev build tree.
        QDir probe(appDir);
        bool inDevBuildTree = QFileInfo::exists(probe.filePath(QStringLiteral("CMakeCache.txt"))) ||
                              QFileInfo::exists(probe.filePath(QStringLiteral("src/core/sidecar_plugin.cpp")));
        for (int depth = 1; depth <= 2; ++depth) {
            if (!probe.cdUp())
                break;
            if (QFileInfo::exists(probe.filePath(QStringLiteral("CMakeCache.txt"))) ||
                QFileInfo::exists(probe.filePath(QStringLiteral("src/core/sidecar_plugin.cpp")))) {
                inDevBuildTree = true;
            }
            if (inDevBuildTree &&
                QFileInfo::exists(probe.filePath(QStringLiteral("src/core/sidecar_plugin.cpp")))) {
                const QString srcExamples = probe.filePath(QStringLiteral("examples/plugins"));
                if (QFileInfo(srcExamples).isDir())
                    addUnique(srcExamples);
            }
        }
    }
    return dirs;
}

QString SidecarPluginRegistry::projectPluginDir(const QString &projectPathOrDir) const
{
    QMutexLocker locker(&m_mutex);
    if (projectPathOrDir.trimmed().isEmpty())
        return {};
    const QFileInfo info(projectPathOrDir);
    const QString dirPath = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    return dirPath.isEmpty() ? QString() : QDir(dirPath).filePath(QStringLiteral("plugins"));
}

QString SidecarPluginRegistry::activeProjectDir() const
{
    QMutexLocker locker(&m_mutex);
    return m_activeProjectDir;
}

void SidecarPluginRegistry::setUserPluginDirForTest(const QString &dir)
{
    QMutexLocker locker(&m_mutex);
    m_hasUserDirOverride = true;
    m_userPluginDirOverride = dir;
    m_defaultsDiscovered = false;
}

void SidecarPluginRegistry::clearUserPluginDirForTest()
{
    QMutexLocker locker(&m_mutex);
    m_hasUserDirOverride = false;
    m_userPluginDirOverride.clear();
    m_defaultsDiscovered = false;
}

void SidecarPluginRegistry::scanDirectoryIntoTier(const QString &dirPath, const QString &sourceTier,
                                                  QHash<QString, SidecarPluginInfo> &tierMap)
{
    if (dirPath.isEmpty())
        return;
    const QDir dir(dirPath);
    if (!dir.exists())
        return;
    const QFileInfoList entries =
        dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable | QDir::NoSymLinks, QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (isSymLinkOrJunction(entry))
            continue;
        if (!QFileInfo::exists(QDir(entry.absoluteFilePath()).filePath(QStringLiteral("plugin.json"))))
            continue;
        SidecarPluginInfo info;
        QString err;
        if (validatePluginDir(entry.absoluteFilePath(), sourceTier, &info, &err))
            tierMap.insert(info.pluginId, std::move(info));
    }
}

QHash<QString, SidecarPluginInfo> &SidecarPluginRegistry::tierMapFor(const QString &sourceTier)
{
    if (sourceTier == QLatin1String("project"))
        return m_projectPlugins;
    if (sourceTier == QLatin1String("bundled"))
        return m_bundledPlugins;
    if (sourceTier == QLatin1String("user"))
        return m_userPlugins;
    return m_explicitPlugins;
}

void SidecarPluginRegistry::syncEffectivePlugins()
{
    // Precedence: project > bundled > user > explicit.
    QHash<QString, SidecarPluginInfo> next;
    const auto merge = [&next](const QHash<QString, SidecarPluginInfo> &tier) {
        for (auto it = tier.constBegin(); it != tier.constEnd(); ++it)
            next.insert(it.key(), it.value());
    };
    merge(m_explicitPlugins);
    merge(m_userPlugins);
    merge(m_bundledPlugins);
    merge(m_projectPlugins);
    m_effectivePlugins = std::move(next);
}

void SidecarPluginRegistry::discoverDefaultPlugins()
{
    QMutexLocker locker(&m_mutex);
    m_userPlugins.clear();
    m_bundledPlugins.clear();

    scanDirectoryIntoTier(userPluginDir(), QStringLiteral("user"), m_userPlugins);
    for (const QString &dirPath : bundledPluginDirs())
        scanDirectoryIntoTier(dirPath, QStringLiteral("bundled"), m_bundledPlugins);

    m_defaultsDiscovered = true;
    syncEffectivePlugins();
}

void SidecarPluginRegistry::discoverPluginsForProjectDir(const QString &projectDir)
{
    QMutexLocker locker(&m_mutex);
    if (!m_defaultsDiscovered)
        discoverDefaultPlugins();
    m_projectPlugins.clear();
    m_activeProjectDir = projectDir.trimmed().isEmpty() ? QString() : QFileInfo(projectDir).absoluteFilePath();
    if (!m_activeProjectDir.isEmpty()) {
        scanDirectoryIntoTier(QDir(m_activeProjectDir).filePath(QStringLiteral("plugins")),
                              QStringLiteral("project"), m_projectPlugins);
    }
    syncEffectivePlugins();
}

void SidecarPluginRegistry::discoverPluginsForProjectPath(const QString &projectFilePath)
{
    QMutexLocker locker(&m_mutex);
    if (projectFilePath.trimmed().isEmpty()) {
        discoverPluginsForProjectDir({});
        return;
    }
    const QFileInfo info(projectFilePath);
    discoverPluginsForProjectDir(info.isDir() ? info.absoluteFilePath() : info.absolutePath());
}

bool SidecarPluginRegistry::loadPluginDir(const QString &dirPath, const QString &sourceTier, QString *error)
{
    QMutexLocker locker(&m_mutex);
    SidecarPluginInfo info;
    if (!validatePluginDir(dirPath, sourceTier, &info, error))
        return false;
    tierMapFor(sourceTier).insert(info.pluginId, std::move(info));
    syncEffectivePlugins();
    return true;
}

bool SidecarPluginRegistry::installPluginDir(const QString &srcDir, const QString &targetPluginsDir,
                                             QString *installedDir, QString *error)
{
    QMutexLocker locker(&m_mutex);
    if (targetPluginsDir.trimmed().isEmpty())
        return fail(error, tr("协议插件安装目录不能为空"));

    QString tier = QStringLiteral("explicit");
    const QString absTarget = QFileInfo(targetPluginsDir).absoluteFilePath();
    if (!userPluginDir().isEmpty() && isSameFilesystemPath(absTarget, userPluginDir())) {
        tier = QStringLiteral("user");
    } else if (!m_activeProjectDir.isEmpty() &&
               isSameFilesystemPath(absTarget, QDir(m_activeProjectDir).filePath(QStringLiteral("plugins")))) {
        tier = QStringLiteral("project");
    }

    SidecarPluginInfo validated;
    if (!validatePluginDir(srcDir, tier, &validated, error))
        return false;

    QDir targetRoot(absTarget);
    if (!targetRoot.exists() && !targetRoot.mkpath(QStringLiteral(".")))
        return fail(error, tr("无法创建协议插件目录：%1").arg(QDir::toNativeSeparators(absTarget)));

    const QString destPath = targetRoot.filePath(validated.pluginId + QStringLiteral(".fhmiplugin"));
    const QFileInfo destInfo(destPath);
    if (isSymLinkOrJunction(destInfo))
        return fail(error, tr("目标协议插件路径不允许是符号链接：%1").arg(QDir::toNativeSeparators(destPath)));
    if (destInfo.exists() && !destInfo.isDir())
        return fail(error, tr("目标协议插件路径已存在且不是目录：%1").arg(QDir::toNativeSeparators(destPath)));
    const QString destCanonical = destInfo.canonicalFilePath();
    if (!destCanonical.isEmpty() && isStrictChildPath(destCanonical, validated.pluginDir))
        return fail(error, tr("源插件目录不能位于目标安装目录内部"));

    SidecarPluginInfo installed;
    if (!isSameFilesystemPath(validated.pluginDir, destPath)) {
        const QString stagingPath = targetRoot.filePath(QStringLiteral(".staging-") + validated.pluginId);
        const QString backupPath = targetRoot.filePath(QStringLiteral(".backup-") + validated.pluginId);
        const auto removeTempPath = [](const QString &path) {
            const QFileInfo fi(path);
            if (fi.isJunction())
                QDir().rmdir(path);
            else if (fi.isSymLink() || (fi.exists() && !fi.isDir()))
                QFile::remove(path);
            else if (fi.isDir())
                QDir(path).removeRecursively();
        };
        removeTempPath(stagingPath);
        removeTempPath(backupPath);

        if (!copyDirectorySafe(validated.pluginDir, stagingPath, error)) {
            removeTempPath(stagingPath);
            return false;
        }

        SidecarPluginInfo staged;
        if (!validatePluginDir(stagingPath, tier, &staged, error)) {
            removeTempPath(stagingPath);
            return false;
        }

        const bool hadExisting = QFileInfo::exists(destPath);
        if (hadExisting && !targetRoot.rename(destPath, backupPath)) {
            removeTempPath(stagingPath);
            return fail(error, tr("无法备份现有协议插件目录：%1").arg(QDir::toNativeSeparators(destPath)));
        }
        if (!targetRoot.rename(stagingPath, destPath)) {
            if (hadExisting)
                targetRoot.rename(backupPath, destPath);
            removeTempPath(stagingPath);
            return fail(error, tr("无法切换协议插件目录：%1").arg(QDir::toNativeSeparators(destPath)));
        }
        if (!validatePluginDir(destPath, tier, &installed, error)) {
            QDir(destPath).removeRecursively();
            if (hadExisting)
                targetRoot.rename(backupPath, destPath);
            return false;
        }
        if (hadExisting)
            removeTempPath(backupPath);
    } else {
        if (!validatePluginDir(destPath, tier, &installed, error))
            return false;
    }

    // Deduplicate any other plugin directory in targetPluginsDir carrying the same pluginId.
    const QFileInfoList existing =
        targetRoot.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable | QDir::NoSymLinks, QDir::Name);
    for (const QFileInfo &entry : existing) {
        if (isSymLinkOrJunction(entry) || isSameFilesystemPath(entry.absoluteFilePath(), destPath))
            continue;
        const QString name = entry.fileName();
        if (name.startsWith(QLatin1String(".staging-")) || name.startsWith(QLatin1String(".backup-")))
            continue;
        SidecarPluginInfo other;
        if (validatePluginDir(entry.absoluteFilePath(), tier, &other, nullptr) &&
            other.pluginId == validated.pluginId) {
            QDir(entry.absoluteFilePath()).removeRecursively();
        }
    }

    tierMapFor(tier).insert(installed.pluginId, installed);
    syncEffectivePlugins();
    if (installedDir)
        *installedDir = installed.pluginDir;
    return true;
}

bool SidecarPluginRegistry::removePlugin(const QString &pluginId, bool deleteFiles, QString *error)
{
    QMutexLocker locker(&m_mutex);
    const auto it = m_effectivePlugins.constFind(pluginId);
    if (it == m_effectivePlugins.constEnd())
        return fail(error, tr("未找到已安装的协议插件：%1").arg(pluginId));
    const QString pluginDir = it->pluginDir;
    const QString tier = it->sourceTier;
    if (deleteFiles) {
        if (tier != QLatin1String("user") && tier != QLatin1String("project"))
            return fail(error, tr("仅允许删除用户目录或工程目录中的协议插件文件"));
        const QString tierRoot =
            (tier == QLatin1String("user"))
                ? userPluginDir()
                : (m_activeProjectDir.isEmpty() ? QString()
                                                : QDir(m_activeProjectDir).filePath(QStringLiteral("plugins")));
        const QFileInfo dirInfo(pluginDir);
        if (isSymLinkOrJunction(dirInfo))
            return fail(error, tr("拒绝删除符号链接插件目录：%1").arg(QDir::toNativeSeparators(pluginDir)));
        if (dirInfo.exists()) {
            const QString canonicalRoot = QFileInfo(tierRoot).canonicalFilePath();
            const QString canonicalPlugin = dirInfo.canonicalFilePath();
            if (!isStrictChildPath(canonicalRoot, canonicalPlugin))
                return fail(error, tr("拒绝删除越界协议插件目录：%1").arg(QDir::toNativeSeparators(pluginDir)));
            if (dirInfo.isDir() && !QDir(canonicalPlugin).removeRecursively())
                return fail(error, tr("无法删除协议插件目录：%1").arg(QDir::toNativeSeparators(canonicalPlugin)));
        }
    }
    tierMapFor(tier).remove(pluginId);
    syncEffectivePlugins();
    return true;
}

QList<SidecarPluginInfo> SidecarPluginRegistry::installedPlugins() const
{
    QMutexLocker locker(&m_mutex);
    QList<SidecarPluginInfo> result;
    result.reserve(m_effectivePlugins.size());
    for (auto it = m_effectivePlugins.constBegin(); it != m_effectivePlugins.constEnd(); ++it)
        result.append(it.value());
    std::sort(result.begin(), result.end(),
              [](const SidecarPluginInfo &a, const SidecarPluginInfo &b) { return a.pluginId < b.pluginId; });
    return result;
}

std::optional<SidecarPluginInfo> SidecarPluginRegistry::findPlugin(const QString &pluginId) const
{
    QMutexLocker locker(&m_mutex);
    const auto it = m_effectivePlugins.constFind(pluginId);
    if (it == m_effectivePlugins.constEnd())
        return std::nullopt;
    return it.value();
}

void SidecarPluginRegistry::clearDynamicPluginsForTest()
{
    QMutexLocker locker(&m_mutex);
    m_defaultsDiscovered = false;
    m_activeProjectDir.clear();
    m_explicitPlugins.clear();
    m_userPlugins.clear();
    m_bundledPlugins.clear();
    m_projectPlugins.clear();
    m_effectivePlugins.clear();
}

namespace SidecarPlugin {

QStringList dataTypes()
{
    return {QStringLiteral("float64"), QStringLiteral("int64"), QStringLiteral("bool"), QStringLiteral("string")};
}

QStringList accessModes() { return {QStringLiteral("RW"), QStringLiteral("R"), QStringLiteral("W")}; }

int integerBitWidth(QStringView dataType)
{
    if (dataType == u"int64")
        return 64;
    return 0;
}

bool parseValueForType(const QVariant &raw, const QString &dataType, QVariant *out, QString *error)
{
    if (!raw.isValid() || raw.isNull())
        return fail(error, tr("协议插件写入值不能为空"));
    const QString type = dataType.isEmpty() ? QStringLiteral("float64") : dataType;
    if (!dataTypes().contains(type))
        return fail(error, tr("不支持的协议插件数据类型：%1").arg(type));

    if (type == QLatin1String("string")) {
        if (out)
            *out = QVariant(raw.toString());
        return true;
    }
    if (type == QLatin1String("bool")) {
        const auto b = bindingBoolean(raw);
        if (!b)
            return fail(error, tr("协议插件布尔写入值需要 true/false 或 1/0"));
        if (out)
            *out = QVariant(*b);
        return true;
    }
    if (type == QLatin1String("int64")) {
        if (raw.typeId() == QMetaType::Bool)
            return fail(error, tr("协议插件整数写入值无效"));
        bool ok = false;
        const qint64 v = raw.typeId() == QMetaType::LongLong || raw.typeId() == QMetaType::Int
                             ? (ok = true, raw.toLongLong())
                             : QLocale::c().toLongLong(raw.toString().trimmed(), &ok);
        if (!ok) {
            const auto d = bindingFloat(raw);
            if (!d || !std::isfinite(*d) || std::trunc(*d) != *d ||
                *d < double(std::numeric_limits<qint64>::min()) ||
                *d >= 9223372036854775808.0)
                return fail(error, tr("协议插件整数写入值无效"));
            if (out)
                *out = QVariant(qlonglong(*d));
            return true;
        }
        if (out)
            *out = QVariant(qlonglong(v));
        return true;
    }

    const auto num = bindingFloat(raw);
    if (!num || !std::isfinite(*num))
        return fail(error, tr("协议插件浮点写入值无效"));
    if (out)
        *out = QVariant(*num);
    return true;
}

std::optional<Config> config(const QJsonObject &props, QString *error)
{
    Config out;
    const auto bad = [&](const QString &msg) -> std::optional<Config> {
        fail(error, msg);
        return std::nullopt;
    };

    for (const char *key : {"pluginId", "endpoint", "optionsJson"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isString())
            return bad(tr("协议插件连接参数类型无效"));
    }

    out.pluginId = props.value(QStringLiteral("pluginId")).toString().trimmed();
    if (!SidecarPluginRegistry::isValidPluginId(out.pluginId))
        return bad(tr("协议插件 pluginId 无效：%1").arg(out.pluginId));

    out.endpoint = props.value(QStringLiteral("endpoint")).toString().trimmed();
    out.optionsJson = props.value(QStringLiteral("optionsJson")).toString(QStringLiteral("{}")).trimmed();
    if (!out.optionsJson.isEmpty()) {
        QJsonParseError pe{};
        const QJsonDocument doc = QJsonDocument::fromJson(out.optionsJson.toUtf8(), &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            return bad(tr("协议插件 optionsJson 必须是有效的 JSON 对象"));
    }

    if (!integerField(props, "periodMs", 250, 10, 60000, &out.periodMs) ||
        !integerField(props, "timeoutMs", 2000, 100, 60000, &out.timeoutMs) ||
        !integerField(props, "reconnectIntervalMs", 2000, 200, 60000, &out.reconnectIntervalMs))
        return bad(tr("协议插件周期或超时参数超出允许范围"));

    for (const char *key : {"autoConnect", "autoReconnect"}) {
        if (props.contains(QLatin1String(key)) && !props.value(QLatin1String(key)).isBool())
            return bad(tr("协议插件布尔配置项类型无效"));
    }
    out.autoConnect = props.value(QStringLiteral("autoConnect")).toBool(false);
    out.autoReconnect = props.value(QStringLiteral("autoReconnect")).toBool(true);
    return out;
}

std::optional<SidecarPointBinding> point(const QJsonObject &object, QString *error)
{
    SidecarPointBinding out;
    const auto pluginVal = object.value(QStringLiteral("pluginId"));
    if (!pluginVal.isUndefined() && !pluginVal.isString()) {
        fail(error, tr("协议插件 pluginId 必须是文本"));
        return std::nullopt;
    }
    out.pluginId = pluginVal.toString().trimmed();
    if (!out.pluginId.isEmpty() && !SidecarPluginRegistry::isValidPluginId(out.pluginId)) {
        fail(error, tr("协议插件 pluginId 无效：%1").arg(out.pluginId));
        return std::nullopt;
    }

    const auto addrVal = object.value(QStringLiteral("address"));
    if (!addrVal.isString() || addrVal.toString().trimmed().isEmpty()) {
        fail(error, tr("请填写协议插件点位地址"));
        return std::nullopt;
    }
    out.address = addrVal.toString().trimmed();

    const auto typeVal = object.value(QStringLiteral("dataType"));
    if (!typeVal.isUndefined() && !typeVal.isString()) {
        fail(error, tr("协议插件数据类型必须是文本"));
        return std::nullopt;
    }
    out.dataType = typeVal.toString(QStringLiteral("float64"));
    if (out.dataType.isEmpty())
        out.dataType = QStringLiteral("float64");
    if (!dataTypes().contains(out.dataType)) {
        fail(error, tr("不支持的协议插件数据类型：%1").arg(out.dataType));
        return std::nullopt;
    }

    if (!integerField(object, "periodMs", 0, 0, 60000, &out.periodMs)) {
        fail(error, tr("协议插件采集周期须为 0–60000 毫秒"));
        return std::nullopt;
    }

    const auto accessVal = object.value(QStringLiteral("access"));
    if (!accessVal.isUndefined() && !accessVal.isString()) {
        fail(error, tr("协议插件读写权限必须是文本"));
        return std::nullopt;
    }
    out.access = accessVal.toString(QStringLiteral("RW"));
    if (out.access.isEmpty())
        out.access = QStringLiteral("RW");
    if (!accessModes().contains(out.access)) {
        fail(error, tr("协议插件读写权限只能为 RW、R 或 W"));
        return std::nullopt;
    }
    return out;
}

QJsonObject pointJson(const SidecarPointBinding &p)
{
    QJsonObject obj{
        {QStringLiteral("address"), p.address},
        {QStringLiteral("dataType"), p.dataType},
        {QStringLiteral("periodMs"), p.periodMs},
    };
    if (!p.pluginId.isEmpty())
        obj.insert(QStringLiteral("pluginId"), p.pluginId);
    if (p.access != QLatin1String("RW"))
        obj.insert(QStringLiteral("access"), p.access);
    return obj;
}

QString writeValueProblem(const QJsonObject &properties, const QString &dataType, QStringView widgetType)
{
    const auto command = properties.value(QStringLiteral("pluginCommand")).toObject();
    QStringList fields;
    if (widgetType == u"PushButton" && properties.value(QStringLiteral("pluginInputId")).toString().isEmpty())
        fields = {QStringLiteral("value")};
    else if (widgetType == u"ToggleSwitch")
        fields = {QStringLiteral("onValue"), QStringLiteral("offValue")};
    for (const auto &field : fields) {
        const auto value = command.value(field);
        QVariant parsed;
        QString error;
        if (!value.isUndefined() && !parseValueForType(value.toVariant(), dataType, &parsed, &error))
            return error;
    }
    return {};
}

bool usesSidecarPlugin(const QJsonArray &widgets, const QJsonObject &logic)
{
    for (const auto &entry : logic.value(QStringLiteral("points")).toArray()) {
        const auto binding = entry.toObject().value(QStringLiteral("binding")).toObject();
        if (binding.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin)
            return true;
    }
    return !visitWidgets(widgets, [](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (type == QLatin1String("PluginConfigCard") || bindsPlugin(widget, meta) || sendsPlugin(props, meta))
            return false;
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                if (props.value(QStringLiteral("_curve_%1_parseMode").arg(i)).toString() == ParseMode::Plugin)
                    return false;
            }
        }
        return true;
    });
}

bool validateWidgets(const QJsonArray &widgets, QString *error, bool allowExternalReferences)
{
    QSet<QString> cards;
    if (!visitWidgets(widgets, [&](const QJsonObject &widget) {
            if (widget.value(QStringLiteral("type")).toString() != QLatin1String("PluginConfigCard"))
                return true;
            const QString id = widget.value(QStringLiteral("id")).toString();
            if (id.isEmpty() || cards.contains(id))
                return fail(error, tr("协议插件连接卡片需要唯一的控件 ID"));
            cards.insert(id);
            return config(widget.value(QStringLiteral("properties")).toObject(), error).has_value();
        }))
        return false;

    const auto checkPoint = [&](const QString &id, const QJsonObject &settings) -> std::optional<SidecarPointBinding> {
        if (id.isEmpty() || (!allowExternalReferences && !cards.contains(id))) {
            fail(error, tr("协议插件连接引用不存在或不是协议插件卡片：%1").arg(id));
            return std::nullopt;
        }
        QString problem;
        const auto parsed = point(settings, &problem);
        if (!parsed)
            fail(error, problem);
        return parsed;
    };

    return visitWidgets(widgets, [&](const QJsonObject &widget) {
        const QString type = widget.value(QStringLiteral("type")).toString();
        const auto *meta = WidgetRegistry::instance().find(type);
        const auto binding = widget.value(QStringLiteral("binding")).toObject();
        const auto props = widget.value(QStringLiteral("properties")).toObject();
        if (bindsPlugin(widget, meta) &&
            !checkPoint(binding.value(QStringLiteral("sourceCardId")).toString(),
                        binding.value(QStringLiteral("plugin")).toObject()))
            return false;
        if (sendsPlugin(props, meta) && props.value(PluginWritePoint).toString().isEmpty()) {
            const auto command = props.value(QStringLiteral("pluginCommand")).toObject();
            const auto p = checkPoint(props.value(QStringLiteral("commandTargetId")).toString(), command);
            if (!p)
                return false;
            if (!p->isWritable())
                return fail(error, tr("协议插件只读点位不支持写入"));
            if (const auto problem = writeValueProblem(props, p->dataType, type); !problem.isEmpty())
                return fail(error, problem);
        }
        if (usesChartSeries(type, props)) {
            const int count = chartCurveCount(type, props);
            for (int i = 0; i < count; ++i) {
                const auto curve = chartCurveBinding(props, i);
                if (curve.value(QStringLiteral("parseMode")).toString() == ParseMode::Plugin &&
                    !checkPoint(curve.value(QStringLiteral("sourceCardId")).toString(),
                                curve.value(QStringLiteral("plugin")).toObject()))
                    return false;
            }
        }
        return true;
    });
}

} // namespace SidecarPlugin
} // namespace fhmi
