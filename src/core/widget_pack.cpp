#include "core/widget_pack.h"

#include "core/industrial_catalog.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMutexLocker>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fhmi {

namespace {

QString tr(const char *s) { return QCoreApplication::translate("fhmi", s); }

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}

bool isStrictInt(const QJsonValue &value)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble();
    return std::isfinite(d) && d == std::floor(d);
}

QString stripAsciiWhitespace(const QString &value)
{
    QString out;
    out.reserve(value.size());
    for (const QChar ch : value) {
        if (ch.unicode() <= 0x20) {
            continue;
        }
        out.append(ch.toLower());
    }
    return out;
}

bool containsForbiddenUriScheme(const QString &value)
{
    const QString compact = stripAsciiWhitespace(value);
    const QString lower = value.toLower();
    static const QStringList forbidden = {
        QStringLiteral("http:"),       QStringLiteral("https:"), QStringLiteral("javascript:"),
        QStringLiteral("data:"),       QStringLiteral("file:"),  QStringLiteral("//"),
    };
    for (const QString &token : forbidden) {
        if (compact.contains(token) || lower.contains(token)) {
            return true;
        }
    }
    return false;
}

bool hasExternalUrlFunction(const QString &value)
{
    static const QRegularExpression urlRe(QStringLiteral(R"(url\s*\(\s*['"]?([^)'"\s]+))"),
                                          QRegularExpression::CaseInsensitiveOption);
    auto it = urlRe.globalMatch(value);
    while (it.hasNext()) {
        const QString target = it.next().captured(1).trimmed();
        if (!target.startsWith(QLatin1Char('#'))) {
            return true;
        }
    }
    return false;
}

bool hasForbiddenStyleContent(const QString &value)
{
    QString noComments;
    noComments.reserve(value.size());
    for (qsizetype i = 0; i < value.size();) {
        if (i + 1 < value.size() && value.at(i) == QLatin1Char('/') && value.at(i + 1) == QLatin1Char('*')) {
            const qsizetype end = value.indexOf(QLatin1String("*/"), i + 2);
            if (end < 0) {
                break;
            }
            i = end + 2;
            continue;
        }
        noComments.append(value.at(i));
        ++i;
    }

    QString decoded;
    decoded.reserve(noComments.size());
    QString stripped;
    stripped.reserve(noComments.size());
    for (qsizetype i = 0; i < noComments.size();) {
        const QChar ch = noComments.at(i);
        if (ch == QLatin1Char('\\')) {
            ++i;
            if (i >= noComments.size()) {
                break;
            }
            const qsizetype hexStart = i;
            qsizetype hexLen = 0;
            while (i < noComments.size() && hexLen < 6) {
                const QChar h = noComments.at(i);
                const bool isHex = (h >= QLatin1Char('0') && h <= QLatin1Char('9')) ||
                                   (h >= QLatin1Char('a') && h <= QLatin1Char('f')) ||
                                   (h >= QLatin1Char('A') && h <= QLatin1Char('F'));
                if (!isHex) {
                    break;
                }
                ++i;
                ++hexLen;
            }
            if (hexLen > 0) {
                bool ok = false;
                const uint code = QStringView(noComments).mid(hexStart, hexLen).toUInt(&ok, 16);
                if (ok && code > 0 && code <= 0xFFFF) {
                    decoded.append(QChar(static_cast<ushort>(code)));
                }
                if (i < noComments.size() && noComments.at(i).unicode() <= 0x20) {
                    ++i;
                }
            } else {
                decoded.append(noComments.at(i));
                stripped.append(noComments.at(i));
                ++i;
            }
            continue;
        }
        decoded.append(ch);
        stripped.append(ch);
        ++i;
    }

    const auto containsBlocked = [](const QString &text) {
        const QString compact = stripAsciiWhitespace(text);
        return compact.contains(QLatin1String("url")) || compact.contains(QLatin1String("@import")) ||
               compact.contains(QLatin1String("expression"));
    };
    return containsBlocked(decoded) || containsBlocked(stripped);
}

bool isWindowsReservedDeviceName(QStringView segment)
{
    const QString lower = segment.toString().toLower();
    if (lower == QLatin1String("con") || lower == QLatin1String("prn") || lower == QLatin1String("aux") ||
        lower == QLatin1String("nul")) {
        return true;
    }
    if (lower.size() == 4 && (lower.startsWith(QLatin1String("com")) || lower.startsWith(QLatin1String("lpt")))) {
        const QChar digit = lower.at(3);
        return digit >= QLatin1Char('1') && digit <= QLatin1Char('9');
    }
    return false;
}

bool isSameFilesystemPath(const QString &a, const QString &b)
{
    const QFileInfo ia(a);
    const QFileInfo ib(b);
    const QString ca = ia.canonicalFilePath();
    const QString cb = ib.canonicalFilePath();
    if (!ca.isEmpty() && !cb.isEmpty()) {
        return ca == cb;
    }
    return ia.absoluteFilePath() == ib.absoluteFilePath();
}

} // namespace

