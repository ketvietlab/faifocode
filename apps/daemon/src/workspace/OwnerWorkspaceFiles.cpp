#include "workspace/OwnerWorkspaceFiles.h"
#include "workspace/OwnerTrash.h"
#include "workspace/ReadOnlyWorkspaceFileAccess.h"

#include "core/PathLinks.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QJsonObject failed(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

// Left for the answer to reach the client, as for Git commands.
constexpr double answerMarginMilliseconds = 1'000;

QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool inside(const QString& path, const QString& root) {
    return path == root || path.startsWith(root.endsWith('/') ? root : root + '/');
}

// The path as the file system resolves it: the nearest existing ancestor resolved through every
// link, with the part that does not exist yet appended. Empty when a link leads nowhere: what is
// written there lands wherever the link points.
QString resolved(const QString& path) {
    QString existing = path;
    QStringList missing;
    while (!QFileInfo::exists(existing) && !path_links::isLink(existing)) {
        const QString parent = QFileInfo(existing).path();
        if (parent == existing)
            return {};
        missing.prepend(QFileInfo(existing).fileName());
        existing = parent;
    }
    QString result = path_links::resolvedPath(existing);
    if (result.isEmpty())
        return {};
    for (const auto& part : missing)
        result = QDir(result).filePath(part);
    return result;
}

QJsonObject outsideWorkspace() {
    return failed("outside_workspace", "The path is not in a repository added on this machine.");
}

} // namespace

OwnerWorkspaceFiles::OwnerWorkspaceFiles(const QStringList& roots) {
    for (const auto& root : roots) {
        if (!rootInPlace(root))
            continue;
        const QString canonical = path_links::resolvedPath(root);
        if (!canonical.isEmpty() && !roots_.contains(canonical))
            roots_.append(canonical);
    }
}

// Every folder below the root is opened in turn without following a link (on Windows each is
// checked just before the file is opened), so a link put in the way after `target` was resolved is
// refused.
bool OwnerWorkspaceFiles::openRegular(const QString& target, QFile* file) const {
    const QString outermost = outermostRoot(target);
    qint64 size = 0;
    return !outermost.isEmpty() &&
           workspace_file_access::openBeneath(outermost, target.mid(outermost.size()), file,
                                              &size) == workspace_file_access::OpenResult::Opened;
}

QString OwnerWorkspaceFiles::outermostRoot(const QString& target) const {
    QString outermost;
    for (const auto& root : roots_)
        if (inside(target, root) && (outermost.isEmpty() || root.size() < outermost.size()))
            outermost = root;
    return outermost;
}

bool OwnerWorkspaceFiles::rootInPlace(const QString& root) {
    // Qt does not resolve a Windows junction, so the folder itself is looked at as well.
    return !root.isEmpty() && QFileInfo(root).canonicalFilePath() == root &&
           !path_links::isLink(root);
}

bool OwnerWorkspaceFiles::handles(const QString& type) {
    return type.startsWith(QStringLiteral("fs."));
}

bool OwnerWorkspaceFiles::tooLate(const QString& type, const QJsonObject& payload,
                                  const std::chrono::steady_clock::time_point counted) {
    static const QSet<QString> changes{
        QStringLiteral("fs.write"),      QStringLiteral("fs.write_begin"),
        QStringLiteral("fs.write_part"), QStringLiteral("fs.write_commit"),
        QStringLiteral("fs.mkdir"),      QStringLiteral("fs.rename"),
        QStringLiteral("fs.remove")};
    const QJsonValue timeout = payload.value("timeout_ms");
    if (!changes.contains(type) || !timeout.isDouble())
        return false;
    const std::chrono::duration<double, std::milli> age =
        std::chrono::steady_clock::now() - counted;
    return age.count() + answerMarginMilliseconds >= timeout.toDouble();
}

QJsonObject OwnerWorkspaceFiles::tooLateAnswer() {
    return failed("fs_expired", "This change reached the machine too late, so nothing was changed. "
                                "Try again.");
}

