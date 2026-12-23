#include "workspace/FileTransfer.h"

#include "core/PathLinks.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace faifocode::file_transfer {
namespace {

QString cleanAbsolute(const QString& path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

// A folder that is not a link: the only kind of entry whose contents a transfer walks.
bool isRealFolder(const QFileInfo& entry) {
    return entry.isDir() && !path_links::isLink(entry.absoluteFilePath());
}

// Whether `directory` is `folder` or inside it, so that putting `folder` there would recurse.
bool wouldRecurse(const QString& directory, const QString& folder) {
    if (isSameOrInside(directory, folder))
        return true;
#ifdef Q_OS_WIN
    // A junction can name a place inside the folder without spelling it.
    return path_links::resolvesInside(directory, folder);
#else
    return false;
#endif
}

// Copies one entry; a link stays a link rather than becoming a copy of its target.
// `failedLink` receives the name of a link the system refused to recreate.
bool copyEntry(const QFileInfo& source, const QString& destination, QString* failedLink) {
    if (path_links::isLink(source.absoluteFilePath())) {
        if (path_links::copyLink(source.absoluteFilePath(), destination))
            return true;
        *failedLink = source.fileName();
        return false;
    }
    if (!source.isDir())
        return QFile::copy(source.absoluteFilePath(), destination);
    if (!QDir().mkdir(destination))
        return false;
    const auto filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
    for (const QFileInfo& entry : QDir(source.absoluteFilePath()).entryInfoList(filters)) {
        if (!copyEntry(entry, QDir(destination).filePath(entry.fileName()), failedLink))
            return false;
    }
    return true;
}

// Copies `source` to `destination`, which must not exist; nothing is left behind on failure.
Result copyTo(const QString& source, const QString& destination) {
    QString failedLink;
    if (copyEntry(QFileInfo(source), destination, &failedLink))
        return {true, destination, {}};
    // Only what this copy created is removed: the name was free when it started.
    path_links::removeRecursively(destination);
    const QString name = QFileInfo(source).fileName();
    if (!failedLink.isEmpty())
        return {false,
                {},
                QStringLiteral("Unable to copy “%1”: the link “%2” could not be recreated.")
                    .arg(name, failedLink)};
    return {false, {}, QStringLiteral("Unable to copy “%1”.").arg(name)};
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
    if (isRealFolder(entry) && wouldRecurse(directory, source)) {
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
    if (isRealFolder(entry) && wouldRecurse(directory, source)) {
        return {
            false,
            {},
            QStringLiteral("A folder cannot be moved into itself: “%1”.").arg(entry.fileName())};
    }
    if (QFileInfo::exists(destination) || path_links::isLink(destination)) {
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
    if (!path_links::removeRecursively(entry.absoluteFilePath())) {
        return {false, destination,
                QStringLiteral("“%1” was copied, but the original could not be removed.")
                    .arg(entry.fileName())};
    }
    return copied;
}

} // namespace faifocode::file_transfer
