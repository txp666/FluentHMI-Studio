#include "core/runtime_policy.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QMessageAuthenticationCode>
#include <QtCore/QRandomGenerator>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fhmi {

namespace {

bool isStrictInt(const QJsonValue &value)
{
    if (!value.isDouble()) {
        return false;
    }
    const double d = value.toDouble();
    return std::isfinite(d) && d == std::floor(d);
}

std::optional<QByteArray> decodeStrictHex(QStringView hex, qsizetype minBytes, qsizetype maxBytes)
{
    if (hex.isEmpty() || (hex.size() % 2) != 0) {
        return std::nullopt;
    }
    const qsizetype byteCount = hex.size() / 2;
    if (byteCount < minBytes || byteCount > maxBytes) {
        return std::nullopt;
    }
    QByteArray out;
    out.reserve(byteCount);
    const auto nibble = [](ushort ch) -> int {
        if (ch >= '0' && ch <= '9') {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f') {
            return 10 + (ch - 'a');
        }
        if (ch >= 'A' && ch <= 'F') {
            return 10 + (ch - 'A');
        }
        return -1;
    };
    for (qsizetype i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex.at(i).unicode());
        const int lo = nibble(hex.at(i + 1).unicode());
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out.append(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

QByteArray derivePinHash(const QByteArray &salt, const QByteArray &pinUtf8, int iterations)
{
    // RFC 2898 PBKDF2-HMAC-SHA256 with dkLen = 32 (single block i = 1).
    QByteArray saltBlock = salt;
    saltBlock.append('\0');
    saltBlock.append('\0');
    saltBlock.append('\0');
    saltBlock.append('\x01');

    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, pinUtf8);
    mac.addData(saltBlock);
    QByteArray u = mac.result();
    QByteArray dk = u;

    for (int i = 1; i < iterations; ++i) {
        mac.reset();
        mac.addData(u);
        u = mac.result();
        for (qsizetype b = 0; b < dk.size(); ++b) {
            dk[b] = static_cast<char>(dk.at(b) ^ u.at(b));
        }
    }
    return dk;
}

bool isAllowedPolicyKey(const QString &key)
{
    return key.compare(QLatin1String("rolePins"), Qt::CaseInsensitive) == 0 ||
           key.compare(QLatin1String("salt"), Qt::CaseInsensitive) == 0 ||
           key.compare(QLatin1String("hash"), Qt::CaseInsensitive) == 0 ||
           key.compare(QLatin1String("saltHex"), Qt::CaseInsensitive) == 0 ||
           key.compare(QLatin1String("hashHex"), Qt::CaseInsensitive) == 0 ||
           key.compare(QLatin1String("requirePinToExit"), Qt::CaseInsensitive) == 0;
}

bool isForbiddenSecretKey(const QString &key)
{
    if (isAllowedPolicyKey(key)) {
        return false;
    }
    const QString lower = key.toLower();
    return lower.contains(QLatin1String("password")) || lower.contains(QLatin1String("passwd")) ||
           lower.contains(QLatin1String("passphrase")) || lower.contains(QLatin1String("secret")) ||
           lower.contains(QLatin1String("token")) || lower.contains(QLatin1String("privatekey")) ||
           lower.contains(QLatin1String("private_key")) || lower.contains(QLatin1String("plainpin")) ||
           lower.contains(QLatin1String("plainpassword")) || lower.contains(QLatin1String("pwd")) ||
           lower.contains(QLatin1String("pin"));
}

QString findForbiddenSecretKey(const QJsonValue &value)
{
    if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            const QString key = it.key();
            if (isForbiddenSecretKey(key)) {
                return key;
            }
            const QString nested = findForbiddenSecretKey(it.value());
            if (!nested.isEmpty()) {
                return nested;
            }
        }
    } else if (value.isArray()) {
        for (const QJsonValue &entry : value.toArray()) {
            const QString nested = findForbiddenSecretKey(entry);
            if (!nested.isEmpty()) {
                return nested;
            }
        }
    }
    return {};
}

} // namespace

QString roleToId(AccessRole role)
{
    switch (role) {
    case AccessRole::Observer:
        return QStringLiteral("observer");
    case AccessRole::Operator:
        return QStringLiteral("operator");
    case AccessRole::Engineer:
        return QStringLiteral("engineer");
    case AccessRole::Admin:
        return QStringLiteral("admin");
    }
    return QStringLiteral("operator");
}

