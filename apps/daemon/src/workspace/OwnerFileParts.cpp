#include "workspace/OwnerFileParts.h"

#include "workspace/OwnerWorkspaceFiles.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#if defined(Q_OS_WIN)
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace faifocode::daemon {
namespace {

QJsonObject failed(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QString tooLarge() {
    return QStringLiteral("Files larger than %1 MiB do not open or save on a Linux machine.")
        .arg(OwnerWorkspaceFiles::maximumFileBytes / (1024 * 1024));
}

// Names one state of the open file: its size and times, and the inode or Windows file id, which an
// atomic replacement changes even within one clock tick.
QString revisionOf(const QFile& file) {
#if !defined(Q_OS_WIN)
    struct ::stat status{};
    if (::fstat(file.handle(), &status) != 0)
        return {};
#if defined(Q_OS_DARWIN)
    const auto modified = status.st_mtimespec;
    const auto changed = status.st_ctimespec;
#else
    const auto modified = status.st_mtim;
    const auto changed = status.st_ctim;
#endif
    return QStringLiteral("%1-%2-%3-%4.%5-%6.%7")
        .arg(quint64(status.st_dev))
        .arg(quint64(status.st_ino))
        .arg(qint64(status.st_size))
        .arg(qint64(modified.tv_sec))
        .arg(qint64(modified.tv_nsec))
        .arg(qint64(changed.tv_sec))
        .arg(qint64(changed.tv_nsec));
#else
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
    FILE_ID_INFO identity{};
    FILE_BASIC_INFO times{};
    if (handle == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof identity) ||
        !GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof times))
        return {};
    const QByteArray id(reinterpret_cast<const char*>(identity.FileId.Identifier),
                        sizeof identity.FileId.Identifier);
    return QStringLiteral("%1-%2-%3-%4-%5")
        .arg(quint64(identity.VolumeSerialNumber))
        .arg(QString::fromLatin1(id.toHex()))
        .arg(file.size())
        .arg(qint64(times.LastWriteTime.QuadPart))
        .arg(qint64(times.ChangeTime.QuadPart));
#endif
}

} // namespace

