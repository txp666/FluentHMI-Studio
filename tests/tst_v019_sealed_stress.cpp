#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <objbase.h>
#include <io.h>
#endif

#include "comm/plugin/provider_host.h"
#include "core/binding.h"
#include "core/project.h"
#include "core/project_diagnostics.h"
#include "core/project_logic.h"
#include "core/runtime_policy.h"
#include "core/sealed_project.h"
#include "core/sidecar_plugin.h"
#include "core/widget_pack.h"
#include "designer/sealed_export_dialog.h"
#include "designer/template_gallery_dialog.h"
#include "runtime/fault_recorder.h"
#include "runtime/history_store.h"
#include "runtime/project_data.h"
#include "runtime/runtime_context.h"
#include "runtime/runtime_surface.h"
#include "runtime/widgets/timer_widget.h"
#include "studio/export_service.h"

#include "monocypher-ed25519.h"

#include <FluentQtWidgets/Widgets/Button.h>
#include <FluentQtWidgets/Widgets/ComboBox.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QtEndian>
#include <QtGui/QImage>
#include <QtSql/QSqlDatabase>
#include <QtTest/QSignalSpy>
#include <QtTest/QtTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace fhmi;

namespace {

QString examplePath(const QString &relPath)
{
    return QDir(QStringLiteral(FHMI_EXAMPLES_DIR)).filePath(relPath);
}

QByteArray makeTestPngBytes()
{
    QImage img(16, 16, QImage::Format_ARGB32);
    img.fill(QColor(0x1E, 0x88, 0xE5));
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

QByteArray makeSyntheticJpeg640x480(const QColor &fillColor)
{
    QImage img(640, 480, QImage::Format_RGB32);
    img.fill(fillColor);
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "JPG", 75);
    return out;
}

QByteArray flipOneBitBase64(const QString &b64)
{
    QByteArray raw = QByteArray::fromBase64(b64.toLatin1());
    if (!raw.isEmpty()) {
        raw[raw.size() / 2] = static_cast<char>(raw[raw.size() / 2] ^ 0x01);
    }
    return raw.toBase64();
}

void appendU32Le(QByteArray &out, quint32 value)
{
    char buf[4];
    qToLittleEndian(value, buf);
    out.append(buf, 4);
}

void appendU64Le(QByteArray &out, quint64 value)
{
    char buf[8];
    qToLittleEndian(value, buf);
    out.append(buf, 8);
}

void appendLenPrefixed(QByteArray &out, const QByteArray &chunk)
{
    appendU32Le(out, static_cast<quint32>(chunk.size()));
    out.append(chunk);
}

// Builds a validly Ed25519-signed `signed` mode .uidpk envelope with explicit headerPolicy & embeddedFiles,
// allowing tests to prove Step 6 (header/body policy split-brain) and Step 7 (embeddedFiles path traversal)
// fail closed even when the outer Ed25519 signature is completely valid.
QByteArray buildCustomSignedEnvelope(const Project &project, const RuntimePolicy &headerPolicy,
                                     const QJsonObject &embeddedFiles, const SealedProject::KeyPair &kp)
{
    QJsonObject bundleObj{{QStringLiteral("project"), project.toJson()}};
    if (!embeddedFiles.isEmpty()) {
        bundleObj.insert(QStringLiteral("embeddedFiles"), embeddedFiles);
    }
    const QByteArray bundleBytes = QJsonDocument(bundleObj).toJson(QJsonDocument::Compact);
    const QJsonObject headerPolicyJson = headerPolicy.toJson();
    const QString publisher = QStringLiteral("CustomSignedTest");
    const QString sealedAtUtc = QStringLiteral("2026-12-30T08:00:00Z");

    QByteArray headerAad;
    headerAad.append("FHMI-UIDPK-V1\0", 14);
    appendLenPrefixed(headerAad, QByteArrayLiteral("signed"));
    appendLenPrefixed(headerAad, publisher.toUtf8());
    appendLenPrefixed(headerAad, sealedAtUtc.toUtf8());
    appendLenPrefixed(headerAad, project.appName.toUtf8());
    appendLenPrefixed(headerAad, QJsonDocument(headerPolicyJson).toJson(QJsonDocument::Compact));
    appendLenPrefixed(headerAad, kp.publicKey);
    appendLenPrefixed(headerAad, QByteArray()); // kdfAlg
    appendU32Le(headerAad, 0);                  // kdfBlocks
    appendU32Le(headerAad, 0);                  // kdfIterations
    appendLenPrefixed(headerAad, QByteArray()); // kdfSalt
    appendLenPrefixed(headerAad, QByteArray()); // aeadAlg
    appendLenPrefixed(headerAad, QByteArray()); // aeadNonce
    appendLenPrefixed(headerAad, QByteArray()); // aeadSealSeed
    appendLenPrefixed(headerAad, QByteArrayLiteral("raw"));
    appendU64Le(headerAad, static_cast<quint64>(bundleBytes.size()));

    QByteArray signingMsg;
    appendLenPrefixed(signingMsg, headerAad);
    appendLenPrefixed(signingMsg, QByteArray()); // aeadMac
    appendLenPrefixed(signingMsg, bundleBytes);

    uint8_t sig[64]{};
    crypto_ed25519_sign(sig, reinterpret_cast<const uint8_t *>(kp.secretKey.constData()),
                        reinterpret_cast<const uint8_t *>(signingMsg.constData()), size_t(signingMsg.size()));

    const QJsonObject env{
        {QStringLiteral("format"), QLatin1String(SealedProject::FormatId)},
        {QStringLiteral("protection"), QStringLiteral("signed")},
        {QStringLiteral("publisher"), publisher},
        {QStringLiteral("sealedAtUtc"), sealedAtUtc},
        {QStringLiteral("appName"), project.appName},
        {QStringLiteral("runtimePolicy"), headerPolicyJson},
        {QStringLiteral("publicKey"), QString::fromLatin1(kp.publicKey.toBase64())},
        {QStringLiteral("keyFingerprint"), kp.fingerprint},
        {QStringLiteral("encoding"), QStringLiteral("raw")},
        {QStringLiteral("uncompressedBytes"), bundleBytes.size()},
        {QStringLiteral("payload"), QString::fromLatin1(bundleBytes.toBase64())},
        {QStringLiteral("signature"),
         QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(sig), sizeof(sig)).toBase64())},
    };
    return QJsonDocument(env).toJson(QJsonDocument::Compact);
}

QString builtRuntimeExecutable()
{
    const QString rt = ExportService::runtimePath();
#ifdef Q_OS_MACOS
    if (rt.endsWith(QLatin1String(".app"))) {
        return rt + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
    }
#endif
    return rt;
}

struct RuntimeProcessResult
{
    bool started = false;
    bool normalExit = false;
    bool timedOut = false;
    int exitCode = -1;
    QString stdoutText;
    QString stderrText;
    QString output;
};

RuntimeProcessResult runRuntimeProcess(const QString &exePath, const QStringList &args,
                                       const QMap<QString, QString> &extraEnv = {})
{
    RuntimeProcessResult res;
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.remove(QStringLiteral("FHMI_SEAL_PASSPHRASE"));
#ifdef _WIN32
    const QString rtBinDir = QFileInfo(builtRuntimeExecutable()).absolutePath();
    if (!rtBinDir.isEmpty()) {
        const QString existingPath = env.value(QStringLiteral("PATH"));
        const QString nativeBin = QDir::toNativeSeparators(rtBinDir);
        env.insert(QStringLiteral("PATH"),
                   existingPath.isEmpty() ? nativeBin : (nativeBin + QLatin1Char(';') + existingPath));
    }
#endif
    for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
        env.insert(it.key(), it.value());
    }
    proc.setProcessEnvironment(env);
    proc.start(exePath, args);
    if (!proc.waitForStarted(10000)) {
        res.stderrText = QStringLiteral("failed to start runtime process: %1").arg(proc.errorString());
        res.output = res.stderrText;
        return res;
    }
    res.started = true;
    if (!proc.waitForFinished(30000)) {
        res.timedOut = true;
        proc.kill();
        proc.waitForFinished(2000);
        res.stdoutText = QString::fromUtf8(proc.readAllStandardOutput());
        res.stderrText = QString::fromUtf8(proc.readAllStandardError()) + QStringLiteral("\nruntime process timed out");
        res.output = res.stdoutText + res.stderrText;
        return res;
    }
    res.normalExit = (proc.exitStatus() == QProcess::NormalExit);
    res.exitCode = proc.exitCode();
    res.stdoutText = QString::fromUtf8(proc.readAllStandardOutput());
    res.stderrText = QString::fromUtf8(proc.readAllStandardError());
    res.output = res.stdoutText + res.stderrText;
    return res;
}

