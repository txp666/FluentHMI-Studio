#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>

#include <optional>

namespace fhmi {

enum class AccessRole
{
    Observer = 0,
    Operator = 1,
    Engineer = 2,
    Admin = 3,
};

QString roleToId(AccessRole role);
std::optional<AccessRole> roleFromId(QStringView id);
int roleRank(AccessRole role);
QString roleDisplayName(AccessRole role);

struct PinCredential
{
    static constexpr int DefaultIterations = 100000;
    static constexpr int MinIterations = 10000;
    static constexpr int MaxIterations = 1000000;
    static constexpr int SaltBytes = 16;
    static constexpr int HashBytes = 32;

    QString saltHex;
    QString hashHex;
    int iterations = DefaultIterations;

    bool isConfigured() const;

    bool operator==(const PinCredential &other) const
    {
        return saltHex == other.saltHex && hashHex == other.hashHex && iterations == other.iterations;
    }
    bool operator!=(const PinCredential &other) const { return !(*this == other); }
};

PinCredential hashPin(const QString &pin, int iterations = PinCredential::DefaultIterations);
bool verifyPin(const QString &pin, const PinCredential &cred);

struct AccessControlPolicy
{
    static constexpr int MinAutoLockMinutes = 0;
    static constexpr int MaxAutoLockMinutes = 480;

    bool enabled = false;
    AccessRole defaultRole = AccessRole::Operator;
    int autoLockMinutes = 5;
    bool lockConnectionConfig = true;
    QMap<AccessRole, PinCredential> rolePins;

    bool operator==(const AccessControlPolicy &other) const
    {
        return enabled == other.enabled && defaultRole == other.defaultRole &&
               autoLockMinutes == other.autoLockMinutes && lockConnectionConfig == other.lockConnectionConfig &&
               rolePins == other.rolePins;
    }
    bool operator!=(const AccessControlPolicy &other) const { return !(*this == other); }
};

struct KioskPolicy
{
    bool fullscreen = false;
    bool requirePinToExit = false;
    bool lockExternalProjectArg = false;
    bool singleInstance = true;

    bool operator==(const KioskPolicy &other) const
    {
        return fullscreen == other.fullscreen && requirePinToExit == other.requirePinToExit &&
               lockExternalProjectArg == other.lockExternalProjectArg && singleInstance == other.singleInstance;
    }
    bool operator!=(const KioskPolicy &other) const { return !(*this == other); }
};

struct DeploymentDefaults
{
    QString deploymentId;
    bool persistLocalEndpoints = true;
    bool autoStartDataRecorder = false;
    bool autoArmFaultRecorder = false;

    bool operator==(const DeploymentDefaults &other) const
    {
        return deploymentId == other.deploymentId && persistLocalEndpoints == other.persistLocalEndpoints &&
               autoStartDataRecorder == other.autoStartDataRecorder &&
               autoArmFaultRecorder == other.autoArmFaultRecorder;
    }
    bool operator!=(const DeploymentDefaults &other) const { return !(*this == other); }
};

struct RuntimePolicy
{
    AccessControlPolicy accessControl;
    KioskPolicy kiosk;
    DeploymentDefaults deployment;

    bool isDefault() const;
    QJsonObject toJson() const;
    static RuntimePolicy fromJson(const QJsonObject &obj);

    bool operator==(const RuntimePolicy &other) const
    {
        return accessControl == other.accessControl && kiosk == other.kiosk && deployment == other.deployment;
    }
    bool operator!=(const RuntimePolicy &other) const { return !(*this == other); }
};

QString runtimePolicyProblem(const QJsonObject &obj);
bool requiresAccessControlFeature(const RuntimePolicy &policy);

QStringList supportedRequiredFeatures();

namespace RequiredFeatures {
inline constexpr auto AccessControl = "runtime.accessControl.v1";
inline constexpr auto MultiAxisChart = "chart.multiAxis.v1";
inline constexpr auto XyPlotChart = "chart.xyPlot.v1";
inline constexpr const char *VisionView = "widget.visionView.v1";
inline constexpr const char *SvgWidgetPack = "widget.svgPack.v1";
inline constexpr const char *MitsubishiMc = "comm.mitsubishiMc.v1";
inline constexpr const char *Scpi = "comm.scpi.v1";
inline constexpr const char *SidecarPlugin = "comm.sidecarPlugin.v1";
inline constexpr const char *BeckhoffAds = "comm.beckhoffAds.v1";
inline constexpr const char *TestSequencer = "runtime.testSequencer.v1";
inline constexpr const char *TimerWidget = "widget.timer.v1";
inline constexpr const char *AutomationCommand = "runtime.automationCommand.v1";
using fhmi::supportedRequiredFeatures;
} // namespace RequiredFeatures

} // namespace fhmi
