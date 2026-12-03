#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

class QProcess;

namespace fhmi {

// Replaces this installation with a downloaded package.
//
// A running program cannot replace its own files on Windows, so the swap is left to a small
// helper (a shell script on macOS, PowerShell on Windows) that waits for the studio to exit,
// moves the old installation aside, moves the new one into its place and handles cleanup
// and optional relaunch. If the second move fails the old installation is moved back.
// Everything happens in a staging folder beside the installation, so each move is a rename
// on one volume. On Linux the installation is a .deb's: once the studio has exited, apt
// installs the downloaded package, as root through pkexec.
class UpdateInstaller : public QObject
{
    Q_OBJECT

  public:
    explicit UpdateInstaller(QObject *parent = nullptr);
    ~UpdateInstaller() override;

    // What an update replaces: FluentHMI Studio.app on macOS, the folder holding
    // FluentHMIStudio.exe on Windows, /opt/FluentHMIStudio on Linux. Empty when this is not
    // a packaged installation (a build tree, or a platform without packages).
    static QString installRoot();
    // Beside installRoot() (on Linux in the user's cache); downloads and the unpacked package
    // go here. It exists only while an update is under way or waiting to be installed.
    static QString stagingDir();
    // Whether this installation can replace itself; `reason` says why not. Leaves nothing
    // behind.
    static bool canInstall(QString *reason);
    // What the helper left after an update that did not complete, or empty. Removes the
    // staging folder it reads it from when nothing else must stay behind.
    static QString takeFailureReport(const QString &staging = stagingDir());
    // Notice written when an update succeeded on Windows but some user files collided with the
    // new package or could not be moved back and were kept in a backup folder.
    static QString takeRestoreNotice();

    // Unpacks the package (a .deb stays as it is); answers with prepared() or failed().
    void prepare(const QString &package);
    bool isPrepared() const { return !m_newRoot.isEmpty(); }
    void cancel();
    // cancel(), and removes the staging folder with whatever was downloaded or unpacked.
    void discard();
    // Starts the helper. The caller must then exit; the swap waits for this process to end.
    bool launch(bool relaunch, QString *error);
    // Scripts run after Studio exits, exposed for testing on temporary installations.
    static QByteArray macSwapScript();
    static QByteArray windowsSwapScript();

  signals:
    void prepared();
    void failed(const QString &message);

  private:
    QString findNewRoot(const QString &dir) const;

    QProcess *m_unpack = nullptr;
    QString m_newRoot;
    QByteArray m_packageDigest; // of the .deb, for the root installer's own check
};

} // namespace fhmi
