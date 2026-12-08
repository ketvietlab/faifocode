#include "workspace/FileTransfer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace faifocode::file_transfer {
namespace {

QString cleanAbsolute(const QString& path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

// Copies one entry; a link stays a link rather than becoming a copy of its target.
bool copyEntry(const QFileInfo& source, const QString& destination) {
    if (source.isSymLink())
        return QFile::link(source.symLinkTarget(), destination);
    if (!source.isDir())
        return QFile::copy(source.absoluteFilePath(), destination);
    if (!QDir().mkdir(destination))
        return false;
    const auto filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
    for (const QFileInfo& entry : QDir(source.absoluteFilePath()).entryInfoList(filters)) {
        if (!copyEntry(entry, QDir(destination).filePath(entry.fileName())))
            return false;
    }
    return true;
}

bool removeEntry(const QString& path) {
    const QFileInfo entry(path);
    if (entry.isDir() && !entry.isSymLink())
        return QDir(path).removeRecursively();
    return QFile::remove(path);
}

// Copies `source` to `destination`, which must not exist; nothing is left behind on failure.
Result copyTo(const QString& source, const QString& destination) {
    if (copyEntry(QFileInfo(source), destination))
        return {true, destination, {}};
    // Only what this copy created is removed: the name was free when it started.
    removeEntry(destination);
    return {false, {}, QStringLiteral("Unable to copy “%1”.").arg(QFileInfo(source).fileName())};
}

} // namespace

QString availableCopyName(const QString& directory, const QString& name) {
    const QDir folder(directory);
    if (!folder.exists(name))
        return name;
    const QFileInfo entry(folder.filePath(name));
    // A folder or a dotfile has no extension to keep at the end.
    const bool keepsSuffix =
        !entry.isDir() && !entry.completeBaseName().isEmpty() && !entry.suffix().isEmpty();
    const QString base = keepsSuffix ? entry.completeBaseName() : name;
    const QString suffix = keepsSuffix ? QStringLiteral(".") + entry.suffix() : QString();
    for (int number = 1;; ++number) {
        const QString candidate =
            number == 1 ? QStringLiteral("%1 copy%2").arg(base, suffix)
                        : QStringLiteral("%1 copy %2%3").arg(base).arg(number).arg(suffix);
        if (!folder.exists(candidate))
            return candidate;
    }
}

bool isSameOrInside(const QString& path, const QString& folder) {
    const QString target = cleanAbsolute(path);
    const QString root = cleanAbsolute(folder);
    return target == root || target.startsWith(root + QLatin1Char('/'));
}

Result copyInto(const QString& source, const QString& directory) {
    const QFileInfo entry(source);
    if (!entry.exists() && !entry.isSymLink())
        return {false, {}, QStringLiteral("“%1” no longer exists.").arg(entry.fileName())};
    if (entry.isDir() && !entry.isSymLink() && isSameOrInside(directory, source)) {
        return {
            false,
            {},
            QStringLiteral("A folder cannot be copied into itself: “%1”.").arg(entry.fileName())};
    }
    const QString name = availableCopyName(directory, entry.fileName());
    return copyTo(entry.absoluteFilePath(), QDir(directory).filePath(name));
}

Result moveInto(const QString& source, const QString& directory) {
    const QFileInfo entry(source);
    if (!entry.exists() && !entry.isSymLink())
        return {false, {}, QStringLiteral("“%1” no longer exists.").arg(entry.fileName())};
    const QString destination = QDir(directory).filePath(entry.fileName());
    if (cleanAbsolute(destination) == cleanAbsolute(source))
        return {true, cleanAbsolute(source), {}};
    if (entry.isDir() && !entry.isSymLink() && isSameOrInside(directory, source)) {
        return {
            false,
            {},
            QStringLiteral("A folder cannot be moved into itself: “%1”.").arg(entry.fileName())};
    }
    if (QFileInfo::exists(destination) || QFileInfo(destination).isSymLink()) {
        return {false,
                {},
                QStringLiteral("“%1” already exists in “%2”.")
                    .arg(entry.fileName(), QFileInfo(directory).fileName())};
    }
    if (QDir().rename(entry.absoluteFilePath(), destination))
        return {true, destination, {}};
    // Another volume: copy, then remove the original only once the copy is complete.
    auto copied = copyTo(entry.absoluteFilePath(), destination);
    if (!copied.ok)
        return copied;
    if (!removeEntry(entry.absoluteFilePath())) {
        return {false, destination,
                QStringLiteral("“%1” was copied, but the original could not be removed.")
                    .arg(entry.fileName())};
    }
    return copied;
}

} // namespace faifocode::file_transfer