QJsonObject OwnerWorkspaceFiles::handle(const QString& type, const QJsonObject& payload) const {
    QJsonObject failure;
    const QString path = checked(payload.value("path").toString(), &failure);
    if (path.isEmpty())
        return failure;
    if (type == "fs.list")
        return list(path);
    if (type == "fs.stat")
        return stat(path);
    if (type == "fs.read")
        return read(path);
    if (type == "fs.write")
        return write(path, payload);
    if (type == "fs.remove")
        return remove(path);
    if (type == "fs.mkdir")
        return makeDirectory(path);
    if (type == "fs.rename") {
        const QString target = checked(payload.value("to").toString(), &failure);
        return target.isEmpty() ? failure : rename(path, target);
    }
    return failed("unknown_operation", "Unknown file operation.");
}

QString OwnerWorkspaceFiles::checked(const QString& supplied, QJsonObject* failure) const {
    if (!QDir::isAbsolutePath(supplied) || supplied.contains(QChar(0))) {
        *failure = failed("invalid_path", "Enter an absolute path on this machine.");
        return {};
    }
    const QString path = QDir::cleanPath(supplied);
    if (holds(resolved(path)))
        return path;
    *failure = outsideWorkspace();
    return {};
}

QString OwnerWorkspaceFiles::resolvedInside(const QString& supplied) const {
    if (!QDir::isAbsolutePath(supplied) || supplied.contains(QChar(0)))
        return {};
    const QString target = resolved(QDir::cleanPath(supplied));
    return holds(target) ? target : QString{};
}

bool OwnerWorkspaceFiles::holds(const QString& target) const {
    return !target.isEmpty() && std::any_of(roots_.cbegin(), roots_.cend(),
                                            [&](const auto& root) { return inside(target, root); });
}

// Removing and renaming act on a name in its folder, not on what that name leads to: links on the
// way may have taken the folder out of the checkout although the entry leads back into it.
bool OwnerWorkspaceFiles::holdsEntry(const QString& path) const {
    return holds(resolved(QFileInfo(path).path()));
}

QString OwnerWorkspaceFiles::directory(const QString& supplied, QJsonObject* failure) const {
    const QString path = checked(supplied, failure);
    if (path.isEmpty() || QFileInfo(path).isDir())
        return path;
    *failure = failed("not_found", "The folder no longer exists.");
    return {};
}

bool OwnerWorkspaceFiles::isRoot(const QString& path) const {
    return roots_.contains(resolved(path));
}

QJsonObject OwnerWorkspaceFiles::list(const QString& path) const {
    const QFileInfo directory(path);
    if (!directory.isDir())
        return failed("not_found", "The folder no longer exists.");
    const auto entries = QDir(path).entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::NoSort);
    QJsonArray result;
    for (const auto& entry : entries) {
        if (result.size() == maximumEntries)
            break;
        result.append(QJsonObject{{"name", entry.fileName()},
                                  {"directory", entry.isDir()},
                                  {"size", entry.isDir() ? 0 : entry.size()}});
    }
    return {{"ok", true}, {"entries", result}, {"truncated", entries.size() > maximumEntries}};
}

QJsonObject OwnerWorkspaceFiles::stat(const QString& path) const {
    const QString target = resolvedInside(path);
    if (target.isEmpty())
        return outsideWorkspace();
    const QFileInfo entry(target);
    if (!entry.exists())
        return {{"ok", true}, {"exists", false}};
    QJsonObject result{{"ok", true},
                       {"exists", true},
                       {"directory", entry.isDir()},
                       {"size", entry.isDir() ? 0 : entry.size()}};
    if (entry.isFile() && entry.size() <= maximumFileBytes) {
        QFile file;
        if (openRegular(target, &file))
            result.insert("sha256", sha256(file.readAll()));
    }
    return result;
}