bool isValidPackId(QStringView packId)
{
    if (packId.isEmpty() || packId.size() > SvgWidgetPackRegistry::MaxPackIdLength) {
        return false;
    }
    static const QRegularExpression re(QStringLiteral(R"(^[a-z][a-z0-9_-]*(\.[a-z][a-z0-9_-]*)+$)"));
    if (!re.matchView(packId).hasMatch()) {
        return false;
    }
    qsizetype start = 0;
    while (start <= packId.size()) {
        const qsizetype dot = packId.indexOf(u'.', start);
        const QStringView segment = dot < 0 ? packId.mid(start) : packId.mid(start, dot - start);
        if (isWindowsReservedDeviceName(segment)) {
            return false;
        }
        if (dot < 0) {
            break;
        }
        start = dot + 1;
    }
    return true;
}

bool isValidLocalWidgetType(QStringView localType)
{
    if (localType.isEmpty() || localType.size() > SvgWidgetPackRegistry::MaxLocalTypeLength) {
        return false;
    }
    static const QRegularExpression re(QStringLiteral(R"(^[A-Z][A-Za-z0-9]*$)"));
    return re.matchView(localType).hasMatch();
}

bool isExtensionPackWidgetType(QStringView typeName)
{
    const qsizetype dot = typeName.lastIndexOf(u'.');
    if (dot <= 0 || dot + 1 >= typeName.size()) {
        return false;
    }
    return isValidPackId(typeName.left(dot)) && isValidLocalWidgetType(typeName.mid(dot + 1));
}

QString packIdFromWidgetType(QStringView typeName)
{
    if (!isExtensionPackWidgetType(typeName)) {
        return {};
    }
    const qsizetype dot = typeName.lastIndexOf(u'.');
    return dot > 0 ? typeName.left(dot).toString() : QString();
}

QString localWidgetTypeFromType(QStringView typeName)
{
    if (!isExtensionPackWidgetType(typeName)) {
        return {};
    }
    const qsizetype dot = typeName.lastIndexOf(u'.');
    return dot >= 0 ? typeName.mid(dot + 1).toString() : QString();
}

void internMissingPackPlaceholders(const QJsonArray &widgets)
{
    const auto &packRegistry = SvgWidgetPackRegistry::instance();
    auto &widgetRegistry = WidgetRegistry::mutableInstance();
    for (const QJsonValue &value : widgets) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject item = value.toObject();
        const QString type = item.value(QStringLiteral("type")).toString();
        if (isExtensionPackWidgetType(type) && !packRegistry.hasWidgetType(type)) {
            widgetRegistry.internMissingPackPlaceholder(type);
        }
        const QJsonValue children = item.value(QStringLiteral("children"));
        if (children.isArray()) {
            internMissingPackPlaceholders(children.toArray());
        }
    }
}

