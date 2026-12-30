#pragma once

#include "core/project.h"
#include "core/runtime_policy.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringView>
#include <QtCore/QTemporaryDir>

#include <memory>
#include <optional>

namespace fhmi::SealedProject {

inline constexpr const char *FileSuffix = "uidpk";
inline constexpr const char *KeyFileSuffix = "fhmikey";
inline constexpr const char *FormatId = "fhmi.uidpk.v1";

inline constexpr qint64 MaxEnvelopeFileBytes = 48 * 1024 * 1024;
inline constexpr qint64 MaxUncompressedPayloadBytes = 32 * 1024 * 1024;
inline constexpr qint64 MaxEmbeddedFileBytes = 8 * 1024 * 1024;

inline constexpr int MinKdfBlocks = 64;
inline constexpr int DefaultKdfBlocks = 16384;
inline constexpr int MaxKdfBlocks = 262144;
inline constexpr int MinKdfIterations = 1;
inline constexpr int DefaultKdfIterations = 3;
inline constexpr int MaxKdfIterations = 10;

enum class Protection
{
    Signed,
    SealedAead,
    PassphraseAead,
};

QString protectionToId(Protection protection);
std::optional<Protection> protectionFromId(QStringView id);

struct KeyPair
{
    QByteArray secretKey; // 64-byte Ed25519 secret key (32B seed || 32B public key)
    QByteArray publicKey; // 32-byte Ed25519 public key
    QString fingerprint;  // 16 lowercase hex chars of BLAKE2b-256(publicKey)

    KeyPair() = default;
    KeyPair(const KeyPair &other);
    KeyPair &operator=(const KeyPair &other);
    KeyPair(KeyPair &&other) noexcept;
    KeyPair &operator=(KeyPair &&other) noexcept;
    ~KeyPair();

    bool isValid() const;
    void wipeSecret();
};

struct HeaderInfo
{
    QString format;
    Protection protection = Protection::Signed;
    QString publisher;
    QString sealedAtUtc;
    QString appName;
    RuntimePolicy runtimePolicy;
    QByteArray publicKey;
    QString keyFingerprint;
    qint64 uncompressedBytes = 0;
    int kdfBlocks = 0;
    int kdfIterations = 0;
};

struct SealOptions
{
    Protection protection = Protection::SealedAead;
    QString publisher;
    QString passphrase;
    QByteArray signingSecretKey; // 64B Ed25519 secret key; if empty, generates fresh ephemeral KeyPair
    bool embedRelativeAssets = true;
    int kdfBlocks = DefaultKdfBlocks;
    int kdfIterations = DefaultKdfIterations;

    SealOptions() = default;
    SealOptions(const SealOptions &other);
    SealOptions &operator=(const SealOptions &other);
    SealOptions(SealOptions &&other) noexcept;
    SealOptions &operator=(SealOptions &&other) noexcept;
    ~SealOptions();

    void wipe();
};

struct OpenedPackage
{
    HeaderInfo header;
    Project project;
    std::shared_ptr<QTemporaryDir> extractedAssetsDir;
};

KeyPair generateKeyPair();
QString publicKeyFingerprint(const QByteArray &publicKey);

bool saveKeyPairFile(const QString &path, const KeyPair &kp, const QString &passphrase, QString *error,
                     int kdfBlocks = DefaultKdfBlocks, int kdfIterations = DefaultKdfIterations);
bool loadKeyPairFile(const QString &path, const QString &passphrase, KeyPair *out, QString *error);

bool isSealedProjectPath(const QString &path);

bool peekHeader(const QString &path, HeaderInfo *out, QString *error);
bool peekHeaderFromBytes(const QByteArray &bytes, HeaderInfo *out, QString *error);

bool verifyEnvelopeHeader(const QString &path, HeaderInfo *out, QString *error,
                          const QByteArray &expectedPublicKey = {});
bool verifyEnvelopeHeaderFromBytes(const QByteArray &bytes, HeaderInfo *out, QString *error,
                                   const QByteArray &expectedPublicKey = {});

bool sealProjectToBytes(const Project &project, const SealOptions &opts, QByteArray *outBytes, QString *error,
                        QByteArray *usedPublicKeyOut = nullptr);
bool sealProjectToFile(const Project &project, const QString &path, const SealOptions &opts, QString *error,
                       QByteArray *usedPublicKeyOut = nullptr);

bool openSealedProject(const QString &path, const QString &passphrase, OpenedPackage *out, QString *error,
                       const QByteArray &expectedPublicKey = {});
bool openSealedProjectFromBytes(const QByteArray &bytes, const QString &passphrase, OpenedPackage *out, QString *error,
                                const QByteArray &expectedPublicKey = {}, const QString &sourcePath = {});

} // namespace fhmi::SealedProject
