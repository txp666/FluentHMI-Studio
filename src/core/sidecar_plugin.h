#pragma once

#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QRecursiveMutex>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
#include <QtCore/QVariant>

#include <optional>

namespace fhmi {

struct SidecarPointDecl
{
    QString address;
    QString label;
    QString dataType = QStringLiteral("float64");
    QString access = QStringLiteral("RW");
    QString unit;
};

struct SidecarPluginInfo
{
    QString pluginId;
    QString name;
    QString nameEn;
    QString version;
    QString author;
    QString description;
    QString protocolVersion;
    QString entryType; // "python3" or "executable"
    QString entryCommand;
    QStringList entryArgs;
    QJsonObject platformCommands;
    QString defaultEndpoint;
    int defaultPeriodMs = 250;
    QString pluginDir;
    QString sourceTier; // "project", "bundled", "user", "explicit"
    QList<SidecarPointDecl> points;
};

struct SidecarPointBinding
{
    QString pluginId;
    QString address;
    QString dataType = QStringLiteral("float64");
    int periodMs = 0;
    QString access = QStringLiteral("RW");

    bool isWritable() const { return access != QLatin1String("R"); }
    QString key() const;
    bool operator==(const SidecarPointBinding &other) const;
    bool operator!=(const SidecarPointBinding &other) const { return !(*this == other); }
};

class SidecarPluginRegistry
{
  public:
    static constexpr int FormatVersion = 1;
    static constexpr qint64 MaxManifestBytes = 512 * 1024;
    static constexpr qint64 MaxPluginDirBytes = 64 * 1024 * 1024;
    static constexpr int MaxPluginFiles = 256;
    static constexpr int MaxPluginIdLength = 64;
    static constexpr int MaxFieldLength = 256;

    static SidecarPluginRegistry &instance();
    static bool isValidPluginId(QStringView pluginId);
    static bool validatePluginDir(const QString &dirPath, const QString &sourceTier = QStringLiteral("explicit"),
                                  SidecarPluginInfo *infoOut = nullptr, QString *error = nullptr);
    static bool resolveEntryExecutablePath(const SidecarPluginInfo &info, QString *resolvedPath,
                                           QString *error = nullptr);
    static bool writeStarterPluginTemplate(const QString &targetParentDir, const QString &pluginId,
                                           QString *createdDir = nullptr, QString *error = nullptr);

    QString userPluginDir() const;
    QStringList bundledPluginDirs() const;
    QString projectPluginDir(const QString &projectPathOrDir) const;
    QString activeProjectDir() const;

    void setUserPluginDirForTest(const QString &dir);
    void clearUserPluginDirForTest();

    void discoverDefaultPlugins();
    void discoverPluginsForProjectDir(const QString &projectDir);
    void discoverPluginsForProjectPath(const QString &projectFilePath);

    bool loadPluginDir(const QString &dirPath, const QString &sourceTier = QStringLiteral("explicit"),
                       QString *error = nullptr);
    bool installPluginDir(const QString &srcDir, const QString &targetPluginsDir, QString *installedDir = nullptr,
                          QString *error = nullptr);
    bool removePlugin(const QString &pluginId, bool deleteFiles = false, QString *error = nullptr);

    QList<SidecarPluginInfo> installedPlugins() const;
    std::optional<SidecarPluginInfo> findPlugin(const QString &pluginId) const;

    void clearDynamicPluginsForTest();

  private:
    SidecarPluginRegistry() = default;

    void scanDirectoryIntoTier(const QString &dirPath, const QString &sourceTier,
                               QHash<QString, SidecarPluginInfo> &tierMap);
    QHash<QString, SidecarPluginInfo> &tierMapFor(const QString &sourceTier);
    void syncEffectivePlugins();

    mutable QRecursiveMutex m_mutex;
    bool m_defaultsDiscovered = false;
    bool m_hasUserDirOverride = false;
    QString m_userPluginDirOverride;
    QString m_activeProjectDir;

    QHash<QString, SidecarPluginInfo> m_explicitPlugins;
    QHash<QString, SidecarPluginInfo> m_userPlugins;
    QHash<QString, SidecarPluginInfo> m_bundledPlugins;
    QHash<QString, SidecarPluginInfo> m_projectPlugins;
    QHash<QString, SidecarPluginInfo> m_effectivePlugins;
};

namespace SidecarPlugin {

struct Config
{
    QString pluginId;
    QString endpoint;
    QString optionsJson = QStringLiteral("{}");
    int periodMs = 250;
    int timeoutMs = 2000;
    bool autoConnect = false;
    bool autoReconnect = true;
    int reconnectIntervalMs = 2000;
};

QStringList dataTypes();
QStringList accessModes();
int integerBitWidth(QStringView dataType);
bool parseValueForType(const QVariant &raw, const QString &dataType, QVariant *out, QString *error = nullptr);

std::optional<Config> config(const QJsonObject &properties, QString *error = nullptr);
std::optional<SidecarPointBinding> point(const QJsonObject &object, QString *error = nullptr);
QJsonObject pointJson(const SidecarPointBinding &point);
QString writeValueProblem(const QJsonObject &properties, const QString &dataType, QStringView widgetType);

bool usesSidecarPlugin(const QJsonArray &widgets, const QJsonObject &logic = {});
bool validateWidgets(const QJsonArray &widgets, QString *error = nullptr, bool allowExternalReferences = false);

} // namespace SidecarPlugin

} // namespace fhmi