std::optional<AccessRole> roleFromId(QStringView id)
{
    if (id == u"observer") {
        return AccessRole::Observer;
    }
    if (id == u"operator") {
        return AccessRole::Operator;
    }
    if (id == u"engineer") {
        return AccessRole::Engineer;
    }
    if (id == u"admin") {
        return AccessRole::Admin;
    }
    return std::nullopt;
}

int roleRank(AccessRole role)
{
    return static_cast<int>(role);
}

QString roleDisplayName(AccessRole role)
{
    switch (role) {
    case AccessRole::Observer:
        return QCoreApplication::translate("fhmi", "观察员");
    case AccessRole::Operator:
        return QCoreApplication::translate("fhmi", "操作员");
    case AccessRole::Engineer:
        return QCoreApplication::translate("fhmi", "工程师");
    case AccessRole::Admin:
        return QCoreApplication::translate("fhmi", "管理员");
    }
    return QCoreApplication::translate("fhmi", "操作员");
}

bool PinCredential::isConfigured() const
{
    return iterations >= MinIterations && iterations <= MaxIterations &&
           decodeStrictHex(saltHex, SaltBytes, 64).has_value() &&
           decodeStrictHex(hashHex, HashBytes, HashBytes).has_value();
}

PinCredential hashPin(const QString &pin, int iterations)
{
    if (pin.isEmpty()) {
        return {};
    }
    const int rounds = std::clamp(iterations, PinCredential::MinIterations, PinCredential::MaxIterations);
    quint32 words[PinCredential::SaltBytes / sizeof(quint32)]{};
    QRandomGenerator::system()->fillRange(words);
    QByteArray salt(PinCredential::SaltBytes, Qt::Uninitialized);
    std::memcpy(salt.data(), words, PinCredential::SaltBytes);

    const QByteArray digest = derivePinHash(salt, pin.toUtf8(), rounds);
    return PinCredential{
        QString::fromLatin1(salt.toHex()),
        QString::fromLatin1(digest.toHex()),
        rounds,
    };
}

bool verifyPin(const QString &pin, const PinCredential &cred)
{
    if (pin.isEmpty() || !cred.isConfigured()) {
        return false;
    }
    const auto salt = decodeStrictHex(cred.saltHex, PinCredential::SaltBytes, 64);
    const auto expected = decodeStrictHex(cred.hashHex, PinCredential::HashBytes, PinCredential::HashBytes);
    if (!salt || !expected) {
        return false;
    }
    const QByteArray derived = derivePinHash(*salt, pin.toUtf8(), cred.iterations);
    if (derived.size() != expected->size()) {
        return false;
    }
    volatile unsigned char diff = 0;
    for (qsizetype i = 0; i < derived.size(); ++i) {
        diff = static_cast<unsigned char>(
            diff | (static_cast<unsigned char>(derived.at(i)) ^ static_cast<unsigned char>(expected->at(i))));
    }
    return diff == 0;
}

bool RuntimePolicy::isDefault() const
{
    return *this == RuntimePolicy{};
}

QJsonObject RuntimePolicy::toJson() const
{
    QJsonObject rolePinsJson;
    for (auto it = accessControl.rolePins.constBegin(); it != accessControl.rolePins.constEnd(); ++it) {
        if (!it.value().isConfigured()) {
            continue;
        }
        rolePinsJson.insert(roleToId(it.key()),
                            QJsonObject{{QStringLiteral("algorithm"), QStringLiteral("pbkdf2-sha256")},
                                        {QStringLiteral("salt"), it.value().saltHex},
                                        {QStringLiteral("hash"), it.value().hashHex},
                                        {QStringLiteral("iterations"), it.value().iterations}});
    }

    QJsonObject accessObj{
        {QStringLiteral("enabled"), accessControl.enabled},
        {QStringLiteral("defaultRole"), roleToId(accessControl.defaultRole)},
        {QStringLiteral("autoLockMinutes"),
         std::clamp(accessControl.autoLockMinutes, AccessControlPolicy::MinAutoLockMinutes,
                    AccessControlPolicy::MaxAutoLockMinutes)},
        {QStringLiteral("lockConnectionConfig"), accessControl.lockConnectionConfig},
    };
    if (!rolePinsJson.isEmpty()) {
        accessObj.insert(QStringLiteral("rolePins"), rolePinsJson);
    }

    const QJsonObject kioskObj{
        {QStringLiteral("fullscreen"), kiosk.fullscreen},
        {QStringLiteral("requirePinToExit"), kiosk.requirePinToExit},
        {QStringLiteral("lockExternalProjectArg"), kiosk.lockExternalProjectArg},
        {QStringLiteral("singleInstance"), kiosk.singleInstance},
    };

    const QJsonObject deploymentObj{
        {QStringLiteral("deploymentId"), deployment.deploymentId},
        {QStringLiteral("persistLocalEndpoints"), deployment.persistLocalEndpoints},
        {QStringLiteral("autoStartDataRecorder"), deployment.autoStartDataRecorder},
        {QStringLiteral("autoArmFaultRecorder"), deployment.autoArmFaultRecorder},
    };

    return QJsonObject{
        {QStringLiteral("accessControl"), accessObj},
        {QStringLiteral("kiosk"), kioskObj},
        {QStringLiteral("deployment"), deploymentObj},
    };
}