OwnerFileParts::OwnerFileParts() {
    expiry_.setSingleShot(true);
    expiry_.setInterval(int(idleMilliseconds) + 1'000);
    QObject::connect(&expiry_, &QTimer::timeout, &expiry_, [this] {
        expire();
        if (!uploads_.isEmpty())
            expiry_.start();
    });
}

bool OwnerFileParts::handles(const QString& type) {
    return type == QStringLiteral("fs.read_part") || type.startsWith(QStringLiteral("fs.write_"));
}

QJsonObject OwnerFileParts::handle(const OwnerWorkspaceFiles& files, const QString& type,
                                   const QJsonObject& payload, const QString& clientId,
                                   const bool tooLate) {
    expire();
    QJsonObject failure;
    // Checked for every part: a checkout can be removed while an upload is under way.
    const QString path = files.checked(payload.value("path").toString(), &failure);
    if (path.isEmpty())
        return failure;
    if (type == "fs.read_part")
        return read(files, path, payload);
    if (type == "fs.write_begin")
        return tooLate ? OwnerWorkspaceFiles::tooLateAnswer()
                       : begin(path, files.resolvedInside(path), payload, clientId);

    const QString id = payload.value("upload_id").toString();
    const auto upload = uploads_.find(id);
    if (upload == uploads_.end() || upload->clientId != clientId || upload->path != path)
        return failed("upload_expired", "The save was interrupted. Save the file again.");
    if (tooLate) {
        uploads_.erase(upload);
        return OwnerWorkspaceFiles::tooLateAnswer();
    }
    if (type == "fs.write_part")
        return append(id, payload);
    if (type == "fs.write_abort") {
        uploads_.erase(upload);
        return {{"ok", true}};
    }
    if (type == "fs.write_commit") {
        const Upload complete = uploads_.take(id);
        const QString digest = QString::fromLatin1(
            QCryptographicHash::hash(complete.bytes, QCryptographicHash::Sha256).toHex());
        if (complete.bytes.size() != complete.size ||
            digest != complete.request.value("sha256").toString())
            return failed("incomplete", "The file did not arrive whole, so it was not saved.");
        // A link on the way may lead to another file by now, which this save was not meant for.
        if (files.resolvedInside(path) != complete.target)
            return failed("conflict", "The file changed on the machine after it was opened.");
        return files.replace(path, complete.bytes, complete.request);
    }
    return failed("unknown_operation", "Unknown file operation.");
}

QJsonObject OwnerFileParts::read(const OwnerWorkspaceFiles& files, const QString& path,
                                 const QJsonObject& payload) {
    const QFileInfo entry(path);
    if (entry.isDir())
        return failed("is_directory", "This is a folder.");
    if (!entry.isFile())
        return failed("not_found", "The file no longer exists.");
    QFile file;
    if (!files.openRegular(files.resolvedInside(path), &file))
        return failed("unreadable", "The file could not be read.");
    if (file.size() > OwnerWorkspaceFiles::maximumFileBytes)
        return failed("too_large", tooLarge());
    const QString revision = revisionOf(file);
    const QString expected = payload.value("revision").toString();
    if (revision.isEmpty() || (!expected.isEmpty() && expected != revision))
        return failed("changed", "The file changed on the machine while it was read.");
    const qint64 size = file.size();
    const qint64 offset = payload.value("offset").toInteger();
    const qint64 length = payload.value("length").toInteger(OwnerWorkspaceFiles::maximumPartBytes);
    if (offset < 0 || offset > size || length <= 0)
        return failed("invalid_range", "The requested part is not in the file.");
    if (!file.seek(offset))
        return failed("unreadable", file.errorString());
    const qint64 wanted =
        qMin(qMin(length, qint64(OwnerWorkspaceFiles::maximumPartBytes)), size - offset);
    const QByteArray bytes = file.read(wanted);
    if (bytes.size() != wanted || revisionOf(file) != revision)
        return failed("changed", "The file changed on the machine while it was read.");
    return {{"ok", true},
            {"content_base64", QString::fromLatin1(bytes.toBase64())},
            {"offset", offset},
            {"size", size},
            {"eof", offset + bytes.size() == size},
            {"revision", revision}};
}

QJsonObject OwnerFileParts::begin(const QString& path, const QString& target,
                                  const QJsonObject& payload, const QString& clientId) {
    const qint64 size = payload.value("size").toInteger(-1);
    if (size < 0 || payload.value("sha256").toString().size() != 64)
        return failed("invalid_range", "The save does not name its size and digest.");
    if (size > OwnerWorkspaceFiles::maximumFileBytes)
        return failed("too_large", tooLarge());
    if (uploads_.size() >= maximumUploads)
        return failed("busy", "Too many files are being saved. Try again in a moment.");
    Upload upload;
    upload.clientId = clientId;
    upload.path = path;
    upload.target = target;
    upload.request = payload;
    upload.size = size;
    upload.idle.start();
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    uploads_.insert(id, upload);
    expiry_.start();
    return {{"ok", true}, {"upload_id", id}};
}

QJsonObject OwnerFileParts::append(const QString& id, const QJsonObject& payload) {
    Upload& upload = uploads_[id];
    const QByteArray bytes =
        QByteArray::fromBase64(payload.value("content_base64").toString().toLatin1());
    if (payload.value("offset").toInteger(-1) != upload.bytes.size() || bytes.isEmpty() ||
        bytes.size() > OwnerWorkspaceFiles::maximumPartBytes ||
        upload.bytes.size() + bytes.size() > upload.size) {
        uploads_.remove(id);
        return failed("invalid_range", "The file did not arrive in order, so it was not saved.");
    }
    upload.bytes.append(bytes);
    upload.idle.restart();
    return {{"ok", true}, {"received", upload.bytes.size()}};
}

void OwnerFileParts::expire() {
    uploads_.removeIf([](const auto& upload) { return upload->idle.hasExpired(idleMilliseconds); });
}

} // namespace faifocode::daemon
