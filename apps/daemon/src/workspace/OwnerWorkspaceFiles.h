#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

class QFile;

namespace faifocode::daemon {

// ADR 0144 phase 3: the `fs.*` operations a machine window's Explorer and editor use. They are
// for the owner on the daemon's local socket only; SessionHost refuses them on every other
// route. Unlike ReadOnlyWorkspaceFiles they filter nothing a shell on the account could read,
// and they write.
//
// Every path is absolute and must resolve inside one of `roots` (the registered checkouts and
// the worktrees the daemon knows), so a window cannot be pointed at the rest of the disk.
class OwnerWorkspaceFiles final {
  public:
    // One frame carries this much as base64 (ADR 0115 limits a frame to 1 MiB): all of what
    // fs.read and fs.write take, and each part of OwnerFileParts.
    static constexpr qsizetype maximumPartBytes = 512 * 1024;
    // The largest file that opens or saves in parts.
    static constexpr qsizetype maximumFileBytes = 16 * 1024 * 1024;
    static constexpr int maximumEntries = 5'000;

    // Leaves out the roots that are not in place.
    explicit OwnerWorkspaceFiles(const QStringList& roots);

    // Roots are registered resolved. One that now is a link, or on Unix passes through one, was
    // replaced since and may lead anywhere. A checkout that moved and left a link behind cannot be
    // told from that, so it has to be added again where it is now.
    [[nodiscard]] static bool rootInPlace(const QString& root);

    [[nodiscard]] static bool handles(const QString& type);
    [[nodiscard]] QJsonObject handle(const QString& type, const QJsonObject& payload) const;
    // The cleaned path when it lies inside a root; otherwise empty and `failure` says why.
    [[nodiscard]] QString checked(const QString& supplied, QJsonObject* failure) const;
    // Opens the regular file at `target`, which resolvedInside() returned, for reading. A link, a
    // pipe or a device is refused without waiting for it, also when it takes the place of the
    // file or of a folder on the way after `target` was resolved.
    [[nodiscard]] bool openRegular(const QString& target, QFile* file) const;
    // Replaces `path`, which checked() returned, atomically. `request` may carry create_only and
    // expected_sha256.
    [[nodiscard]] QJsonObject replace(const QString& path, const QByteArray& bytes,
                                      const QJsonObject& request) const;
    // The cleaned path of an existing folder inside a root, where a terminal may start;
    // otherwise empty and `failure` says why.
    [[nodiscard]] QString directory(const QString& supplied, QJsonObject* failure) const;

    // Where `supplied` leads once links are followed, when that is inside a root; else empty.
    [[nodiscard]] QString resolvedInside(const QString& supplied) const;
    // The outermost root that holds the resolved path `target`, else empty. Checkouts nest; going
    // down from this one leaves no folder on the way unexamined.
    [[nodiscard]] QString outermostRoot(const QString& target) const;

  private:
    [[nodiscard]] QJsonObject list(const QString& path) const;
    [[nodiscard]] QJsonObject stat(const QString& path) const;
    [[nodiscard]] QJsonObject read(const QString& path) const;
    [[nodiscard]] QJsonObject write(const QString& path, const QJsonObject& payload) const;
    [[nodiscard]] QJsonObject rename(const QString& from, const QString& to) const;
    [[nodiscard]] QJsonObject remove(const QString& path) const;
    [[nodiscard]] QJsonObject makeDirectory(const QString& path) const;
    [[nodiscard]] bool isRoot(const QString& path) const;
    // Whether the resolved path `target` is a root or lies below one.
    [[nodiscard]] bool holds(const QString& target) const;
    // Whether the folder of `path` lies inside a root: where removing or renaming it acts.
    [[nodiscard]] bool holdsEntry(const QString& path) const;

    QStringList roots_;
};

} // namespace faifocode::daemon