RuntimePolicy RuntimePolicy::fromJson(const QJsonObject &obj)
{
    RuntimePolicy policy;

    const QJsonObject accessObj = obj.value(QStringLiteral("accessControl")).toObject();
    if (accessObj.contains(QStringLiteral("enabled"))) {
        policy.accessControl.enabled = accessObj.value(QStringLiteral("enabled")).toBool(false);
    }
    if (accessObj.contains(QStringLiteral("defaultRole"))) {
        if (const auto role = roleFromId(accessObj.value(QStringLiteral("defaultRole")).toString())) {
            if (*role == AccessRole::Observer || *role == AccessRole::Operator) {
                policy.accessControl.defaultRole = *role;
            }
        }
    }
    if (accessObj.contains(QStringLiteral("autoLockMinutes"))) {
        policy.accessControl.autoLockMinutes = std::clamp(
            accessObj.value(QStringLiteral("autoLockMinutes")).toInt(5), AccessControlPolicy::MinAutoLockMinutes,
            AccessControlPolicy::MaxAutoLockMinutes);
    }
    if (accessObj.contains(QStringLiteral("lockConnectionConfig"))) {
        policy.accessControl.lockConnectionConfig =
            accessObj.value(QStringLiteral("lockConnectionConfig")).toBool(true);
    }
    const QJsonObject rolePinsObj = accessObj.value(QStringLiteral("rolePins")).toObject();
    for (auto it = rolePinsObj.constBegin(); it != rolePinsObj.constEnd(); ++it) {
        const auto role = roleFromId(it.key());
        if (!role || !it.value().isObject()) {
            continue;
        }
        const QJsonObject credObj = it.value().toObject();
        const QJsonValue algVal = credObj.value(QStringLiteral("algorithm"));
        if (!algVal.isUndefined() && algVal.toString() != QLatin1String("pbkdf2-sha256")) {
            continue;
        }
        PinCredential cred;
        cred.saltHex = credObj.contains(QStringLiteral("salt")) ? credObj.value(QStringLiteral("salt")).toString()
                                                                : credObj.value(QStringLiteral("saltHex")).toString();
        cred.hashHex = credObj.contains(QStringLiteral("hash")) ? credObj.value(QStringLiteral("hash")).toString()
                                                                : credObj.value(QStringLiteral("hashHex")).toString();
        cred.iterations = credObj.value(QStringLiteral("iterations")).toInt(PinCredential::DefaultIterations);
        if (cred.isConfigured()) {
            policy.accessControl.rolePins.insert(*role, cred);
        }
    }

    const QJsonObject kioskObj = obj.value(QStringLiteral("kiosk")).toObject();
    if (kioskObj.contains(QStringLiteral("fullscreen"))) {
        policy.kiosk.fullscreen = kioskObj.value(QStringLiteral("fullscreen")).toBool(false);
    }
    if (kioskObj.contains(QStringLiteral("requirePinToExit"))) {
        policy.kiosk.requirePinToExit = kioskObj.value(QStringLiteral("requirePinToExit")).toBool(false);
    }
    if (kioskObj.contains(QStringLiteral("lockExternalProjectArg"))) {
        policy.kiosk.lockExternalProjectArg = kioskObj.value(QStringLiteral("lockExternalProjectArg")).toBool(false);
    }
    if (kioskObj.contains(QStringLiteral("singleInstance"))) {
        policy.kiosk.singleInstance = kioskObj.value(QStringLiteral("singleInstance")).toBool(true);
    }

    const QJsonObject deploymentObj = obj.value(QStringLiteral("deployment")).toObject();
    if (deploymentObj.contains(QStringLiteral("deploymentId"))) {
        policy.deployment.deploymentId = deploymentObj.value(QStringLiteral("deploymentId")).toString();
    }
    if (deploymentObj.contains(QStringLiteral("persistLocalEndpoints"))) {
        policy.deployment.persistLocalEndpoints =
            deploymentObj.value(QStringLiteral("persistLocalEndpoints")).toBool(true);
    }
    if (deploymentObj.contains(QStringLiteral("autoStartDataRecorder"))) {
        policy.deployment.autoStartDataRecorder =
            deploymentObj.value(QStringLiteral("autoStartDataRecorder")).toBool(false);
    }
    if (deploymentObj.contains(QStringLiteral("autoArmFaultRecorder"))) {
        policy.deployment.autoArmFaultRecorder =
            deploymentObj.value(QStringLiteral("autoArmFaultRecorder")).toBool(false);
    }

    return policy;
}

