#pragma once

#include "core/widget_meta.h"

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QRecursiveMutex>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>

#include <optional>

namespace fhmi {

bool isValidPackId(QStringView packId);
bool isValidLocalWidgetType(QStringView localType);
bool isExtensionPackWidgetType(QStringView typeName);
QString packIdFromWidgetType(QStringView typeName);
QString localWidgetTypeFromType(QStringView typeName);

bool validatePackSvg(const QString &svg, QString *error = nullptr);
void internMissingPackPlaceholders(const QJsonArray &widgets);

struct WidgetPackInfo
{
    QString packId;
    QString name;
    QString nameEn;
    QString version;
    QString author;
    QString description;
    QString filePath;
    QString sourceTier; // "project", "bundled", "user", "file"
    QStringList widgetTypes;
};

class SvgWidgetPackRegistry
{
  public:
    static constexpr int FormatVersion = 1;
    static constexpr qint64 MaxPackFileBytes = 4 * 1024 * 1024;
    static constexpr qint64 MaxSvgBytes = 256 * 1024;
    static constexpr int MaxSvgElements = 2000;
    static constexpr int MaxWidgetsPerPack = 128;
    static constexpr int MaxSlotsPerWidget = 64;
    static constexpr int MaxFieldLength = 256;
    static constexpr int MaxPackIdLength = 64;
    static constexpr int MaxLocalTypeLength = 64;

    static SvgWidgetPackRegistry &instance();
    static bool validatePackBytes(const QByteArray &raw, const QString &filePath = {},
                                  const QString &sourceTier = QStringLiteral("file"),
                                  WidgetPackInfo *infoOut = nullptr, QString *error = nullptr);

    QString userPackDir() const;
    QStringList bundledPackDirs() const;
    QString projectPackDir(const QString &projectPathOrDir) const;
    QString activeProjectDir() const;

    void setUserPackDirForTest(const QString &dir);
    void clearUserPackDirForTest();

    void discoverDefaultPacks();
    void discoverPacksForProjectDir(const QString &projectDir);
    void discoverPacksForProjectPath(const QString &projectFilePath);

    bool loadPackFile(const QString &path, const QString &sourceTier = QStringLiteral("file"),
                      QString *error = nullptr);
    bool loadPackJson(const QJsonObject &root, const QString &filePath, const QString &sourceTier,
                      QString *error = nullptr);
    bool installPackFile(const QString &srcPath, const QString &targetDir, QString *installedPath = nullptr,
                         QString *error = nullptr);
    bool removePack(const QString &packId, bool deleteFile = false, QString *error = nullptr);

    QList<WidgetPackInfo> installedPacks() const;
    std::optional<WidgetPackInfo> findPack(const QString &packId) const;
    QJsonObject widgetDefinition(const QString &typeName) const;
    bool hasWidgetType(const QString &typeName) const;

    void clearDynamicPacksForTest();

    static QString starterPackTemplateJson();

  private:
    SvgWidgetPackRegistry() = default;

    struct LoadedPack
    {
        WidgetPackInfo info;
        QHash<QString, QJsonObject> definitions;
        QList<WidgetMeta> metas;
    };

    static bool parsePackJson(const QJsonObject &root, const QString &filePath, const QString &sourceTier,
                              LoadedPack *out, QString *error);
    static bool parsePackBytes(const QByteArray &raw, const QString &filePath, const QString &sourceTier,
                               LoadedPack *out, QString *error);
    static bool parsePackFile(const QString &path, const QString &sourceTier, LoadedPack *out, QString *error);
    void scanDirectoryIntoTier(const QString &dirPath, const QString &sourceTier, QHash<QString, LoadedPack> &tierMap);
    QHash<QString, LoadedPack> &tierMapFor(const QString &sourceTier);
    void syncEffectivePacks();

    mutable QRecursiveMutex m_mutex;
    bool m_defaultsDiscovered = false;
    bool m_hasUserDirOverride = false;
    QString m_userPackDirOverride;
    QString m_activeProjectDir;

    QHash<QString, LoadedPack> m_userPacks;
    QHash<QString, LoadedPack> m_bundledPacks;
    QHash<QString, LoadedPack> m_projectPacks;
    QHash<QString, LoadedPack> m_explicitPacks;

    QHash<QString, LoadedPack> m_effectivePacks;
    QHash<QString, QJsonObject> m_effectiveDefinitions;
};

} // namespace fhmi