bool validatePackSvg(const QString &svg, QString *error)
{
    if (svg.trimmed().isEmpty()) {
        return fail(error, tr("SVG 模板不能为空"));
    }
    if (svg.toUtf8().size() > SvgWidgetPackRegistry::MaxSvgBytes) {
        return fail(error, tr("SVG 模板大小超过上限（256 KiB）"));
    }
    if (svg.contains(QLatin1String("<!DOCTYPE"), Qt::CaseInsensitive) ||
        svg.contains(QLatin1String("<!ENTITY"), Qt::CaseInsensitive)) {
        return fail(error, tr("SVG 不允许包含 DOCTYPE 或实体声明"));
    }

    static const QSet<QString> allowedTags = {
        QStringLiteral("svg"),            QStringLiteral("g"),         QStringLiteral("path"),
        QStringLiteral("rect"),           QStringLiteral("circle"),    QStringLiteral("ellipse"),
        QStringLiteral("line"),           QStringLiteral("polyline"),  QStringLiteral("polygon"),
        QStringLiteral("text"),           QStringLiteral("tspan"),     QStringLiteral("defs"),
        QStringLiteral("lineargradient"), QStringLiteral("radialgradient"), QStringLiteral("stop"),
        QStringLiteral("clippath"),       QStringLiteral("mask"),      QStringLiteral("title"),
        QStringLiteral("desc"),
    };

    QXmlStreamReader reader(svg);
    int elementCount = 0;
    bool sawRoot = false;
    bool rootIsSvg = false;

    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::DTD) {
            return fail(error, tr("SVG 不允许包含 DTD 声明"));
        }
        if (token == QXmlStreamReader::ProcessingInstruction) {
            return fail(error, tr("SVG 不允许包含处理指令"));
        }
        if (token == QXmlStreamReader::EntityReference) {
            return fail(error, tr("SVG 不允许包含外部或自定义实体引用"));
        }
        if (token == QXmlStreamReader::StartElement) {
            ++elementCount;
            if (elementCount > SvgWidgetPackRegistry::MaxSvgElements) {
                return fail(error, tr("SVG 元素数量超过上限（2000）"));
            }
            const QString tag = reader.name().toString().toLower();
            if (!sawRoot) {
                sawRoot = true;
                rootIsSvg = (tag == QLatin1String("svg"));
                if (!rootIsSvg) {
                    return fail(error, tr("SVG 根节点必须是 <svg>"));
                }
            }
            if (!allowedTags.contains(tag)) {
                return fail(error, tr("SVG 包含不允许的元素：<%1>").arg(tag));
            }
            for (const auto &attr : reader.attributes()) {
                const QString name = attr.name().toString().toLower();
                const QString qualified = attr.qualifiedName().toString().toLower();
                const QString value = attr.value().toString();
                if (name.startsWith(QLatin1String("on")) || qualified.startsWith(QLatin1String("on"))) {
                    return fail(error, tr("SVG 包含禁止的事件属性：%1").arg(attr.qualifiedName().toString()));
                }
                const bool isHrefOrSrc = name == QLatin1String("href") || qualified == QLatin1String("xlink:href") ||
                                         name == QLatin1String("src");
                if (isHrefOrSrc) {
                    if (!value.trimmed().startsWith(QLatin1Char('#'))) {
                        return fail(
                            error,
                            tr("SVG 属性 %1 仅允许引用文档内 #id 资源").arg(attr.qualifiedName().toString()));
                    }
                    if (containsForbiddenUriScheme(value)) {
                        return fail(
                            error,
                            tr("SVG 属性 %1 包含禁止的外部或脚本引用").arg(attr.qualifiedName().toString()));
                    }
                } else if (name == QLatin1String("style")) {
                    if (hasForbiddenStyleContent(value) || containsForbiddenUriScheme(value)) {
                        return fail(error, tr("SVG style 属性包含禁止的表达式或外部引用"));
                    }
                } else if (hasExternalUrlFunction(value)) {
                    return fail(error,
                                tr("SVG 属性 %1 仅允许引用文档内 #id 资源").arg(attr.qualifiedName().toString()));
                }
            }
        }
    }

    if (reader.hasError()) {
        return fail(error, tr("SVG XML 语法错误：%1").arg(reader.errorString()));
    }
    if (!sawRoot || !rootIsSvg) {
        return fail(error, tr("SVG 缺少有效的 <svg> 根节点"));
    }
    return true;
}

SvgWidgetPackRegistry &SvgWidgetPackRegistry::instance()
{
    static SvgWidgetPackRegistry registry;
    return registry;
}

bool SvgWidgetPackRegistry::validatePackBytes(const QByteArray &raw, const QString &filePath,
                                              const QString &sourceTier, WidgetPackInfo *infoOut, QString *error)
{
    LoadedPack parsed;
    if (!parsePackBytes(raw, filePath, sourceTier, &parsed, error)) {
        return false;
    }
    if (infoOut) {
        *infoOut = std::move(parsed.info);
    }
    return true;
}

QString SvgWidgetPackRegistry::userPackDir() const
{
    QMutexLocker locker(&m_mutex);
    if (m_hasUserDirOverride) {
        return m_userPackDirOverride;
    }
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!base.isEmpty()) {
        return QDir(base).filePath(QStringLiteral("FluentHMI/widget-packs"));
    }
    return QDir(QDir::tempPath()).filePath(QStringLiteral("FluentHMI/widget-packs"));
}

QStringList SvgWidgetPackRegistry::bundledPackDirs() const
{
    QMutexLocker locker(&m_mutex);
    QStringList dirs;
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        dirs.append(QDir(appDir).filePath(QStringLiteral("widget-packs")));
        dirs.append(QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/widget-packs")));
    }
    return dirs;
}

QString SvgWidgetPackRegistry::projectPackDir(const QString &projectPathOrDir) const
{
    QMutexLocker locker(&m_mutex);
    if (projectPathOrDir.trimmed().isEmpty()) {
        return {};
    }
    const QFileInfo info(projectPathOrDir);
    const QString dirPath = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    return dirPath.isEmpty() ? QString() : QDir(dirPath).filePath(QStringLiteral("widget-packs"));
}

QString SvgWidgetPackRegistry::activeProjectDir() const
{
    QMutexLocker locker(&m_mutex);
    return m_activeProjectDir;
}

void SvgWidgetPackRegistry::setUserPackDirForTest(const QString &dir)
{
    QMutexLocker locker(&m_mutex);
    m_hasUserDirOverride = true;
    m_userPackDirOverride = dir;
    m_defaultsDiscovered = false;
}

void SvgWidgetPackRegistry::clearUserPackDirForTest()
{
    QMutexLocker locker(&m_mutex);
    m_hasUserDirOverride = false;
    m_userPackDirOverride.clear();
    m_defaultsDiscovered = false;
}

void SvgWidgetPackRegistry::scanDirectoryIntoTier(const QString &dirPath, const QString &sourceTier,
                                                  QHash<QString, LoadedPack> &tierMap)
{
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
        LoadedPack parsed;
        QString err;
        if (parsePackFile(entry.absoluteFilePath(), sourceTier, &parsed, &err)) {
            tierMap.insert(parsed.info.packId, std::move(parsed));
        }
    }
}