QString runtimePolicyProblem(const QJsonObject &obj)
{
    const auto tr = [](const char *msg) { return QCoreApplication::translate("fhmi", msg); };

    if (const QString secretKey = findForbiddenSecretKey(obj); !secretKey.isEmpty()) {
        return tr("运行策略不允许保存明文密码或 PIN 字段：%1").arg(secretKey);
    }

    const auto checkBool = [&](const QJsonObject &section, const QString &sectionName, const char *key) -> QString {
        const QJsonValue v = section.value(QLatin1String(key));
        if (!v.isUndefined() && !v.isBool()) {
            return tr("runtimePolicy.%1.%2 必须是布尔值").arg(sectionName, QLatin1String(key));
        }
        return {};
    };

    bool accessEnabled = false;
    bool hasEngineerOrAdminPin = false;
    const QJsonValue accessVal = obj.value(QStringLiteral("accessControl"));
    if (!accessVal.isUndefined()) {
        if (!accessVal.isObject()) {
            return tr("runtimePolicy.accessControl 必须是对象");
        }
        const QJsonObject accessObj = accessVal.toObject();
        for (const char *key : {"enabled", "lockConnectionConfig"}) {
            if (const QString err = checkBool(accessObj, QStringLiteral("accessControl"), key); !err.isEmpty()) {
                return err;
            }
        }
        accessEnabled = accessObj.value(QStringLiteral("enabled")).toBool(false);
        const QJsonValue defaultRoleVal = accessObj.value(QStringLiteral("defaultRole"));
        if (!defaultRoleVal.isUndefined()) {
            const auto role = defaultRoleVal.isString() ? roleFromId(defaultRoleVal.toString()) : std::nullopt;
            if (!role.has_value() || (*role != AccessRole::Observer && *role != AccessRole::Operator)) {
                return tr("runtimePolicy.accessControl.defaultRole 只能是 observer 或 operator");
            }
        }
        const QJsonValue autoLockVal = accessObj.value(QStringLiteral("autoLockMinutes"));
        if (!autoLockVal.isUndefined()) {
            if (!isStrictInt(autoLockVal) || autoLockVal.toDouble() < AccessControlPolicy::MinAutoLockMinutes ||
                autoLockVal.toDouble() > AccessControlPolicy::MaxAutoLockMinutes) {
                return tr("runtimePolicy.accessControl.autoLockMinutes 必须是 0–480 的整数");
            }
        }
        const QJsonValue pinsVal = accessObj.value(QStringLiteral("rolePins"));
        if (!pinsVal.isUndefined()) {
            if (!pinsVal.isObject()) {
                return tr("runtimePolicy.accessControl.rolePins 必须是对象");
            }
            const QJsonObject pinsObj = pinsVal.toObject();
            for (auto it = pinsObj.constBegin(); it != pinsObj.constEnd(); ++it) {
                const auto role = roleFromId(it.key());
                if (!role.has_value()) {
                    return tr("runtimePolicy.accessControl.rolePins 包含无效的角色标识：%1").arg(it.key());
                }
                if (!it.value().isObject()) {
                    return tr("角色 %1 的 PIN 凭据必须是对象").arg(it.key());
                }
                const QJsonObject credObj = it.value().toObject();
                const QJsonValue algVal = credObj.value(QStringLiteral("algorithm"));
                if (!algVal.isUndefined() &&
                    (!algVal.isString() || algVal.toString() != QLatin1String("pbkdf2-sha256"))) {
                    return tr("角色 %1 的 PIN 摘要算法 algorithm 不受支持").arg(it.key());
                }
                const QJsonValue saltVal = credObj.contains(QStringLiteral("salt"))
                                               ? credObj.value(QStringLiteral("salt"))
                                               : credObj.value(QStringLiteral("saltHex"));
                const QJsonValue hashVal = credObj.contains(QStringLiteral("hash"))
                                               ? credObj.value(QStringLiteral("hash"))
                                               : credObj.value(QStringLiteral("hashHex"));
                const QJsonValue iterVal = credObj.value(QStringLiteral("iterations"));
                if (!saltVal.isString() || !decodeStrictHex(saltVal.toString(), PinCredential::SaltBytes, 64)) {
                    return tr("角色 %1 的 PIN 盐值 salt 无效").arg(it.key());
                }
                if (!hashVal.isString() ||
                    !decodeStrictHex(hashVal.toString(), PinCredential::HashBytes, PinCredential::HashBytes)) {
                    return tr("角色 %1 的 PIN 摘要 hash 无效").arg(it.key());
                }
                if (!iterVal.isUndefined() &&
                    (!isStrictInt(iterVal) || iterVal.toDouble() < PinCredential::MinIterations ||
                     iterVal.toDouble() > PinCredential::MaxIterations)) {
                    return tr("角色 %1 的 PIN 迭代次数 iterations 必须是 10000–1000000 的整数").arg(it.key());
                }
                if (*role == AccessRole::Engineer || *role == AccessRole::Admin) {
                    hasEngineerOrAdminPin = true;
                }
            }
        }
    }

    const QJsonValue kioskVal = obj.value(QStringLiteral("kiosk"));
    if (!kioskVal.isUndefined()) {
        if (!kioskVal.isObject()) {
            return tr("runtimePolicy.kiosk 必须是对象");
        }
        const QJsonObject kioskObj = kioskVal.toObject();
        for (const char *key : {"fullscreen", "requirePinToExit", "lockExternalProjectArg", "singleInstance"}) {
            if (const QString err = checkBool(kioskObj, QStringLiteral("kiosk"), key); !err.isEmpty()) {
                return err;
            }
        }
        if (kioskObj.value(QStringLiteral("requirePinToExit")).toBool(false) &&
            (!accessEnabled || !hasEngineerOrAdminPin)) {
            return tr("启用退出 PIN 保护前必须启用角色权限控制并配置工程师或管理员 PIN");
        }
    }

    const QJsonValue deploymentVal = obj.value(QStringLiteral("deployment"));
    if (!deploymentVal.isUndefined()) {
        if (!deploymentVal.isObject()) {
            return tr("runtimePolicy.deployment 必须是对象");
        }
        const QJsonObject deploymentObj = deploymentVal.toObject();
        const QJsonValue idVal = deploymentObj.value(QStringLiteral("deploymentId"));
        if (!idVal.isUndefined() && !idVal.isString()) {
            return tr("runtimePolicy.deployment.deploymentId 必须是文本");
        }
        for (const char *key : {"persistLocalEndpoints", "autoStartDataRecorder", "autoArmFaultRecorder"}) {
            if (const QString err = checkBool(deploymentObj, QStringLiteral("deployment"), key); !err.isEmpty()) {
                return err;
            }
        }
    }

    return {};
}

bool requiresAccessControlFeature(const RuntimePolicy &policy)
{
    return policy.accessControl.enabled || policy.kiosk.fullscreen || policy.kiosk.requirePinToExit ||
           policy.kiosk.lockExternalProjectArg || policy.deployment.autoStartDataRecorder ||
           policy.deployment.autoArmFaultRecorder;
}

QStringList supportedRequiredFeatures()
{
    return {
        QLatin1String(RequiredFeatures::AccessControl),
        QLatin1String(RequiredFeatures::MultiAxisChart),
        QLatin1String(RequiredFeatures::XyPlotChart),
        QLatin1String(RequiredFeatures::VisionView),
        QLatin1String(RequiredFeatures::SvgWidgetPack),
        QLatin1String(RequiredFeatures::MitsubishiMc),
        QLatin1String(RequiredFeatures::Scpi),
        QLatin1String(RequiredFeatures::SidecarPlugin),
        QLatin1String(RequiredFeatures::BeckhoffAds),
        QLatin1String(RequiredFeatures::TestSequencer),
        QLatin1String(RequiredFeatures::TimerWidget),
        QLatin1String(RequiredFeatures::AutomationCommand),
    };
}

} // namespace fhmi
