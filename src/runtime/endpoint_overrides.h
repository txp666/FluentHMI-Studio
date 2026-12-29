#pragma once

#include "core/project.h"

#include <QtCore/QJsonObject>
#include <QtCore/QString>

namespace fhmi {

class RuntimeContext;

// Portable local endpoint override store keyed by deploymentId.
// Stored under <AppLocalDataLocation>/deployments/dep_<16-hex-sha256>/endpoints.local.json.
// Never persists passwords or other secret fields.
class EndpointOverrides
{
  public:
    static void setBaseDirForTest(const QString &dir);
    static QString baseDir();
    static QString safeDeploymentId(const QString &deploymentKey);
    static QString deploymentDataDir(const QString &deploymentKey);
    static QString filePath(const QString &deploymentKey);

    static QString readDeploymentIdFromDir(const QString &deploymentJsonDir);
    static QString storageIdentityKey(const Project &project, const QString &deploymentDir = {});
    static QString deploymentKey(const Project &project, const QString &deploymentJsonDir = {});
    static QString deploymentKey(const RuntimeContext *context);

    static QJsonObject loadCardOverride(const QString &deploymentKey, const QString &cardId);
    static bool saveCardOverride(const QString &deploymentKey, const QString &cardId, const QJsonObject &overrideObj);
    static bool clearAll(const QString &deploymentKey);

    static QJsonObject stripSecrets(const QJsonObject &obj);
};

} // namespace fhmi