void SvgWidgetPackRegistry::discoverDefaultPacks()
{
    QMutexLocker locker(&m_mutex);
    m_userPacks.clear();
    m_bundledPacks.clear();

    scanDirectoryIntoTier(userPackDir(), QStringLiteral("user"), m_userPacks);
    for (const QString &dirPath : bundledPackDirs()) {
        scanDirectoryIntoTier(dirPath, QStringLiteral("bundled"), m_bundledPacks);
    }

    m_defaultsDiscovered = true;
    syncEffectivePacks();
}

void SvgWidgetPackRegistry::discoverPacksForProjectDir(const QString &projectDir)
{
    QMutexLocker locker(&m_mutex);
    if (!m_defaultsDiscovered) {
        discoverDefaultPacks();
    }
    m_projectPacks.clear();
    m_activeProjectDir = projectDir.trimmed().isEmpty() ? QString() : QFileInfo(projectDir).absoluteFilePath();
    if (!m_activeProjectDir.isEmpty()) {
        scanDirectoryIntoTier(QDir(m_activeProjectDir).filePath(QStringLiteral("widget-packs")),
                              QStringLiteral("project"), m_projectPacks);
    }
    syncEffectivePacks();
}

void SvgWidgetPackRegistry::discoverPacksForProjectPath(const QString &projectFilePath)
{
    QMutexLocker locker(&m_mutex);
    if (projectFilePath.trimmed().isEmpty()) {
        discoverPacksForProjectDir({});
        return;
    }
    const QFileInfo info(projectFilePath);
    discoverPacksForProjectDir(info.isDir() ? info.absoluteFilePath() : info.absolutePath());
}