QString inspectDialogControlGeometry(AppDialog *dlg, const QString &label)
{
    if (!dlg) {
        return label + QStringLiteral(": dialog is null");
    }
    QWidget *panel = dlg->widget();
    if (!panel || !panel->isVisible()) {
        return label + QStringLiteral(": dialog panel is not visible");
    }
    const QRect panelRect = panel->rect();
    QList<QWidget *> controls;
    const auto collect = [&](QWidget *w) {
        if (!w || !w->isVisibleTo(panel) || controls.contains(w)) {
            return;
        }
        // Skip internal decorative child buttons embedded inside a LineEdit/PasswordLineEdit/ComboBox
        // (e.g., password reveal toggle or clear button).
        for (QWidget *p = w->parentWidget(); p && p != panel; p = p->parentWidget()) {
            if (qobject_cast<FluentQt::LineEdit *>(p) || qobject_cast<FluentQt::PasswordLineEdit *>(p) ||
                qobject_cast<FluentQt::ComboBox *>(p) || qobject_cast<QLineEdit *>(p)) {
                return;
            }
        }
        controls.append(w);
    };

    for (auto *w : panel->findChildren<FluentQt::LineEdit *>())
        collect(w);
    for (auto *w : panel->findChildren<FluentQt::PasswordLineEdit *>())
        collect(w);
    for (auto *w : panel->findChildren<FluentQt::ComboBox *>())
        collect(w);
    for (auto *w : panel->findChildren<FluentQt::PushButton *>())
        collect(w);
    if (QPushButton *yes = dlg->yesButton()) {
        if (yes->isVisibleTo(panel) && !controls.contains(yes))
            controls.append(yes);
    }
    if (QPushButton *cancel = dlg->cancelButton()) {
        if (cancel->isVisibleTo(panel) && !controls.contains(cancel))
            controls.append(cancel);
    }

    if (controls.isEmpty()) {
        return label + QStringLiteral(": no visible controls found");
    }

    QList<QPair<QString, QRect>> mapped;
    mapped.reserve(controls.size());
    for (QWidget *w : std::as_const(controls)) {
        const QString name = w->objectName().isEmpty() ? QString::fromLatin1(w->metaObject()->className()) : w->objectName();
        const QRect r(w->mapTo(panel, QPoint(0, 0)), w->size());
        if (r.height() < 26) {
            return QStringLiteral("%1: control %2 height %3 < 26").arg(label, name).arg(r.height());
        }
        if (r.width() <= 0) {
            return QStringLiteral("%1: control %2 width %3 <= 0").arg(label, name).arg(r.width());
        }
        if (r.left() < panelRect.left() - 1 || r.top() < panelRect.top() - 1 ||
            r.right() > panelRect.right() + 1 || r.bottom() > panelRect.bottom() + 1) {
            return QStringLiteral("%1: control %2 rect (%3,%4 %5x%6) clipped outside panel (%7x%8)")
                .arg(label, name)
                .arg(r.x())
                .arg(r.y())
                .arg(r.width())
                .arg(r.height())
                .arg(panelRect.width())
                .arg(panelRect.height());
        }
        mapped.append({name, r});
    }

    for (int i = 0; i < mapped.size(); ++i) {
        for (int j = i + 1; j < mapped.size(); ++j) {
            const QRect inter = mapped.at(i).second.intersected(mapped.at(j).second);
            if (inter.width() > 1 && inter.height() > 1) {
                return QStringLiteral("%1: controls %2 and %3 overlap by %4x%5")
                    .arg(label, mapped.at(i).first, mapped.at(j).first)
                    .arg(inter.width())
                    .arg(inter.height());
            }
        }
    }
    return {};
}

} // namespace

class TestV019SealedStress : public QObject
{
    Q_OBJECT

