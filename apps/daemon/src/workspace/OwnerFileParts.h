#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QTimer>

namespace faifocode::daemon {

class OwnerWorkspaceFiles;

// ADR 0144 "Large files travel in parts" (`fs.parts/1`): a file that does not fit one reply
// frame is read and saved in parts of at most OwnerWorkspaceFiles::maximumPartBytes, up to
// OwnerWorkspaceFiles::maximumFileBytes in total.
//
// Every part of a read names the file's revision, and a file that changes between parts fails
// the read. An upload stays in memory until its commit, which checks the size, the digest and
// the content being replaced and then replaces the file atomically. An upload that never
// commits therefore leaves nothing on the disk.
class OwnerFileParts final {
  public:
    static constexpr int maximumUploads = 4;
    static constexpr qint64 idleMilliseconds = 120'000;

    OwnerFileParts();

    [[nodiscard]] static bool handles(const QString& type);
    // `files` checks every path; `clientId` owns the uploads it begins. A request that is
    // `tooLate` begins nothing, and drops the upload it belongs to: its client has given up.
    [[nodiscard]] QJsonObject handle(const OwnerWorkspaceFiles& files, const QString& type,
                                     const QJsonObject& payload, const QString& clientId,
                                     bool tooLate = false);
    [[nodiscard]] int uploads() const { return int(uploads_.size()); }

  private:
    struct Upload final {
        QString clientId;
        QString path;
        QString target; // Where the path led when the upload began.
        QJsonObject request;
        qint64 size{0};
        QByteArray bytes;
        QElapsedTimer idle;
    };

    [[nodiscard]] static QJsonObject read(const OwnerWorkspaceFiles& files, const QString& path,
                                          const QJsonObject& payload);
    [[nodiscard]] QJsonObject begin(const QString& path, const QString& target,
                                    const QJsonObject& payload, const QString& clientId);
    [[nodiscard]] QJsonObject append(const QString& id, const QJsonObject& payload);
    void expire();

    QHash<QString, Upload> uploads_;
    QTimer expiry_;
};

} // namespace faifocode::daemon