bool SvgWidgetPackRegistry::parsePackJson(const QJsonObject &root, const QString &filePath, const QString &sourceTier,
                                          LoadedPack *out, QString *error)
{
    const QJsonValue fmtVal = root.value(QStringLiteral("formatVersion"));
    if (!isStrictInt(fmtVal) || fmtVal.toInt() != FormatVersion) {
        return fail(error, tr("扩展包 formatVersion 必须是 %1").arg(FormatVersion));
    }

    const QString packId = root.value(QStringLiteral("packId")).toString().trimmed();
    if (!isValidPackId(packId)) {
        return fail(error, tr("扩展包 packId 无效：%1（需为至少两段小写标识，如 acme.vision）").arg(packId));
    }

    const QJsonValue nameVal = root.value(QStringLiteral("name"));
    const QString name = nameVal.isString() ? nameVal.toString().trimmed() : QString();
    if (name.isEmpty()) {
        return fail(error, tr("扩展包 %1 缺少有效的名称 name").arg(packId));
    }
    const QString nameEn = root.value(QStringLiteral("nameEn")).toString().trimmed();
    const QString version = root.value(QStringLiteral("version")).toString(QStringLiteral("1.0.0")).trimmed();
    const QString author = root.value(QStringLiteral("author")).toString().trimmed();
    const QString description = root.value(QStringLiteral("description")).toString().trimmed();
    if (name.size() > MaxFieldLength || nameEn.size() > MaxFieldLength || version.size() > MaxFieldLength ||
        author.size() > MaxFieldLength || description.size() > MaxFieldLength) {
        return fail(error, tr("扩展包 %1 元数据字段长度超过上限（%2 字符）").arg(packId).arg(MaxFieldLength));
    }

    const QJsonValue widgetsVal = root.value(QStringLiteral("widgets"));
    if (!widgetsVal.isArray() || widgetsVal.toArray().isEmpty()) {
        return fail(error, tr("扩展包 %1 的 widgets 必须是非空数组").arg(packId));
    }
    const QJsonArray widgets = widgetsVal.toArray();
    if (widgets.size() > MaxWidgetsPerPack) {
        return fail(error, tr("扩展包 %1 的控件数量超过上限（%2）").arg(packId).arg(MaxWidgetsPerPack));
    }

    static const QSet<QString> allowedGroups = {
        QStringLiteral("equipment"), QStringLiteral("instrument"), QStringLiteral("automotive"),
        QStringLiteral("diy"),       QStringLiteral("embedded"),
    };
    static const QSet<QString> allowedModes = {
        QStringLiteral("number"), QStringLiteral("state"), QStringLiteral("bits"),
        QStringLiteral("flags"),  QStringLiteral("byte"),  QStringLiteral("word"),
    };

    LoadedPack pack;
    pack.info.packId = packId;
    pack.info.name = name;
    pack.info.nameEn = nameEn;
    pack.info.version = version;
    pack.info.author = author;
    pack.info.description = description;
    pack.info.filePath = filePath;
    pack.info.sourceTier = sourceTier;

    QSet<QString> seenTypes;
    for (qsizetype i = 0; i < widgets.size(); ++i) {
        if (!widgets.at(i).isObject()) {
            return fail(error, tr("扩展包 %1 第 %2 个控件定义必须是对象").arg(packId).arg(i + 1));
        }
        QJsonObject def = widgets.at(i).toObject();
        const QString rawType = def.value(QStringLiteral("type")).toString().trimmed();
        QString qualifiedType;
        if (isValidLocalWidgetType(rawType)) {
            qualifiedType = packId + QLatin1Char('.') + rawType;
        } else if (isExtensionPackWidgetType(rawType) && packIdFromWidgetType(rawType) == packId) {
            qualifiedType = rawType;
        } else {
            return fail(error, tr("扩展包 %1 的控件类型无效：%2").arg(packId, rawType));
        }
        if (seenTypes.contains(qualifiedType)) {
            return fail(error, tr("扩展包 %1 包含重复的控件类型：%2").arg(packId, qualifiedType));
        }
        seenTypes.insert(qualifiedType);

        const QString widgetName = def.value(QStringLiteral("name")).toString().trimmed();
        const QString widgetNameEn = def.value(QStringLiteral("en")).toString().trimmed();
        const QString widgetUnit = def.value(QStringLiteral("unit")).toString().trimmed();
        if (widgetName.size() > MaxFieldLength || widgetNameEn.size() > MaxFieldLength ||
            widgetUnit.size() > MaxFieldLength) {
            return fail(error, tr("控件 %1 字段长度超过上限（%2 字符）").arg(qualifiedType).arg(MaxFieldLength));
        }

        const QString group = def.value(QStringLiteral("group")).toString(QStringLiteral("instrument")).trimmed();
        if (!allowedGroups.contains(group)) {
            return fail(error, tr("控件 %1 的分组 group 无效：%2").arg(qualifiedType, group));
        }
        const QString mode = def.value(QStringLiteral("mode")).toString(QStringLiteral("number")).trimmed();
        if (!allowedModes.contains(mode)) {
            return fail(error, tr("控件 %1 的数据模式 mode 无效：%2").arg(qualifiedType, mode));
        }
        if ((mode == QLatin1String("state") || mode == QLatin1String("bits")) &&
            def.value(QStringLiteral("states")).toArray().isEmpty()) {
            return fail(error, tr("控件 %1 在 %2 模式下必须提供非空 states 列表").arg(qualifiedType, mode));
        }
        if (mode == QLatin1String("flags") && def.value(QStringLiteral("flags")).toArray().isEmpty()) {
            return fail(error, tr("控件 %1 在 flags 模式下必须提供非空 flags 列表").arg(qualifiedType));
        }

        const QJsonValue svgVal = def.value(QStringLiteral("svg"));
        if (!svgVal.isString()) {
            return fail(error, tr("控件 %1 缺少有效的 svg 字段").arg(qualifiedType));
        }
        QString svgError;
        if (!validatePackSvg(svgVal.toString(), &svgError)) {
            return fail(error, tr("控件 %1 SVG 校验失败：%2").arg(qualifiedType, svgError));
        }
        if (def.contains(QStringLiteral("itemSvg"))) {
            const QJsonValue itemSvgVal = def.value(QStringLiteral("itemSvg"));
            if (!itemSvgVal.isString() || !validatePackSvg(itemSvgVal.toString(), &svgError)) {
                return fail(error, tr("控件 %1 itemSvg 校验失败：%2").arg(qualifiedType, svgError));
            }
        }
        if (def.contains(QStringLiteral("size"))) {
            const QJsonValue sizeVal = def.value(QStringLiteral("size"));
            if (!sizeVal.isArray() || sizeVal.toArray().size() != 2 || !isStrictInt(sizeVal.toArray().at(0)) ||
                !isStrictInt(sizeVal.toArray().at(1)) || sizeVal.toArray().at(0).toInt() < 40 ||
                sizeVal.toArray().at(1).toInt() < 40) {
                return fail(error, tr("控件 %1 的 size 必须是两个不小于 40 的整数").arg(qualifiedType));
            }
        }
        if (def.contains(QStringLiteral("slots"))) {
            const QJsonValue slotsVal = def.value(QStringLiteral("slots"));
            if (!slotsVal.isObject()) {
                return fail(error, tr("控件 %1 的 slots 必须是对象").arg(qualifiedType));
            }
            if (slotsVal.toObject().size() > MaxSlotsPerWidget) {
                return fail(error, tr("控件 %1 的 slots 数量超过上限（%2）").arg(qualifiedType).arg(MaxSlotsPerWidget));
            }
        }

        def.insert(QStringLiteral("type"), qualifiedType);
        def.insert(QStringLiteral("packId"), packId);
        def.insert(QStringLiteral("group"), group);
        def.insert(QStringLiteral("mode"), mode);
        if (widgetName.isEmpty()) {
            def.insert(QStringLiteral("name"), localWidgetTypeFromType(qualifiedType));
        }
        if (!def.contains(QStringLiteral("statesEn")) && def.contains(QStringLiteral("states"))) {
            def.insert(QStringLiteral("statesEn"), def.value(QStringLiteral("states")));
        }
        if (!def.contains(QStringLiteral("flagsEn")) && def.contains(QStringLiteral("flags"))) {
            def.insert(QStringLiteral("flagsEn"), def.value(QStringLiteral("flags")));
        }
        if (!def.contains(QStringLiteral("clearLabelEn")) && def.contains(QStringLiteral("clearLabel"))) {
            def.insert(QStringLiteral("clearLabelEn"), def.value(QStringLiteral("clearLabel")));
        }
        if (mode == QLatin1String("flags")) {
            const QJsonValue maxVal = def.value(QStringLiteral("maximum"));
            const qsizetype flagCount = def.value(QStringLiteral("flags")).toArray().size();
            if ((maxVal.isUndefined() || maxVal.isNull()) && flagCount >= 1 && flagCount <= 31) {
                const int n = int(flagCount);
                const int derivedMax = (n == 31) ? std::numeric_limits<int>::max() : ((1 << n) - 1);
                def.insert(QStringLiteral("maximum"), derivedMax);
            }
        }

        WidgetMeta meta = buildIndustrialWidgetMeta(def);
        pack.info.widgetTypes.append(qualifiedType);
        pack.definitions.insert(qualifiedType, def);
        pack.metas.append(std::move(meta));
    }

    if (out) {
        *out = std::move(pack);
    }
    return true;
}

