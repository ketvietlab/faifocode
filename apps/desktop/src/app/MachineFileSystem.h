#pragma once

#include "core/WorkspaceFileSystem.h"
#include <QJsonObject>
#include <QPointer>

#include <functional>

namespace faifocode::remote {
class DaemonClient;
} // namespace faifocode::remote

namespace faifocode {

// ADR 0144 phase 3: a machine window's files, through the fs.* operations of the machine's
// daemon. Only the owner's local socket (the SSH forward) accepts them.
class MachineFileSystem final : public WorkspaceFileSystem {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& reply, const QString& error)>;
    // Sends one fs.* request; `reply` runs once, with an error when the machine did not answer.
    using Call =
        std::function<void(const QString& type, const QJsonObject& payload, const Reply& reply)>;
    using HasFeature = std::function<bool(const QString& feature)>;

    // What fs.read and fs.write carry, and each part of a larger file.
    static constexpr qint64 partBytes = 512 * 1024;
    // The daemon's limit for a file in parts (fs.parts/1).
    static constexpr qint64 partsLimitBytes = 16 * 1024 * 1024;

    MachineFileSystem(remote::DaemonClient* daemon, QString machineName, QObject* parent = nullptr);
    MachineFileSystem(Call call, HasFeature hasFeature, QString machineName,
                      QObject* parent = nullptr);

    // Whether the machine's daemon offers fs.* (fs/1 at daemon.hello).
    [[nodiscard]] static bool supportedBy(const remote::DaemonClient* daemon);

    [[nodiscard]] QString machineName() const override { return machineName_; }
    [[nodiscard]] qint64 maximumFileBytes() const override {
        return hasParts() ? partsLimitBytes : partBytes;
    }
    void list(const QString& directory, QObject* context, ListCallback callback) override;
    [[nodiscard]] Status stat(const QString& path) override;
    [[nodiscard]] ReadResult read(const QString& path) override;
    // At least the first 8 KiB, enough to tell text from binary content.
    [[nodiscard]] ReadResult sample(const QString& path);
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

    [[nodiscard]] bool hasParts() const;
    [[nodiscard]] QString tooLarge() const;
    [[nodiscard]] ReadResult readParts(const QString& path);
    [[nodiscard]] Result writeParts(const QString& path, const QByteArray& bytes,
                                    const QByteArray& expectedSha256, bool createOnly);

    QPointer<remote::DaemonClient> daemon_;
    Call call_;
    HasFeature hasFeature_;
    QString machineName_;
};

} // namespace faifocode