  private slots:
    // =========================================================================
    // 1. Ed25519 KeyPair & Encrypted / Unencrypted .fhmikey Round-Trip
    // =========================================================================
    void keyPairAndEncryptedKeyFileRoundTrip()
    {
        const SealedProject::KeyPair kp1 = SealedProject::generateKeyPair();
        const SealedProject::KeyPair kp2 = SealedProject::generateKeyPair();

        QVERIFY(kp1.isValid());
        QVERIFY(kp2.isValid());
        QCOMPARE(kp1.secretKey.size(), 64);
        QCOMPARE(kp1.publicKey.size(), 32);
        QCOMPARE(kp1.fingerprint.size(), 16);
        const QRegularExpression hex16(QStringLiteral("^[0-9a-f]{16}$"));
        QVERIFY(hex16.match(kp1.fingerprint).hasMatch());
        QCOMPARE(kp1.fingerprint, SealedProject::publicKeyFingerprint(kp1.publicKey));

        // Unique across calls
        QVERIFY(kp1.secretKey != kp2.secretKey);
        QVERIFY(kp1.publicKey != kp2.publicKey);
        QVERIFY(kp1.fingerprint != kp2.fingerprint);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // Encrypted key file (fast test KDF: 256 blocks / 1 iter)
        const QString encPath = dir.filePath(QStringLiteral("publisher_enc.fhmikey"));
        const QString pass = QStringLiteral("KeyPass#2026");
        QString err;
        QVERIFY2(SealedProject::saveKeyPairFile(encPath, kp1, pass, &err, 256, 1), qPrintable(err));

        SealedProject::KeyPair loadedEnc;
        QVERIFY2(SealedProject::loadKeyPairFile(encPath, pass, &loadedEnc, &err), qPrintable(err));
        QVERIFY(loadedEnc.isValid());
        QCOMPARE(loadedEnc.secretKey, kp1.secretKey);
        QCOMPARE(loadedEnc.publicKey, kp1.publicKey);
        QCOMPARE(loadedEnc.fingerprint, kp1.fingerprint);

        // Wrong passphrase & empty passphrase fail closed
        SealedProject::KeyPair badOut;
        QVERIFY(!SealedProject::loadKeyPairFile(encPath, QStringLiteral("WrongPass#99"), &badOut, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(!SealedProject::loadKeyPairFile(encPath, QString(), &badOut, &err));
        QVERIFY(!err.isEmpty());

        // Tampered encrypted key file fails closed
        {
            QFile f(encPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
            f.close();

            QJsonObject aead = obj.value(QStringLiteral("aead")).toObject();
            aead.insert(QStringLiteral("mac"), QString::fromLatin1(flipOneBitBase64(aead.value(QStringLiteral("mac")).toString())));
            obj.insert(QStringLiteral("aead"), aead);

            const QString tamperedPath = dir.filePath(QStringLiteral("publisher_tampered.fhmikey"));
            QFile tf(tamperedPath);
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
            tf.close();

            QVERIFY(!SealedProject::loadKeyPairFile(tamperedPath, pass, &badOut, &err));
            QVERIFY(!err.isEmpty());
        }

        // Unencrypted key file round-trip + tamper rejection
        const QString plainPath = dir.filePath(QStringLiteral("publisher_plain.fhmikey"));
        QVERIFY2(SealedProject::saveKeyPairFile(plainPath, kp2, QString(), &err), qPrintable(err));

        SealedProject::KeyPair loadedPlain;
        QVERIFY2(SealedProject::loadKeyPairFile(plainPath, QString(), &loadedPlain, &err), qPrintable(err));
        QVERIFY(loadedPlain.isValid());
        QCOMPARE(loadedPlain.secretKey, kp2.secretKey);
        QCOMPARE(loadedPlain.publicKey, kp2.publicKey);
        QCOMPARE(loadedPlain.fingerprint, kp2.fingerprint);

        {
            QFile f(plainPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
            f.close();
            obj.insert(QStringLiteral("secretKey"),
                       QString::fromLatin1(flipOneBitBase64(obj.value(QStringLiteral("secretKey")).toString())));
            const QString tamperedPlain = dir.filePath(QStringLiteral("publisher_plain_tampered.fhmikey"));
            QFile tf(tamperedPlain);
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
            tf.close();
            QVERIFY(!SealedProject::loadKeyPairFile(tamperedPlain, QString(), &badOut, &err));
            QVERIFY(!err.isEmpty());
        }
    }

    // =========================================================================
    // 2. All 3 Protection Modes, Embedded Assets & Studio LoadForEditing Block
    // =========================================================================
    void sealedPackageAllProtectionsAndAssetsRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString projDir = dir.filePath(QStringLiteral("proj"));
        QVERIFY(QDir().mkpath(projDir + QStringLiteral("/assets")));

        const QByteArray logoBytes = makeTestPngBytes();
        QVERIFY(!logoBytes.isEmpty());
        const QString logoPath = projDir + QStringLiteral("/assets/logo.png");
        {
            QFile f(logoPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(logoBytes), logoBytes.size());
        }

        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Operator;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("2468")));
        policy.kiosk.lockExternalProjectArg = true;

        Project project;
        project.appName = QStringLiteral("SealedAssetBench");
        project.filePath = projDir + QStringLiteral("/bench.uidp");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("img_logo")},
                {QStringLiteral("type"), QStringLiteral("ImageDisplay")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 120}, {QStringLiteral("h"), 80}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("imagePath"), QStringLiteral("assets/logo.png")}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("lbl_status")},
                {QStringLiteral("type"), QStringLiteral("Label")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 160}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 200}, {QStringLiteral("h"), 32}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Production OK")}}},
            },
        };
        const QJsonObject expectedProjectJson = project.toJson();

        const SealedProject::KeyPair kp = SealedProject::generateKeyPair();
        const QList<SealedProject::Protection> modes = {
            SealedProject::Protection::Signed,
            SealedProject::Protection::SealedAead,
            SealedProject::Protection::PassphraseAead,
        };

        for (const auto mode : modes) {
            const QString modeId = SealedProject::protectionToId(mode);
            const QString uidpkPath = dir.filePath(QStringLiteral("pkg_%1.uidpk").arg(modeId));
            const QString pass = (mode == SealedProject::Protection::PassphraseAead)
                                     ? QStringLiteral("UnlockBench#2026")
                                     : QString();

            SealedProject::SealOptions opts;
            opts.protection = mode;
            opts.publisher = QStringLiteral("FluentHMI QA Lab");
            opts.passphrase = pass;
            opts.signingSecretKey = kp.secretKey;
            opts.embedRelativeAssets = true;
            opts.kdfBlocks = 256;
            opts.kdfIterations = 1;

            QString err;
            QByteArray usedPk;
            QVERIFY2(SealedProject::sealProjectToFile(project, uidpkPath, opts, &err, &usedPk), qPrintable(err));
            QCOMPARE(usedPk, kp.publicKey);

            // Verify peekHeader metadata
            SealedProject::HeaderInfo hdr;
            QVERIFY2(SealedProject::peekHeader(uidpkPath, &hdr, &err), qPrintable(err));
            QCOMPARE(hdr.format, QLatin1String(SealedProject::FormatId));
            QCOMPARE(hdr.protection, mode);
            QCOMPARE(hdr.appName, project.appName);
            QCOMPARE(hdr.publisher, opts.publisher);
            QCOMPARE(hdr.keyFingerprint, kp.fingerprint);
            QCOMPARE(hdr.publicKey, kp.publicKey);
            QCOMPARE(hdr.runtimePolicy, policy);

            // Open sealed package and verify project + policy + extracted relative asset
            SealedProject::OpenedPackage opened;
            QVERIFY2(SealedProject::openSealedProject(uidpkPath, pass, &opened, &err, kp.publicKey), qPrintable(err));
            QCOMPARE(opened.project.toJson(), expectedProjectJson);
            QCOMPARE(RuntimePolicy::fromJson(opened.project.runtimePolicy), policy);
            QVERIFY(opened.extractedAssetsDir && opened.extractedAssetsDir->isValid());
            const QString extractedLogo = QDir(opened.extractedAssetsDir->path()).filePath(QStringLiteral("assets/logo.png"));
            QVERIFY(QFileInfo(extractedLogo).isFile());
            QFile lf(extractedLogo);
            QVERIFY(lf.open(QIODevice::ReadOnly));
            QCOMPARE(lf.readAll(), logoBytes);

            if (mode == SealedProject::Protection::PassphraseAead) {
                SealedProject::OpenedPackage wrongOpened;
                QVERIFY(!SealedProject::openSealedProject(uidpkPath, QStringLiteral("WrongPass!"), &wrongOpened, &err));
                QVERIFY(!err.isEmpty());
                QVERIFY(!SealedProject::openSealedProject(uidpkPath, QString(), &wrongOpened, &err));
                QVERIFY(!err.isEmpty());
            }

            // Studio must refuse opening .uidpk for editing
            Project editProj;
            QString editErr;
            QVERIFY(!Project::loadForEditing(uidpkPath, &editProj, &editErr));
            QVERIFY2(editErr.contains(QStringLiteral(".uidpk")), qPrintable(editErr));
        }
    }

    // =========================================================================
    // 3. Exhaustive Single-Field Tamper, DoS Caps, Split-Brain & Path Traversal
    // =========================================================================
    void sealedPackageTamperAndDosFailClosedMatrix()
    {
        RuntimePolicy policy;
        policy.accessControl.enabled = true;
        policy.accessControl.defaultRole = AccessRole::Observer;
        policy.accessControl.rolePins.insert(AccessRole::Engineer, hashPin(QStringLiteral("1357")));
        policy.kiosk.lockExternalProjectArg = true;

        Project project;
        project.appName = QStringLiteral("TamperMatrixApp");
        project.runtimePolicy = policy.toJson();
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("lbl1")},
                {QStringLiteral("type"), QStringLiteral("Label")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 120}, {QStringLiteral("h"), 30}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Locked")}}},
            },
        };

        const SealedProject::KeyPair kp = SealedProject::generateKeyPair();
        const SealedProject::KeyPair otherKp = SealedProject::generateKeyPair();
        const QString pass = QStringLiteral("MatrixSecret#42");

        SealedProject::SealOptions opts;
        opts.protection = SealedProject::Protection::PassphraseAead;
        opts.publisher = QStringLiteral("MatrixPublisher");
        opts.passphrase = pass;
        opts.signingSecretKey = kp.secretKey;
        opts.embedRelativeAssets = false;
        opts.kdfBlocks = 256;
        opts.kdfIterations = 1;

        QByteArray validBytes;
        QString err;
        QVERIFY2(SealedProject::sealProjectToBytes(project, opts, &validBytes, &err), qPrintable(err));

        // Sanity check: unmodified package opens cleanly with pinned key, and verifyEnvelopeHeader works without passphrase
        {
            SealedProject::HeaderInfo verifiedHdr;
            QVERIFY2(SealedProject::verifyEnvelopeHeaderFromBytes(validBytes, &verifiedHdr, &err, kp.publicKey),
                     qPrintable(err));
            QCOMPARE(verifiedHdr.runtimePolicy, policy);
            QVERIFY(!SealedProject::verifyEnvelopeHeaderFromBytes(validBytes, &verifiedHdr, &err, otherKp.publicKey));
            QVERIFY(!err.isEmpty());

            SealedProject::OpenedPackage okPkg;
            QVERIFY2(SealedProject::openSealedProjectFromBytes(validBytes, pass, &okPkg, &err, kp.publicKey),
                     qPrintable(err));
        }

        // isSealedProjectPath must NOT false-positive on plaintext .uidp containing the format string
        {
            QTemporaryDir detectDir;
            QVERIFY(detectDir.isValid());
            Project decProj = project;
            decProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("lbl_fmt")},
                    {QStringLiteral("type"), QStringLiteral("Label")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                             {QStringLiteral("w"), 120}, {QStringLiteral("h"), 30}}},
                    {QStringLiteral("properties"),
                     QJsonObject{{QStringLiteral("text"), QLatin1String(SealedProject::FormatId)}}},
                },
            };
            const QString plainWithFormatText = detectDir.filePath(QStringLiteral("mentions_format.uidp"));
            QVERIFY2(decProj.save(plainWithFormatText, &err), qPrintable(err));
            QVERIFY(!SealedProject::isSealedProjectPath(plainWithFormatText));

            const QString renamedUidpk = detectDir.filePath(QStringLiteral("renamed_envelope.bin"));
            QFile rf(renamedUidpk);
            QVERIFY(rf.open(QIODevice::WriteOnly));
            QCOMPARE(rf.write(validBytes), validBytes.size());
            rf.close();
            QVERIFY(SealedProject::isSealedProjectPath(renamedUidpk));
        }

        const QJsonObject baseRoot = QJsonDocument::fromJson(validBytes).object();
        const auto assertRejected = [&](const char *caseName, const QJsonObject &mutated,
                                        const QByteArray &expectedPk = {}) {
            const QByteArray bytes = QJsonDocument(mutated).toJson(QJsonDocument::Compact);
            SealedProject::OpenedPackage out;
            QString openErr;
            const bool ok = SealedProject::openSealedProjectFromBytes(bytes, pass, &out, &openErr, expectedPk);
            QVERIFY2(!ok, qPrintable(QStringLiteral("Expected rejection for mutation: %1").arg(QLatin1String(caseName))));
            QVERIFY2(!openErr.isEmpty(),
                     qPrintable(QStringLiteral("Expected non-empty error for mutation: %1").arg(QLatin1String(caseName))));
        };

        // Mutate every single top-level & nested envelope field
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("format"), QStringLiteral("fhmi.uidpk.v99"));
            assertRejected("format", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("protection"), QStringLiteral("signed"));
            assertRejected("protection", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("publisher"), QStringLiteral("SpoofedPublisher"));
            assertRejected("publisher", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("appName"), QStringLiteral("HijackedApp"));
            assertRejected("appName", m);
        }
        {
            // Tampering header runtimePolicy (turning off lockExternalProjectArg) fails Ed25519 signature!
            QJsonObject m = baseRoot;
            QJsonObject pol = m.value(QStringLiteral("runtimePolicy")).toObject();
            QJsonObject kiosk = pol.value(QStringLiteral("kiosk")).toObject();
            kiosk.insert(QStringLiteral("lockExternalProjectArg"), false);
            pol.insert(QStringLiteral("kiosk"), kiosk);
            m.insert(QStringLiteral("runtimePolicy"), pol);
            assertRejected("runtimePolicy.kiosk.lockExternalProjectArg", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("publicKey"), QString::fromLatin1(otherKp.publicKey.toBase64()));
            m.insert(QStringLiteral("keyFingerprint"), otherKp.fingerprint);
            assertRejected("publicKey", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("keyFingerprint"), otherKp.fingerprint);
            assertRejected("keyFingerprint", m);
        }
        {
            QJsonObject m = baseRoot;
            QJsonObject kdf = m.value(QStringLiteral("kdf")).toObject();
            kdf.insert(QStringLiteral("salt"),
                       QString::fromLatin1(flipOneBitBase64(kdf.value(QStringLiteral("salt")).toString())));
            m.insert(QStringLiteral("kdf"), kdf);
            assertRejected("kdf.salt", m);
        }
        {
            // Argon2id DoS cap (> MaxKdfBlocks = 262144)
            QJsonObject m = baseRoot;
            QJsonObject kdf = m.value(QStringLiteral("kdf")).toObject();
            kdf.insert(QStringLiteral("nbBlocks"), 999999);
            m.insert(QStringLiteral("kdf"), kdf);
            assertRejected("kdf.nbBlocks DoS cap", m);
        }
        {
            // Argon2id iteration DoS cap (> MaxKdfIterations = 10)
            QJsonObject m = baseRoot;
            QJsonObject kdf = m.value(QStringLiteral("kdf")).toObject();
            kdf.insert(QStringLiteral("nbIterations"), 99);
            m.insert(QStringLiteral("kdf"), kdf);
            assertRejected("kdf.nbIterations DoS cap", m);
        }
        {
            QJsonObject m = baseRoot;
            QJsonObject aead = m.value(QStringLiteral("aead")).toObject();
            aead.insert(QStringLiteral("nonce"),
                        QString::fromLatin1(flipOneBitBase64(aead.value(QStringLiteral("nonce")).toString())));
            m.insert(QStringLiteral("aead"), aead);
            assertRejected("aead.nonce", m);
        }
        {
            QJsonObject m = baseRoot;
            QJsonObject aead = m.value(QStringLiteral("aead")).toObject();
            aead.insert(QStringLiteral("mac"),
                        QString::fromLatin1(flipOneBitBase64(aead.value(QStringLiteral("mac")).toString())));
            m.insert(QStringLiteral("aead"), aead);
            assertRejected("aead.mac", m);
        }
        {
            // Zip-bomb DoS cap (> 32 MiB) & encoding tamper
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("uncompressedBytes"), 99999999);
            assertRejected("uncompressedBytes zip-bomb cap", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("encoding"), QStringLiteral("zlib"));
            assertRejected("encoding tamper", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("payload"),
                     QString::fromLatin1(flipOneBitBase64(m.value(QStringLiteral("payload")).toString())));
            assertRejected("payload 1-bit flip", m);
        }
        {
            QJsonObject m = baseRoot;
            m.insert(QStringLiteral("signature"),
                     QString::fromLatin1(flipOneBitBase64(m.value(QStringLiteral("signature")).toString())));
            assertRejected("signature 1-bit flip", m);
        }
        {
            // Wrong expectedPublicKey pinning
            assertRejected("wrong expectedPublicKey pinning", baseRoot, otherKp.publicKey);
        }

        // Validly-signed split-brain header/body runtimePolicy MUST still be rejected at Step 6!
        {
            RuntimePolicy weakenedHeaderPolicy = policy;
            weakenedHeaderPolicy.kiosk.lockExternalProjectArg = false;
            const QByteArray splitBrainBytes = buildCustomSignedEnvelope(project, weakenedHeaderPolicy, {}, kp);
            SealedProject::OpenedPackage out;
            QString splitErr;
            QVERIFY(!SealedProject::openSealedProjectFromBytes(splitBrainBytes, QString(), &out, &splitErr, kp.publicKey));
            QVERIFY(!splitErr.isEmpty());
        }

        // Path traversal ("../evil.txt") and Win32 reserved filename ("CON.txt") in embeddedFiles MUST fail closed
        // both during extraction (even under a valid Ed25519 signature) and during sealing!
        for (const QString &badPath : {QStringLiteral("../evil.txt"), QStringLiteral("CON.txt"),
                                       QStringLiteral("sub/NUL.png")}) {
            const QJsonObject badEmbedded{
                {badPath, QString::fromLatin1(QByteArrayLiteral("payload").toBase64())},
            };
            const QByteArray forged = buildCustomSignedEnvelope(project, policy, badEmbedded, kp);
            SealedProject::OpenedPackage out;
            QString extractErr;
            QVERIFY2(!SealedProject::openSealedProjectFromBytes(forged, QString(), &out, &extractErr, kp.publicKey),
                     qPrintable(QStringLiteral("Expected embeddedFiles rejection for %1").arg(badPath)));
            QVERIFY(!extractErr.isEmpty());

            // Also verify seal-side rejects unsafe relative asset paths
            QTemporaryDir sealDir;
            QVERIFY(sealDir.isValid());
            Project unsafeProj = project;
            unsafeProj.filePath = sealDir.filePath(QStringLiteral("unsafe.uidp"));
            unsafeProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("bad_img")},
                    {QStringLiteral("type"), QStringLiteral("ImageDisplay")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                             {QStringLiteral("w"), 64}, {QStringLiteral("h"), 64}}},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("imagePath"), badPath}}},
                },
            };
            SealedProject::SealOptions sealOpts;
            sealOpts.protection = SealedProject::Protection::Signed;
            sealOpts.signingSecretKey = kp.secretKey;
            sealOpts.embedRelativeAssets = true;
            QByteArray unusedOut;
            QString sealErr;
            QVERIFY2(!SealedProject::sealProjectToBytes(unsafeProj, sealOpts, &unusedOut, &sealErr),
                     qPrintable(QStringLiteral("Expected seal-side rejection for %1").arg(badPath)));
            QVERIFY(!sealErr.isEmpty());
        }

        // 0-byte relative asset must round-trip cleanly across seal + extract
        {
            QTemporaryDir zeroDir;
            QVERIFY(zeroDir.isValid());
            QVERIFY(QDir().mkpath(zeroDir.filePath(QStringLiteral("assets"))));
            const QString emptyAssetPath = zeroDir.filePath(QStringLiteral("assets/empty.png"));
            {
                QFile ef(emptyAssetPath);
                QVERIFY(ef.open(QIODevice::WriteOnly));
            }
            QCOMPARE(QFileInfo(emptyAssetPath).size(), 0LL);

            Project zeroProj = project;
            zeroProj.filePath = zeroDir.filePath(QStringLiteral("zero.uidp"));
            zeroProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("img_empty")},
                    {QStringLiteral("type"), QStringLiteral("ImageDisplay")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                             {QStringLiteral("w"), 64}, {QStringLiteral("h"), 64}}},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("imagePath"), QStringLiteral("assets/empty.png")}}},
                },
            };
            SealedProject::SealOptions zeroOpts;
            zeroOpts.protection = SealedProject::Protection::SealedAead;
            zeroOpts.signingSecretKey = kp.secretKey;
            zeroOpts.embedRelativeAssets = true;
            QByteArray zeroPkgBytes;
            QString zeroErr;
            QVERIFY2(SealedProject::sealProjectToBytes(zeroProj, zeroOpts, &zeroPkgBytes, &zeroErr),
                     qPrintable(zeroErr));

            SealedProject::OpenedPackage openedZero;
            QVERIFY2(SealedProject::openSealedProjectFromBytes(zeroPkgBytes, QString(), &openedZero, &zeroErr,
                                                               kp.publicKey),
                     qPrintable(zeroErr));
            QVERIFY(openedZero.extractedAssetsDir && openedZero.extractedAssetsDir->isValid());
            const QString extractedEmpty =
                QDir(openedZero.extractedAssetsDir->path()).filePath(QStringLiteral("assets/empty.png"));
            QVERIFY(QFileInfo(extractedEmpty).isFile());
            QCOMPARE(QFileInfo(extractedEmpty).size(), 0LL);
        }

        // Case-colliding embedded asset paths ("assets/A.png" + "assets/a.png") MUST fail closed on both extract & seal
        {
            const QJsonObject collidingEmbedded{
                {QStringLiteral("assets/A.png"), QString::fromLatin1(QByteArrayLiteral("upper").toBase64())},
                {QStringLiteral("assets/a.png"), QString::fromLatin1(QByteArrayLiteral("lower").toBase64())},
            };
            const QByteArray forgedCollision = buildCustomSignedEnvelope(project, policy, collidingEmbedded, kp);
            SealedProject::OpenedPackage collisionOut;
            QString collisionErr;
            QVERIFY(!SealedProject::openSealedProjectFromBytes(forgedCollision, QString(), &collisionOut,
                                                               &collisionErr, kp.publicKey));
            QVERIFY(!collisionErr.isEmpty());

            QTemporaryDir colDir;
            QVERIFY(colDir.isValid());
            QVERIFY(QDir().mkpath(colDir.filePath(QStringLiteral("assets"))));
            {
                QFile f1(colDir.filePath(QStringLiteral("assets/A.png")));
                QVERIFY(f1.open(QIODevice::WriteOnly));
                f1.write(makeTestPngBytes());
                QFile f2(colDir.filePath(QStringLiteral("assets/a.png")));
                QVERIFY(f2.open(QIODevice::WriteOnly));
                f2.write(makeTestPngBytes());
            }
            Project colProj = project;
            colProj.filePath = colDir.filePath(QStringLiteral("collide.uidp"));
            colProj.widgets = QJsonArray{
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("img_upper")},
                    {QStringLiteral("type"), QStringLiteral("ImageDisplay")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 0}, {QStringLiteral("y"), 0},
                                                             {QStringLiteral("w"), 64}, {QStringLiteral("h"), 64}}},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("imagePath"), QStringLiteral("assets/A.png")}}},
                },
                QJsonObject{
                    {QStringLiteral("id"), QStringLiteral("img_lower")},
                    {QStringLiteral("type"), QStringLiteral("ImageDisplay")},
                    {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 80}, {QStringLiteral("y"), 0},
                                                             {QStringLiteral("w"), 64}, {QStringLiteral("h"), 64}}},
                    {QStringLiteral("properties"), QJsonObject{{QStringLiteral("imagePath"), QStringLiteral("assets/a.png")}}},
                },
            };
            SealedProject::SealOptions colOpts;
            colOpts.protection = SealedProject::Protection::Signed;
            colOpts.signingSecretKey = kp.secretKey;
            colOpts.embedRelativeAssets = true;
            QByteArray unusedOut;
            QString sealColErr;
            QVERIFY(!SealedProject::sealProjectToBytes(colProj, colOpts, &unusedOut, &sealColErr));
            QVERIFY(!sealColErr.isEmpty());
        }
    }

    // =========================================================================
    // 4. Standalone Sealed App Export, Public-Key Pinning & CLI Passphrase Check
    // =========================================================================
    void sealedStandaloneAppExportAndRuntimePinning()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString srcDir = tempDir.filePath(QStringLiteral("src"));
        const QString outDir = tempDir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(srcDir));
        QVERIFY(QDir().mkpath(outDir));

        Project project;
        project.appName = QStringLiteral("SealedPinnedApp");
        project.filePath = srcDir + QStringLiteral("/app.uidp");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("lbl_ready")},
                {QStringLiteral("type"), QStringLiteral("Label")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 20}, {QStringLiteral("y"), 20},
                                                         {QStringLiteral("w"), 220}, {QStringLiteral("h"), 32}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("text"), QStringLiteral("Sealed Runtime Ready")}}},
            },
        };
        QString err;
        QVERIFY2(project.save(project.filePath, &err), qPrintable(err));

        const SealedProject::KeyPair kp1 = SealedProject::generateKeyPair();
        const SealedProject::KeyPair kp2 = SealedProject::generateKeyPair();

        ExportService::Appearance appearance;
        appearance.themeMode = FluentQt::Theme::Light;
        appearance.themeColor = QColor(0x00, 0x67, 0xC0);

        ExportService::SealExportConfig sealCfg;
        sealCfg.enabled = true;
        sealCfg.protection = SealedProject::Protection::SealedAead;
        sealCfg.publisher = QStringLiteral("PinningQA");
        sealCfg.signingSecretKey = kp1.secretKey;

        const QString exportedPath =
            ExportService::exportApplication(project, outDir, &err, true, appearance, sealCfg);
        QVERIFY2(!exportedPath.isEmpty(), qPrintable(err));