bool SvgWidgetPackRegistry::parsePackBytes(const QByteArray &raw, const QString &filePath, const QString &sourceTier,
                                           LoadedPack *out, QString *error)
{
    if (raw.size() > MaxPackFileBytes) {
        return fail(error, tr("扩展包文件超过上限（4 MiB）：%1").arg(QDir::toNativeSeparators(filePath)));
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error, tr("扩展包 JSON 格式错误：%1").arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return fail(error, tr("扩展包根节点必须是 JSON 对象"));
    }
    return parsePackJson(doc.object(), filePath, sourceTier, out, error);
}

bool SvgWidgetPackRegistry::parsePackFile(const QString &path, const QString &sourceTier, LoadedPack *out,
                                          QString *error)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return fail(error, tr("找不到扩展包文件：%1").arg(QDir::toNativeSeparators(path)));
    }
    if (info.size() > MaxPackFileBytes) {
        return fail(error, tr("扩展包文件超过上限（4 MiB）：%1").arg(QDir::toNativeSeparators(path)));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, tr("无法读取扩展包 %1：%2").arg(QDir::toNativeSeparators(path), file.errorString()));
    }
    const QByteArray raw = file.read(MaxPackFileBytes + 1);
    return parsePackBytes(raw, info.absoluteFilePath(), sourceTier, out, error);
}

QHash<QString, SvgWidgetPackRegistry::LoadedPack> &SvgWidgetPackRegistry::tierMapFor(const QString &sourceTier)
{
    if (sourceTier == QLatin1String("user")) {
        return m_userPacks;
    }
    if (sourceTier == QLatin1String("bundled")) {
        return m_bundledPacks;
    }
    if (sourceTier == QLatin1String("project")) {
        return m_projectPacks;
    }
    return m_explicitPacks;
}

void SvgWidgetPackRegistry::syncEffectivePacks()
{
    QHash<QString, LoadedPack> nextEffective;
    const auto merge = [&nextEffective](const QHash<QString, LoadedPack> &tier) {
        for (auto it = tier.constBegin(); it != tier.constEnd(); ++it) {
            nextEffective.insert(it.key(), it.value());
        }
    };
    merge(m_userPacks);
    merge(m_bundledPacks);
    merge(m_projectPacks);
    merge(m_explicitPacks);

    auto &registry = WidgetRegistry::mutableInstance();
    for (auto it = m_effectivePacks.constBegin(); it != m_effectivePacks.constEnd(); ++it) {
        if (!nextEffective.contains(it.key())) {
            registry.removePackWidgets(it.key());
        }
    }

    QHash<QString, QJsonObject> nextDefs;
    for (auto it = nextEffective.constBegin(); it != nextEffective.constEnd(); ++it) {
        const auto prevIt = m_effectivePacks.constFind(it.key());
        if (prevIt != m_effectivePacks.constEnd() && prevIt->info.widgetTypes != it->info.widgetTypes) {
            registry.removePackWidgets(it.key());
        }
        for (const WidgetMeta &meta : it->metas) {
            registry.registerOrUpdatePackWidget(meta);
        }
        for (auto defIt = it->definitions.constBegin(); defIt != it->definitions.constEnd(); ++defIt) {
            nextDefs.insert(defIt.key(), defIt.value());
        }
    }

    m_effectivePacks = std::move(nextEffective);
    m_effectiveDefinitions = std::move(nextDefs);
}