QJsonObject OwnerWorkspaceFiles::read(const QString& path) const {
    if (!QFileInfo(path).isFile())
        return failed("not_found", "The file no longer exists.");
    QFile file;
    if (!openRegular(resolvedInside(path), &file))
        return failed("unreadable", "The file could not be read.");
    if (file.size() > maximumPartBytes)
        return failed("too_large", QStringLiteral("Files larger than %1 KiB open from a Linux "
                                                  "machine only in an updated FaifoCode.")
                                       .arg(maximumPartBytes / 1024));
    const QByteArray bytes = file.read(maximumPartBytes + 1);
    if (bytes.size() > maximumPartBytes)
        return failed("too_large", "The file grew past the size limit while it was read.");
    return {{"ok", true},
            {"content_base64", QString::fromLatin1(bytes.toBase64())},
            {"sha256", sha256(bytes)}};
}

QJsonObject OwnerWorkspaceFiles::write(const QString& path, const QJsonObject& payload) const {
    const QByteArray bytes =
        QByteArray::fromBase64(payload.value("content_base64").toString().toLatin1());
    if (bytes.size() > maximumPartBytes)
        return failed("too_large", "The file is too large to save in one part.");
    return replace(path, bytes, payload);
}

QJsonObject OwnerWorkspaceFiles::replace(const QString& path, const QByteArray& bytes,
                                         const QJsonObject& request) const {
    // Written where the links lead now, so one changed after this is not followed at the end.
    const QString target = resolvedInside(path);
    if (target.isEmpty())
        return outsideWorkspace();
    const QFileInfo entry(target);
    if (entry.isDir())
        return failed("is_directory", "A folder has this name.");
    // Qt takes a Windows shortcut for a symlink, and saving would replace the file it names.
    if (entry.isShortcut())
        return failed("unwritable", "A Windows shortcut cannot be saved from here.");
    if (entry.exists() && !entry.isFile())
        return failed("not_a_file", "A pipe or a device has this name, so it was not saved.");
    if (request.value("create_only").toBool() && entry.exists())
        return failed("exists", "An item with this name already exists.");
    if (request.contains("expected_sha256")) {
        // Saving over what someone else wrote since the editor read the file loses their work.
        QFile current;
        const bool readable = openRegular(target, &current) && current.size() <= maximumFileBytes;
        if (!readable || sha256(current.readAll()) != request.value("expected_sha256").toString())
            return failed("conflict", "The file changed on the machine after it was opened.");
    }
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return failed("unwritable", file.errorString());
    return {{"ok", true}, {"sha256", sha256(bytes)}};
}

QJsonObject OwnerWorkspaceFiles::rename(const QString& from, const QString& to) const {
    if (isRoot(from))
        return failed("forbidden", "The repository's own folder cannot be renamed here.");
    if (!holdsEntry(from) || !holdsEntry(to))
        return outsideWorkspace();
    if (!QFileInfo::exists(from))
        return failed("not_found", "The item no longer exists.");
    if (QFileInfo::exists(to))
        return failed("exists", "An item with this name already exists.");
    if (!QDir().rename(from, to))
        return failed("unwritable", "The item could not be renamed.");
    return {{"ok", true}};
}

QJsonObject OwnerWorkspaceFiles::remove(const QString& path) const {
    if (isRoot(path))
        return failed("forbidden", "The repository's own folder cannot be moved to the Trash.");
    if (!holdsEntry(path))
        return outsideWorkspace();
    if (!QFileInfo::exists(path))
        return failed("not_found", "The item no longer exists.");
    // The account's Trash (XDG on Linux), as Move to Trash does on This Mac.
    if (const QString problem = moveItemToTrash(path); !problem.isEmpty())
        return failed("unwritable", problem);
    return {{"ok", true}};
}

QJsonObject OwnerWorkspaceFiles::makeDirectory(const QString& path) const {
    if (QFileInfo::exists(path))
        return failed("exists", "An item with this name already exists.");
    if (!QDir().mkdir(path))
        return failed("unwritable", "The folder could not be created.");
    return {{"ok", true}};
}

} // namespace faifocode::daemon
