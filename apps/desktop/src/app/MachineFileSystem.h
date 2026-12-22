#pragma once

#include "core/WorkspaceFileSystem.h"
#include <QJsonObject>
#include <QPointer>

namespace faifocode::remote {
class DaemonClient;
} // namespace faifocode::remote

namespace faifocode {

// ADR 0144 phase 3: a machine window's files, through the fs.* operations of the machine's
// daemon. Only the owner's local socket (the SSH forward) accepts them.
class MachineFileSystem final : public WorkspaceFileSystem {
    Q_OBJECT

  public:
    MachineFileSystem(remote::DaemonClient* daemon, QString machineName, QObject* parent = nullptr);

    // Whether the machine's daemon offers fs.* (fs/1 at daemon.hello).
    [[nodiscard]] static bool supportedBy(const remote::DaemonClient* daemon);

    [[nodiscard]] QString machineName() const override { return machineName_; }
    [[nodiscard]] qint64 maximumFileBytes() const override { return 512 * 1024; }
    void list(const QString& directory, QObject* context, ListCallback callback) override;
    [[nodiscard]] Status stat(const QString& path) override;
    [[nodiscard]] ReadResult read(const QString& path) override;
    [[nodiscard]] Result write(const QString& path, const QByteArray& bytes,
                               const QByteArray& expectedSha256, bool createOnly) override;
    [[nodiscard]] Result rename(const QString& from, const QString& to) override;
    [[nodiscard]] Result moveToTrash(const QString& path) override;
    [[nodiscard]] Result makeDirectory(const QString& path) override;
    void showDirectories(const QStringList& directories) override;

  signals:
    // This window itself created, renamed, removed or wrote an entry.
    void entryChanged();
    // A file was read, written or renamed, so the window's open files may be others now.
    void fileUsed();
    void directoriesShown(const QStringList& directories);

  private:
    // Sends `type` and waits for the reply with user input held back. DaemonClient bounds every
    // fs.* call, so the wait ends.
    [[nodiscard]] QJsonObject request(const QString& type, const QJsonObject& payload,
                                      QString* error);
    // A change that succeeded makes the Explorer list `path`'s folder again.
    [[nodiscard]] Result changed(const QString& type, const QJsonObject& payload,
                                 const QString& path);

    QPointer<remote::DaemonClient> daemon_;
    QString machineName_;
};

} // namespace faifocode