bool SvgWidgetPackRegistry::loadPackFile(const QString &path, const QString &sourceTier, QString *error)
{
    QMutexLocker locker(&m_mutex);
    LoadedPack parsed;
    if (!parsePackFile(path, sourceTier, &parsed, error)) {
        return false;
    }
    tierMapFor(sourceTier).insert(parsed.info.packId, std::move(parsed));
    syncEffectivePacks();
    return true;
}

bool SvgWidgetPackRegistry::loadPackJson(const QJsonObject &root, const QString &filePath, const QString &sourceTier,
                                         QString *error)
{
    QMutexLocker locker(&m_mutex);
    LoadedPack parsed;
    if (!parsePackJson(root, filePath, sourceTier, &parsed, error)) {
        return false;
    }
    tierMapFor(sourceTier).insert(parsed.info.packId, std::move(parsed));
    syncEffectivePacks();
    return true;
}

bool SvgWidgetPackRegistry::installPackFile(const QString &srcPath, const QString &targetDir, QString *installedPath,
                                            QString *error)
{
    QMutexLocker locker(&m_mutex);
    if (targetDir.trimmed().isEmpty()) {
        return fail(error, tr("扩展包安装目录不能为空"));
    }
    const QFileInfo srcInfo(srcPath);
    if (!srcInfo.exists() || !srcInfo.isFile()) {
        return fail(error, tr("找不到扩展包文件：%1").arg(QDir::toNativeSeparators(srcPath)));
    }
    if (srcInfo.size() > MaxPackFileBytes) {
        return fail(error, tr("扩展包文件超过上限（4 MiB）：%1").arg(QDir::toNativeSeparators(srcPath)));
    }

    QFile srcFile(srcPath);
    if (!srcFile.open(QIODevice::ReadOnly)) {
        return fail(error, tr("无法读取扩展包 %1：%2").arg(QDir::toNativeSeparators(srcPath), srcFile.errorString()));
    }
    const QByteArray bytes = srcFile.read(MaxPackFileBytes + 1);
    srcFile.close();

    QString tier = QStringLiteral("file");
    const QString absTarget = QFileInfo(targetDir).absoluteFilePath();
    if (!userPackDir().isEmpty() && absTarget == QFileInfo(userPackDir()).absoluteFilePath()) {
        tier = QStringLiteral("user");
    } else if (!m_activeProjectDir.isEmpty() &&
               absTarget == QFileInfo(QDir(m_activeProjectDir).filePath(QStringLiteral("widget-packs")))
                                .absoluteFilePath()) {
        tier = QStringLiteral("project");
    }

    LoadedPack parsed;
    if (!parsePackBytes(bytes, srcInfo.absoluteFilePath(), tier, &parsed, error)) {
        return false;
    }

    QDir dir(absTarget);
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        return fail(error, tr("无法创建扩展包目录：%1").arg(QDir::toNativeSeparators(absTarget)));
    }
    const QString destPath = dir.filePath(parsed.info.packId + QStringLiteral(".fhmipack"));
    QSaveFile destFile(destPath);
    if (!destFile.open(QIODevice::WriteOnly)) {
        return fail(error, tr("无法写入扩展包 %1：%2").arg(QDir::toNativeSeparators(destPath), destFile.errorString()));
    }
    if (destFile.write(bytes) != bytes.size() || !destFile.commit()) {
        return fail(error, tr("保存扩展包失败：%1").arg(destFile.errorString()));
    }

    // Deduplicate any other .fhmipack file in targetDir carrying the same packId under a different filename.
    const QFileInfoList existing =
        dir.entryInfoList({QStringLiteral("*.fhmipack")}, QDir::Files | QDir::Readable, QDir::Name);
    for (const QFileInfo &entry : existing) {
        const QString entryPath = entry.absoluteFilePath();
        if (isSameFilesystemPath(entryPath, destPath)) {
            continue;
        }
        QFile other(entryPath);
        if (!other.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray otherRaw = other.read(MaxPackFileBytes + 1);
        other.close();
        if (otherRaw.size() > MaxPackFileBytes) {
            continue;
        }
        const QJsonDocument otherDoc = QJsonDocument::fromJson(otherRaw);
        if (otherDoc.isObject() &&
            otherDoc.object().value(QStringLiteral("packId")).toString().trimmed() == parsed.info.packId) {
            QFile::remove(entryPath);
        }
    }

    parsed.info.filePath = QFileInfo(destPath).absoluteFilePath();
    tierMapFor(tier).insert(parsed.info.packId, std::move(parsed));
    syncEffectivePacks();
    if (installedPath) {
        *installedPath = destPath;
    }
    return true;
}

bool SvgWidgetPackRegistry::removePack(const QString &packId, bool deleteFile, QString *error)
{
    QMutexLocker locker(&m_mutex);
    const auto it = m_effectivePacks.constFind(packId);
    if (it == m_effectivePacks.constEnd()) {
        return fail(error, tr("未找到已安装的扩展包：%1").arg(packId));
    }
    const QString filePath = it->info.filePath;
    const QString tier = it->info.sourceTier;
    if (deleteFile && !filePath.isEmpty() && QFile::exists(filePath)) {
        if (!QFile::remove(filePath)) {
            return fail(error, tr("无法删除扩展包文件：%1").arg(QDir::toNativeSeparators(filePath)));
        }
    }
    tierMapFor(tier).remove(packId);
    syncEffectivePacks();
    return true;
}