#ifdef Q_OS_MACOS
        const QDir resources(exportedPath + QStringLiteral("/Contents/Resources"));
        const QString runtimeExe = exportedPath + QStringLiteral("/Contents/MacOS/FluentHMIRuntime");
#elif defined(Q_OS_LINUX)
        QProcess tar;
        tar.start(QStringLiteral("tar"), {QStringLiteral("-xzf"), exportedPath, QStringLiteral("-C"), outDir});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        const QDir resources(exportedPath.chopped(7));
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName));
#else
        const QDir resources(exportedPath);
        const QString runtimeExe = resources.filePath(ExportService::safeName(project.appName) + QStringLiteral(".exe"));
#endif

        // Assert sealed project.uidpk exists, ZERO plaintext project.uidp, and expectedPublicKey is pinned
        const QString bundledUidpk = resources.filePath(QStringLiteral("project.uidpk"));
        const QString bundledPlain = resources.filePath(QStringLiteral("project.uidp"));
        const QString deploymentPath = resources.filePath(QStringLiteral("deployment.json"));
        QVERIFY(QFileInfo(bundledUidpk).isFile());
        QVERIFY(!QFileInfo::exists(bundledPlain));
        QVERIFY(QFileInfo(deploymentPath).isFile());

        {
            QFile df(deploymentPath);
            QVERIFY(df.open(QIODevice::ReadOnly));
            const QJsonObject depObj = QJsonDocument::fromJson(df.readAll()).object();
            QCOMPARE(depObj.value(QStringLiteral("expectedPublicKey")).toString(),
                     QString::fromLatin1(kp1.publicKey.toBase64()));
        }

        // Valid exported sealed runtime passes --check and --check-runtime
        {
            const RuntimeProcessResult res = runRuntimeProcess(runtimeExe, {QStringLiteral("--check")});
            QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 0, qPrintable(res.output));
            QVERIFY2(res.stdoutText.contains(QStringLiteral("ok:")), qPrintable(res.output));
        }
        {
            const RuntimeProcessResult res = runRuntimeProcess(runtimeExe, {QStringLiteral("--check-runtime")});
            QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 0, qPrintable(res.output));
            QVERIFY2(res.stdoutText.contains(QStringLiteral("ok-runtime:")), qPrintable(res.output));
        }

        // Swap bundled project.uidpk with a validly-signed .uidpk from a DIFFERENT Ed25519 keypair -> must FAIL!
        {
            SealedProject::SealOptions rogueOpts;
            rogueOpts.protection = SealedProject::Protection::SealedAead;
            rogueOpts.publisher = QStringLiteral("RoguePublisher");
            rogueOpts.signingSecretKey = kp2.secretKey;
            rogueOpts.embedRelativeAssets = false;
            QVERIFY2(SealedProject::sealProjectToFile(project, bundledUidpk, rogueOpts, &err), qPrintable(err));

            const RuntimeProcessResult res = runRuntimeProcess(runtimeExe, {QStringLiteral("--check")});
            QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 1,
                     qPrintable(QStringLiteral("Key pinning failed to reject rogue .uidpk! rc=%1 out=%2")
                                    .arg(res.exitCode)
                                    .arg(res.output)));
            QVERIFY2(!res.stderrText.trimmed().isEmpty(), qPrintable(res.output));
        }

        // P0 #1 Regression: Deleting project.uidpk and dropping a plaintext project.uidp MUST fail closed
        // whenever deployment.json pins expectedPublicKey!
        {
            QVERIFY(QFile::remove(bundledUidpk));
            QVERIFY2(project.save(bundledPlain, &err), qPrintable(err));

            const RuntimeProcessResult downgradeRes = runRuntimeProcess(runtimeExe, {QStringLiteral("--check")});
            QVERIFY2(downgradeRes.started && downgradeRes.normalExit && !downgradeRes.timedOut &&
                         downgradeRes.exitCode == 1,
                     qPrintable(QStringLiteral("Plaintext .uidp downgrade bypassed key pinning! rc=%1 out=%2")
                                    .arg(downgradeRes.exitCode)
                                    .arg(downgradeRes.output)));
            QVERIFY2(!downgradeRes.stderrText.trimmed().isEmpty(), qPrintable(downgradeRes.output));

            // Also verify deleting BOTH project.uidpk and project.uidp fails closed with exit 1
            QVERIFY(QFile::remove(bundledPlain));
            const RuntimeProcessResult missingRes = runRuntimeProcess(runtimeExe, {QStringLiteral("--check")});
            QVERIFY2(missingRes.started && missingRes.normalExit && !missingRes.timedOut && missingRes.exitCode == 1,
                     qPrintable(QStringLiteral("Missing bundled .uidpk did not fail closed! rc=%1 out=%2")
                                    .arg(missingRes.exitCode)
                                    .arg(missingRes.output)));
            QVERIFY2(!missingRes.stderrText.trimmed().isEmpty(), qPrintable(missingRes.output));
        }

        // P0 #2 Regression: Tampering lockExternalProjectArg from true -> false in project.uidpk header
        // and supplying an external valid .uidp CLI arg MUST fail closed before CLI routing!
        {
            RuntimePolicy lockedPolicy;
            lockedPolicy.kiosk.lockExternalProjectArg = true;
            Project lockedProj = project;
            lockedProj.runtimePolicy = lockedPolicy.toJson();

            SealedProject::SealOptions lockedOpts;
            lockedOpts.protection = SealedProject::Protection::SealedAead;
            lockedOpts.publisher = QStringLiteral("PinningQA");
            lockedOpts.signingSecretKey = kp1.secretKey;
            lockedOpts.embedRelativeAssets = false;
            QVERIFY2(SealedProject::sealProjectToFile(lockedProj, bundledUidpk, lockedOpts, &err), qPrintable(err));

            // Prepare a valid external plaintext project
            Project externalProj = project;
            externalProj.appName = QStringLiteral("ExternalAttackerApp");
            const QString externalUidp = tempDir.filePath(QStringLiteral("external_valid.uidp"));
            QVERIFY2(externalProj.save(externalUidp, &err), qPrintable(err));

            // Tamper header runtimePolicy.kiosk.lockExternalProjectArg -> false without re-signing
            QFile f(bundledUidpk);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QJsonObject envObj = QJsonDocument::fromJson(f.readAll()).object();
            f.close();
            QJsonObject polObj = envObj.value(QStringLiteral("runtimePolicy")).toObject();
            QJsonObject kioskObj = polObj.value(QStringLiteral("kiosk")).toObject();
            kioskObj.insert(QStringLiteral("lockExternalProjectArg"), false);
            polObj.insert(QStringLiteral("kiosk"), kioskObj);
            envObj.insert(QStringLiteral("runtimePolicy"), polObj);
            QFile wf(bundledUidpk);
            QVERIFY(wf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            wf.write(QJsonDocument(envObj).toJson(QJsonDocument::Compact));
            wf.close();

            const RuntimeProcessResult tamperedRes =
                runRuntimeProcess(runtimeExe, {externalUidp, QStringLiteral("--check")});
            QVERIFY2(tamperedRes.started && tamperedRes.normalExit && !tamperedRes.timedOut &&
                         tamperedRes.exitCode == 1,
                     qPrintable(QStringLiteral("Tampered lockExternalProjectArg header bypassed signature check! rc=%1 out=%2")
                                    .arg(tamperedRes.exitCode)
                                    .arg(tamperedRes.output)));
            QVERIFY2(!tamperedRes.stderrText.trimmed().isEmpty(), qPrintable(tamperedRes.output));
            QVERIFY(!tamperedRes.stdoutText.contains(QStringLiteral("ExternalAttackerApp")));
        }

        // Standalone exportSealedPackage (PassphraseAead) + FluentHMIRuntime --seal-passphrase / FHMI_SEAL_PASSPHRASE
        {
            const QString standaloneUidpk = tempDir.filePath(QStringLiteral("standalone_pass.uidpk"));
            ExportService::SealExportConfig passCfg;
            passCfg.enabled = true;
            passCfg.protection = SealedProject::Protection::PassphraseAead;
            passCfg.publisher = QStringLiteral("StandaloneQA");
            passCfg.passphrase = QStringLiteral("CiUnlock#2026");
            passCfg.signingSecretKey = kp1.secretKey;
            passCfg.kdfBlocks = 256;
            passCfg.kdfIterations = 1;

            QString fp;
            QVERIFY2(ExportService::exportSealedPackage(project, standaloneUidpk, passCfg, &err, &fp), qPrintable(err));
            QCOMPARE(fp, kp1.fingerprint);

            const QString builtRt = builtRuntimeExecutable();
            QVERIFY2(!builtRt.isEmpty() && QFileInfo::exists(builtRt), qPrintable(builtRt));

            // Right passphrase via CLI arg -> exit 0
            {
                const RuntimeProcessResult res = runRuntimeProcess(
                    builtRt, {standaloneUidpk, QStringLiteral("--check"), QStringLiteral("--seal-passphrase"),
                              passCfg.passphrase});
                QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 0, qPrintable(res.output));
                QVERIFY2(res.stdoutText.contains(QStringLiteral("ok:")), qPrintable(res.output));
            }

            // Right passphrase via FHMI_SEAL_PASSPHRASE env var -> exit 0
            {
                const RuntimeProcessResult res =
                    runRuntimeProcess(builtRt, {standaloneUidpk, QStringLiteral("--check")},
                                      {{QStringLiteral("FHMI_SEAL_PASSPHRASE"), passCfg.passphrase}});
                QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 0, qPrintable(res.output));
                QVERIFY2(res.stdoutText.contains(QStringLiteral("ok:")), qPrintable(res.output));
            }

            // Wrong passphrase -> exit 1 with diagnostic stderr
            {
                const RuntimeProcessResult res = runRuntimeProcess(
                    builtRt, {standaloneUidpk, QStringLiteral("--check"), QStringLiteral("--seal-passphrase"),
                              QStringLiteral("WrongPass!")});
                QVERIFY2(res.started && res.normalExit && !res.timedOut && res.exitCode == 1, qPrintable(res.output));
                QVERIFY2(!res.stderrText.trimmed().isEmpty(), qPrintable(res.output));
            }
        }
    }

    // =========================================================================
    // 5. 2,000-Point + 100-Alarm + Dual-Vision + 72h Virtual-Clock Stress Soak
    // =========================================================================
    void twoThousandPointDualVisionAnd72hTimerStressSoak()
    {
        const QStringList sqlConnsBefore = QSqlDatabase::connectionNames();

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString faultDir = tempDir.filePath(QStringLiteral("faults"));

        Project project;
        project.appName = QStringLiteral("IndustrialStress2000");

        // Build widgets: TCP card, dual VisionView (recordToFault), RealtimeChart, DataTable, LogBox, 72h Timer
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("tcp_stress")},
                {QStringLiteral("type"), QStringLiteral("TcpConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 160}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("mode"), QStringLiteral("客户端")}, // i18n: value
                                                           {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
                                                           {QStringLiteral("port"), 39991},
                                                           {QStringLiteral("autoConnect"), false}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("vis_a")},
                {QStringLiteral("type"), QStringLiteral("VisionView")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 340}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Cam A")},
                                                           {QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")}, // i18n: value
                                                           {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")},
                                                           {QStringLiteral("autoConnect"), false},
                                                           {QStringLiteral("recordToFault"), true}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("vis_b")},
                {QStringLiteral("type"), QStringLiteral("VisionView")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 670}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Cam B")},
                                                           {QStringLiteral("sourceMode"), QStringLiteral("本地图像/测试源")}, // i18n: value
                                                           {QStringLiteral("sourceUrl"), QStringLiteral("sim://inspection")},
                                                           {QStringLiteral("autoConnect"), false},
                                                           {QStringLiteral("recordToFault"), true}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("chart_stress")},
                {QStringLiteral("type"), QStringLiteral("RealtimeChart")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 220},
                                                         {QStringLiteral("w"), 480}, {QStringLiteral("h"), 240}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Stress Trend")},
                                                           {QStringLiteral("curveCount"), 2},
                                                           {QStringLiteral("_curve_0_name"), QStringLiteral("C0001")},
                                                           {QStringLiteral("_curve_0_parseMode"), ParseMode::DataPoint},
                                                           {QStringLiteral("_curve_0_key"), QStringLiteral("C0001")},
                                                           {QStringLiteral("_curve_1_name"), QStringLiteral("C0002")},
                                                           {QStringLiteral("_curve_1_parseMode"), ParseMode::DataPoint},
                                                           {QStringLiteral("_curve_1_key"), QStringLiteral("C0002")}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("table_stress")},
                {QStringLiteral("type"), QStringLiteral("DataTable")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 500}, {QStringLiteral("y"), 220},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 240}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Telemetry Table")}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("log_stress")},
                {QStringLiteral("type"), QStringLiteral("LogBox")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 830}, {QStringLiteral("y"), 220},
                                                         {QStringLiteral("w"), 320}, {QStringLiteral("h"), 240}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("Soak Log")}}},
            },
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("timer_72h")},
                {QStringLiteral("type"), QStringLiteral("Timer")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 470},
                                                         {QStringLiteral("w"), 248}, {QStringLiteral("h"), 132}}},
                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("title"), QStringLiteral("72h Burn-In Timer")},
                                                           {QStringLiteral("timerMode"), TimerMode::Countdown},
                                                           {QStringLiteral("durationSeconds"), 72 * 3600},
                                                           {QStringLiteral("autoRepeat"), true},
                                                           {QStringLiteral("autoStart"), false}}},
            },
        };

        // Build 2,000 logic.points: 1,600 numeric device points + 300 computed points + 100 numeric parameters
        QJsonArray points;
        QStringList devicePointNames;
        devicePointNames.reserve(1600);
        for (int i = 1; i <= 1600; ++i) {
            const QString name = QStringLiteral("P%1").arg(i, 4, 10, QLatin1Char('0'));
            devicePointNames.append(name);
            points.append(QJsonObject{
                {QStringLiteral("name"), name},
                {QStringLiteral("binding"),
                 QJsonObject{
                     {QStringLiteral("sourceCardId"), QStringLiteral("tcp_stress")},
                     {QStringLiteral("parseMode"), ParseMode::KeyValue},
                     {QStringLiteral("key"), name},
                 }},
            });
        }
        for (int i = 1; i <= 300; ++i) {
            const QString cname = QStringLiteral("C%1").arg(i, 4, 10, QLatin1Char('0'));
            const QString pA = QStringLiteral("P%1").arg(i * 2 - 1, 4, 10, QLatin1Char('0'));
            const QString pB = QStringLiteral("P%1").arg(i * 2, 4, 10, QLatin1Char('0'));
            points.append(QJsonObject{
                {QStringLiteral("name"), cname},
                {QStringLiteral("expression"),
                 QStringLiteral("T[\"%1\"] * 0.5 + T[\"%2\"] * 0.5").arg(pA, pB)},
            });
        }
        for (int i = 1; i <= 100; ++i) {
            points.append(QJsonObject{
                {QStringLiteral("name"), QStringLiteral("PARAM_%1").arg(i, 3, 10, QLatin1Char('0'))},
                {QStringLiteral("kind"), QStringLiteral("parameter")},
                {QStringLiteral("valueType"), QStringLiteral("number")},
                {QStringLiteral("initialValue"), 10.0 + double(i) * 0.1},
            });
        }
        QCOMPARE(points.size(), 2000);

        // Build 100 debounced hysteresis alarms
        QJsonArray alarms;
        for (int i = 1; i <= 100; ++i) {
            const QString pName = QStringLiteral("P%1").arg(i, 4, 10, QLatin1Char('0'));
            alarms.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("ALM_%1").arg(i, 3, 10, QLatin1Char('0'))},
                {QStringLiteral("text"), QStringLiteral("Over-limit on %1").arg(pName)},
                {QStringLiteral("level"), 2},
                {QStringLiteral("condition"), QStringLiteral("T[\"%1\"] > 80").arg(pName)},
                {QStringLiteral("clearCondition"), QStringLiteral("T[\"%1\"] < 70").arg(pName)},
                {QStringLiteral("raiseDelayMs"), 200},
                {QStringLiteral("clearDelayMs"), 200},
            });
        }
        QCOMPARE(alarms.size(), 100);

        project.logic = QJsonObject{
            {QStringLiteral("points"), points},
            {QStringLiteral("alarms"), alarms},
        };

        QString valErr;
        QVERIFY2(Project::validate(project.toJson(), &valErr), qPrintable(valErr));

        // Mount RuntimeSurface inside a scoped block so teardown & SQLite connection cleanup can be verified after
        qint64 virtualNowMs = 1700000000000LL;
        {
            RuntimeSurface surface;
            surface.build(project, true);
            RuntimeContext *ctx = surface.context();
            QVERIFY(ctx);
            ctx->setDeploymentDir(tempDir.path());
            ctx->setClock([&]() { return virtualNowMs; });

            ProjectData *pd = ctx->projectData();
            QVERIFY(pd);
            pd->setClock([&]() { return virtualNowMs; });

            FaultRecorder *fr = ctx->faultRecorder();
            QVERIFY(fr);
            fr->setClock([&]() { return virtualNowMs; });
            FaultRecorder::Config fcfg = fr->config();
            fcfg.outputDir = faultDir;
            fcfg.preTriggerSec = 3;
            fcfg.postTriggerSec = 2;
            fcfg.sampleIntervalMs = 100;
            fcfg.recordAllPoints = false;
            fcfg.selectedPoints = {QStringLiteral("P0001"), QStringLiteral("P0002"),
                                   QStringLiteral("C0001"), QStringLiteral("C0002")};
            fcfg.captureVision = true;
            fcfg.triggerOnAlarm = false; // Manual capture tested deterministically below
            fr->setConfig(fcfg);

            ctx->setActive(true);
            QString armErr;
            QVERIFY2(fr->setArmed(true, &armErr), qPrintable(armErr));

            // 1. Execute 25 full 2,000-point update bursts (50,000 point evaluations)
            DataSource stressSrc;
            stressSrc.connectionId = QStringLiteral("tcp_stress");
            stressSrc.stream = 1;

            std::vector<double> burstTimesMs;
            burstTimesMs.reserve(25);
            for (int burst = 0; burst < 25; ++burst) {
                QElapsedTimer timer;
                timer.start();
                virtualNowMs += 250;
                const QDateTime ts = QDateTime::fromMSecsSinceEpoch(virtualNowMs, QTimeZone::utc());
                // Alternate high (>80) and low (<70) across bursts to exercise hysteresis + debounce paths
                const double baseVal = (burst >= 5 && burst <= 12) ? 90.0 : 50.0;
                for (int i = 0; i < 1600; ++i) {
                    const double val = baseVal + double((i + burst) % 10) * 0.25;
                    pd->setSample(devicePointNames.at(i), val, stressSrc, DataQuality::Current, ts);
                }
                pd->evaluate();
                pd->processPendingDebounces();
                burstTimesMs.push_back(double(timer.nsecsElapsed()) / 1e6);
            }

            // Verify computed points and debounced hysteresis alarms evaluated accurately
            const double p1 = pd->sample(QStringLiteral("P0001")).value.toDouble();
            const double p2 = pd->sample(QStringLiteral("P0002")).value.toDouble();
            const double c1 = pd->sample(QStringLiteral("C0001")).value.toDouble();
            QVERIFY(std::abs(c1 - (p1 * 0.5 + p2 * 0.5)) < 1e-6);

            // Verify alarms cleared back after returning to baseVal 50.0 (<70) for >200ms debounce
            int activeAlarmCount = 0;
            for (const auto &alm : pd->alarms()) {
                if (alm.active) {
                    ++activeAlarmCount;
                }
            }
            QCOMPARE(activeAlarmCount, 0);

            std::sort(burstTimesMs.begin(), burstTimesMs.end());
            const double p50Ms = burstTimesMs[burstTimesMs.size() / 2];
            const size_t p95Idx = std::min<size_t>(burstTimesMs.size() - 1,
                                                   static_cast<size_t>(std::ceil(0.95 * double(burstTimesMs.size()))) - 1);
            const double p95Ms = burstTimesMs[p95Idx];
            qInfo().noquote() << QStringLiteral("[v019_stress] 2,000-point x 25 bursts (50,000 evals): P50=%1 ms, P95=%2 ms, Max=%3 ms")
                                     .arg(p50Ms, 0, 'f', 2)
                                     .arg(p95Ms, 0, 'f', 2)
                                     .arg(burstTimesMs.back(), 0, 'f', 2);
            QVERIFY2(p95Ms < 250.0, qPrintable(QStringLiteral("P95 burst latency too high: %1 ms").arg(p95Ms)));

            // 2. Push 120 synthetic 640x480 JPEG frames (60 per camera) & verify bounded FaultRecorder ring buffers
            const QByteArray jpegA = makeSyntheticJpeg640x480(QColor(0x15, 0x65, 0xC0));
            const QByteArray jpegB = makeSyntheticJpeg640x480(QColor(0x2E, 0x7D, 0x32));
            QVERIFY(!jpegA.isEmpty() && !jpegB.isEmpty());

            for (int f = 0; f < 60; ++f) {
                virtualNowMs += 100;
                fr->sampleNow();
                fr->pushVisionFrame(QStringLiteral("vis_a"), QStringLiteral("Cam A"), virtualNowMs, jpegA, 640, 480,
                                    QStringLiteral("{\"frame\":%1}").arg(f));
                fr->pushVisionFrame(QStringLiteral("vis_b"), QStringLiteral("Cam B"), virtualNowMs, jpegB, 640, 480,
                                    QStringLiteral("{\"frame\":%1}").arg(f));
            }

            const FaultRecorder::Status preCaptureStatus = fr->status();
            // preTriggerSec = 3s at 100ms interval -> ring must remain strictly bounded (~30-36 frames, never unbounded)
            QVERIFY2(preCaptureStatus.bufferedFrameCount > 0 && preCaptureStatus.bufferedFrameCount <= 45,
                     qPrintable(QStringLiteral("Unexpected bufferedFrameCount: %1").arg(preCaptureStatus.bufferedFrameCount)));

            // Trigger manual fault capture and push post-trigger frames
            QString trigErr;
            QVERIFY2(fr->triggerManual(QStringLiteral("2000pt Dual-Vision Soak Trigger"), &trigErr), qPrintable(trigErr));
            for (int post = 0; post < 12; ++post) {
                virtualNowMs += 200;
                fr->sampleNow();
                fr->pushVisionFrame(QStringLiteral("vis_a"), QStringLiteral("Cam A"), virtualNowMs, jpegA, 640, 480,
                                    QStringLiteral("{\"post\":%1}").arg(post));
                fr->pushVisionFrame(QStringLiteral("vis_b"), QStringLiteral("Cam B"), virtualNowMs, jpegB, 640, 480,
                                    QStringLiteral("{\"post\":%1}").arg(post));
                fr->stepCapture();
            }
            if (fr->isCapturingPost()) {
                QVERIFY(fr->finalizeActiveCapture(&trigErr));
            }
            fr->flush();
            QCoreApplication::processEvents();

            const FaultRecorder::Status postStatus = fr->status();
            QVERIFY(postStatus.capturedFaultCount >= 1);
            QVERIFY(postStatus.lastFaultId > 0);
            QString qErr;
            const auto keyframes = HistoryStore::queryFaultKeyframes(fr->effectiveSqlitePath(), postStatus.lastFaultId, &qErr);
            QVERIFY2(qErr.isEmpty(), qPrintable(qErr));
            // Bounded keyframes (pre/trigger/post per camera -> 2..6 keyframes, strictly << 120 pushed frames!)
            QVERIFY2(keyframes.size() >= 2 && keyframes.size() <= 10,
                     qPrintable(QStringLiteral("Unexpected keyframe count: %1").arg(keyframes.size())));

            // 3. Advance virtual clock across 72 hours (259,200,000 ms) with 72h autoRepeat Timer -> zero drift!
            auto *timer72h = dynamic_cast<TimerWidget *>(ctx->registeredWidget(QStringLiteral("timer_72h")));
            QVERIFY(timer72h);
            QSignalSpy expiredSpy(timer72h, &TimerWidget::expired);
            QVERIFY(timer72h->start(false));
            QCOMPARE(timer72h->phase(), TimerWidget::Phase::Running);
            QCOMPARE(timer72h->latchedDurationMs(), 259200000LL);

            constexpr qint64 kOneHourMs = 3600LL * 1000LL;
            for (int hour = 1; hour <= 71; ++hour) {
                virtualNowMs += kOneHourMs;
                ctx->tickTimers();
                QCOMPARE(expiredSpy.count(), 0);
                QCOMPARE(timer72h->elapsedMs(), qint64(hour) * kOneHourMs);
                QCOMPARE(timer72h->remainingMs(), 259200000LL - qint64(hour) * kOneHourMs);
            }
            // Exact 72nd hour -> fires 1st expiration with zero drift
            virtualNowMs += kOneHourMs;
            ctx->tickTimers();
            QCOMPARE(expiredSpy.count(), 1);
            QCOMPARE(timer72h->phase(), TimerWidget::Phase::Running); // autoRepeat continues
            QCOMPARE(timer72h->elapsedMs(), 0LL);

            // Advance another 72 hours -> fires exact 2nd cycle
            virtualNowMs += 259200000LL;
            ctx->tickTimers();
            QCOMPARE(expiredSpy.count(), 2);

            // Clean teardown
            fr->stop();
            ctx->setActive(false);
            surface.clear();
        }

        QCoreApplication::processEvents();
        QCOMPARE(QSqlDatabase::connectionNames(), sqlConnsBefore);
    }

    // =========================================================================
    // 6. 3 Industry Benchmark Templates (0 Issues) & Dialog Geometry Audit
    // =========================================================================
    void industryBenchmarkTemplatesAndDialogGeometry()
    {
        auto &pluginReg = SidecarPluginRegistry::instance();
        const QString prevPluginDir = pluginReg.activeProjectDir();
        const auto regGuard = qScopeGuard([&]() {
            pluginReg.discoverPluginsForProjectDir(prevPluginDir);
        });

        const QStringList templates = {
            QStringLiteral("bms-ate-aging-bench.uidp"),
            QStringLiteral("servo-drive-commissioning-bench.uidp"),
            QStringLiteral("plc-vision-eol-station.uidp"),
        };

        for (const QString &fileName : templates) {
            const QString path = examplePath(fileName);
            QVERIFY2(QFileInfo(path).isFile(), qPrintable(path));
            pluginReg.discoverPluginsForProjectPath(path);

            Project proj;
            QString err;
            QVERIFY2(Project::load(path, &proj, &err),
                     qPrintable(QStringLiteral("%1 load failed: %2").arg(fileName, err)));
            QVERIFY2(Project::validate(proj.toJson(), &err),
                     qPrintable(QStringLiteral("%1 validate failed: %2").arg(fileName, err)));

            const auto issues = collectProjectIssues(proj);
            QStringList issueSummary;
            for (const auto &iss : issues) {
                issueSummary.append(QStringLiteral("[%1] %2: %3").arg(iss.code, iss.ownerKey, iss.message));
            }
            QVERIFY2(issues.isEmpty(),
                     qPrintable(QStringLiteral("%1 has %2 issues:\n%3")
                                    .arg(fileName)
                                    .arg(issues.size())
                                    .arg(issueSummary.join(QLatin1Char('\n')))));

            RuntimeSurface surface;
            surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
            surface.build(proj, true);
            surface.context()->setActive(true);
            QVERIFY(surface.context()->isActive());
            QVERIFY(!surface.widgets().isEmpty());
            surface.context()->setActive(false);
            surface.clear();
        }

        // Dialog Geometry Audit inside a 1200x800 host widget
        QWidget host;
        host.resize(1200, 800);
        host.show();
        QApplication::processEvents();

        // 1. SealedExportDialog (both default SealedAead & PassphraseAead modes)
        {
            SealedExportDialog dlg(&host);
            bool inspected = false;
            QString geomErr;
            QTimer::singleShot(30, &dlg, [&]() {
                QApplication::processEvents();
                inspected = true;
                geomErr = inspectDialogControlGeometry(&dlg, QStringLiteral("SealedExportDialog(default)"));
                if (geomErr.isEmpty()) {
                    // Switch to PassphraseAead so PasswordLineEdits become visible & audited too
                    if (auto *protCombo = dlg.findChild<FluentQt::ComboBox *>(QStringLiteral("sealProtectionCombo"))) {
                        const int passIdx = protCombo->findData(2); // kModePassphraseAead
                        if (passIdx >= 0) {
                            protCombo->setCurrentIndex(passIdx);
                            QApplication::processEvents();
                            geomErr = inspectDialogControlGeometry(&dlg, QStringLiteral("SealedExportDialog(PassphraseAead)"));
                        }
                    }
                }
                dlg.reject();
            });
            dlg.exec();
            QVERIFY(inspected);
            QVERIFY2(geomErr.isEmpty(), qPrintable(geomErr));
        }

        // 2. TemplateGalleryDialog
        {
            const auto entries = TemplateGalleryDialog::defaultTemplates(QStringLiteral(FHMI_EXAMPLES_DIR));
            QVERIFY(entries.size() >= 3);
            TemplateGalleryDialog dlg(entries, &host);
            bool inspected = false;
            QString geomErr;
            QTimer::singleShot(30, &dlg, [&]() {
                QApplication::processEvents();
                inspected = true;
                geomErr = inspectDialogControlGeometry(&dlg, QStringLiteral("TemplateGalleryDialog"));
                dlg.reject();
            });
            dlg.exec();
            QVERIFY(inspected);
            QVERIFY2(geomErr.isEmpty(), qPrintable(geomErr));
        }

        host.hide();
    }

    void sealedDeploymentAllowsPluginAutoConnect()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString deployDir = tempDir.filePath(QStringLiteral("sealed_deploy"));
        const QString pluginDir = deployDir + QStringLiteral("/plugins/test.sealedauto.fhmiplugin");
        QVERIFY(QDir().mkpath(pluginDir));

        const QJsonObject manifest{
            {QStringLiteral("formatVersion"), 1},
            {QStringLiteral("protocolVersion"), QStringLiteral("1.0")},
            {QStringLiteral("pluginId"), QStringLiteral("test.sealedauto")},
            {QStringLiteral("name"), QStringLiteral("Sealed AutoConnect Test")},
            {QStringLiteral("entry"), QJsonObject{{QStringLiteral("type"), QStringLiteral("python3")},
                                                  {QStringLiteral("command"), QStringLiteral("echo_plugin.py")}}},
        };
        {
            QFile mf(pluginDir + QStringLiteral("/plugin.json"));
            QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented)),
                     QJsonDocument(manifest).toJson(QJsonDocument::Indented).size());
        }
        {
            const QByteArray py =
                "import json, sys\n"
                "for line in sys.stdin:\n"
                "    line = line.strip()\n"
                "    if not line:\n"
                "        continue\n"
                "    req = json.loads(line)\n"
                "    rid = req.get('id')\n"
                "    m = req.get('method', '')\n"
                "    if m == 'hello':\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'protocolVersion':'1.0','capabilities':['poll']}}) + '\\n')\n"
                "    elif m == 'shutdown':\n"
                "        sys.stdout.write(json.dumps({'jsonrpc':'2.0','id':rid,'result':{'ok':True}}) + '\\n')\n"
                "        sys.stdout.flush()\n"
                "        break\n"
                "    sys.stdout.flush()\n";
            QFile pf(pluginDir + QStringLiteral("/echo_plugin.py"));
            QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(pf.write(py), py.size());
        }

        // Write ONLY project.uidpk (zero project.uidp) in deployDir.
        Project project;
        project.appName = QStringLiteral("SealedPluginAutoConnect");
        project.widgets = QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("sealedPlugCard")},
                {QStringLiteral("type"), QStringLiteral("PluginConfigCard")},
                {QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 10},
                                                         {QStringLiteral("w"), 380}, {QStringLiteral("h"), 200}}},
                {QStringLiteral("properties"),
                 QJsonObject{{QStringLiteral("pluginId"), QStringLiteral("test.sealedauto")},
                             {QStringLiteral("autoConnect"), true},
                             {QStringLiteral("autoReconnect"), false}}},
            },
        };
        SealedProject::KeyPair kp = SealedProject::generateKeyPair();
        SealedProject::SealOptions opts;
        opts.protection = SealedProject::Protection::SealedAead;
        opts.publisher = QStringLiteral("SealedPluginQA");
        opts.signingSecretKey = kp.secretKey;
        opts.embedRelativeAssets = false;
        QString err;
        const QString uidpkPath = QDir(deployDir).filePath(QStringLiteral("project.uidpk"));
        QVERIFY2(SealedProject::sealProjectToFile(project, uidpkPath, opts, &err), qPrintable(err));
        QVERIFY(QFileInfo(uidpkPath).isFile());
        QVERIFY(!QFileInfo(QDir(deployDir).filePath(QStringLiteral("project.uidp"))).exists());
        project.filePath = uidpkPath;

        auto &reg = SidecarPluginRegistry::instance();
        reg.discoverPluginsForProjectDir(deployDir);
        auto regGuard = qScopeGuard([&reg]() { reg.discoverPluginsForProjectDir(QString()); });
        const auto found = reg.findPlugin(QStringLiteral("test.sealedauto"));
        QVERIFY(found.has_value());
        QCOMPARE(found->sourceTier, QStringLiteral("project"));

        RuntimeSurface surface;
        surface.context()->setDeploymentDir(deployDir);
        surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::Normal);
        surface.build(project, true);
        QVERIFY(!surface.context()->isSelfCheck());

        // Sealed standalone deployment must allow bundled project-tier plugin autoConnect.
        QTRY_VERIFY_WITH_TIMEOUT(surface.context()->providerHost()->connected(QStringLiteral("sealedPlugCard")), 5000);
        surface.clear();

        // Unsaved template copy (empty filePath + assetBaseDirOverride) must preserve project-tier
        // plugin discovery across RuntimeContext::configureData() when starting preview.
        Project unsavedTemplate = project;
        unsavedTemplate.filePath.clear();
        unsavedTemplate.setAssetBaseDir(deployDir);
        surface.context()->setDeploymentDir(QString());
        surface.context()->setRuntimeMode(RuntimeContext::RuntimeMode::SelfCheck);
        surface.build(unsavedTemplate, true);
        const auto templateFound = reg.findPlugin(QStringLiteral("test.sealedauto"));
        QVERIFY(templateFound.has_value());
        QCOMPARE(templateFound->sourceTier, QStringLiteral("project"));
        surface.clear();
    }
};