QList<WidgetPackInfo> SvgWidgetPackRegistry::installedPacks() const
{
    QMutexLocker locker(&m_mutex);
    QList<WidgetPackInfo> result;
    result.reserve(m_effectivePacks.size());
    for (auto it = m_effectivePacks.constBegin(); it != m_effectivePacks.constEnd(); ++it) {
        result.append(it->info);
    }
    std::sort(result.begin(), result.end(),
              [](const WidgetPackInfo &a, const WidgetPackInfo &b) { return a.packId < b.packId; });
    return result;
}

std::optional<WidgetPackInfo> SvgWidgetPackRegistry::findPack(const QString &packId) const
{
    QMutexLocker locker(&m_mutex);
    const auto it = m_effectivePacks.constFind(packId);
    if (it == m_effectivePacks.constEnd()) {
        return std::nullopt;
    }
    return it->info;
}

QJsonObject SvgWidgetPackRegistry::widgetDefinition(const QString &typeName) const
{
    QMutexLocker locker(&m_mutex);
    return m_effectiveDefinitions.value(typeName);
}

bool SvgWidgetPackRegistry::hasWidgetType(const QString &typeName) const
{
    QMutexLocker locker(&m_mutex);
    return m_effectiveDefinitions.contains(typeName);
}

void SvgWidgetPackRegistry::clearDynamicPacksForTest()
{
    QMutexLocker locker(&m_mutex);
    m_defaultsDiscovered = false;
    m_activeProjectDir.clear();
    m_userPacks.clear();
    m_bundledPacks.clear();
    m_projectPacks.clear();
    m_explicitPacks.clear();
    m_effectivePacks.clear();
    m_effectiveDefinitions.clear();
    WidgetRegistry::mutableInstance().clearPackWidgets();
}

QString SvgWidgetPackRegistry::starterPackTemplateJson()
{
    const QJsonObject sampleWidget{
        {QStringLiteral("type"), QStringLiteral("RingLight")},
        {QStringLiteral("name"), QStringLiteral("环形光源")}, // i18n: ignore
        {QStringLiteral("en"), QStringLiteral("Ring light")},
        {QStringLiteral("group"), QStringLiteral("equipment")},
        {QStringLiteral("mode"), QStringLiteral("state")},
        {QStringLiteral("value"), 1},
        {QStringLiteral("states"), QJsonArray{QStringLiteral("关闭"), QStringLiteral("常亮"), QStringLiteral("频闪")}}, // i18n: ignore
        {QStringLiteral("statesEn"), QJsonArray{QStringLiteral("Off"), QStringLiteral("On"), QStringLiteral("Strobe")}},
        {QStringLiteral("size"), QJsonArray{160, 140}},
        {QStringLiteral("slots"),
         QJsonObject{{QStringLiteral("onState"), QJsonArray{QStringLiteral("state1"), 0, 1}},
                     {QStringLiteral("strobeState"), QJsonArray{QStringLiteral("state2"), 0, 1}}}},
        {QStringLiteral("svg"),
         QStringLiteral(
             "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"160\" height=\"120\" viewBox=\"0 0 160 120\">"
             "<circle cx=\"80\" cy=\"60\" r=\"42\" fill=\"{{body}}\" stroke=\"{{edge}}\" stroke-width=\"3\"/>"
             "<circle cx=\"80\" cy=\"60\" r=\"24\" fill=\"{{surface}}\" stroke=\"{{muted}}\" stroke-width=\"2\"/>"
             "<g opacity=\"{{onState}}\">"
             "<circle cx=\"80\" cy=\"60\" r=\"33\" fill=\"none\" stroke=\"{{accent}}\" stroke-width=\"8\"/>"
             "</g>"
             "<g opacity=\"{{strobeState}}\">"
             "<circle cx=\"80\" cy=\"60\" r=\"33\" fill=\"none\" stroke=\"{{warm}}\" stroke-width=\"8\" "
             "stroke-dasharray=\"10 6\"/>"
             "</g>"
             "</svg>")},
    };

    const QJsonObject root{
        {QStringLiteral("formatVersion"), FormatVersion},
        {QStringLiteral("packId"), QStringLiteral("acme.vision")},
        {QStringLiteral("name"), QStringLiteral("自定义视觉工位扩展包")}, // i18n: ignore
        {QStringLiteral("nameEn"), QStringLiteral("Custom Vision Station Pack")},
        {QStringLiteral("version"), QStringLiteral("1.0.0")},
        {QStringLiteral("author"), QStringLiteral("FluentHMI")},
        {QStringLiteral("description"), QStringLiteral("Declarative SVG widget pack starter template")},
        {QStringLiteral("widgets"), QJsonArray{sampleWidget}},
    };

    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

} // namespace fhmi