int main(int argc, char *argv[])
{
#ifdef _WIN32
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto comGuard = qScopeGuard([comHr]() {
        if (SUCCEEDED(comHr)) {
            CoUninitialize();
        }
    });
#endif

    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    TestV019SealedStress tc;
    QTEST_SET_MAIN_SOURCE_PATH

    QStringList args = QCoreApplication::arguments();
    bool hasOutputFlag = false;
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QLatin1String("-o")) {
            hasOutputFlag = true;
            break;
        }
    }

    QTemporaryDir logDir;
    QString logFilePath;
    if (!hasOutputFlag && logDir.isValid()) {
        logFilePath = logDir.filePath(QStringLiteral("qtest.log"));
        args << QStringLiteral("-o") << (logFilePath + QStringLiteral(",txt"));
    }

    const int rc = QTest::qExec(&tc, args);

    if (!logFilePath.isEmpty()) {
        QFile logFile(logFilePath);
        if (logFile.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = logFile.readAll();
            if (!bytes.isEmpty()) {
                const size_t written = std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
                std::fflush(stdout);
#ifdef _WIN32
                if (written < size_t(bytes.size())) {
                    const char *ptr = bytes.constData() + written;
                    size_t rem = size_t(bytes.size()) - written;
                    while (rem > 0) {
                        const unsigned int chunk = static_cast<unsigned int>(std::min<size_t>(rem, 65536));
                        const int n = _write(_fileno(stdout), ptr, chunk);
                        if (n <= 0) {
                            break;
                        }
                        ptr += n;
                        rem -= size_t(n);
                    }
                }
#else
                Q_UNUSED(written);
#endif
            }
        }
    }

    return rc;
}

#include "tst_v019_sealed_stress.moc"
