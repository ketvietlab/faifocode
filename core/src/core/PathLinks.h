#pragma once

#include <QString>

class QFile;

// Entries that stand for another path: symbolic links, and on Windows also NTFS junctions.
// QFileInfo::isSymLink() is false for a junction and isDir() is true, so
// QDir::removeRecursively() walks through one and canonicalFilePath() keeps it in the path.
// Ask these functions wherever that would matter.
namespace faifocode::path_links {

// Whether `path` itself is a link. On Windows these are the reparse points that name another
// entry (junction, symbolic link, volume mount point). Cloud placeholders and other reparse
// points that hold their own data are not links, and neither is a .lnk shortcut.
[[nodiscard]] bool isLink(const QString& path);

// The path the file system resolves an existing entry to, every link followed. Empty when
// there is no such entry or a link on the way leads nowhere.
[[nodiscard]] QString resolvedPath(const QString& path);

// Whether the existing entry `path` really is `folder` or lies below it, every link followed.
// A prefix test on canonicalFilePath() alone lets a junction lead out of `folder`.
[[nodiscard]] bool resolvesInside(const QString& path, const QString& folder);

// Opens `path` for reading, on a handle that openedPath() can ask about.
[[nodiscard]] bool openForReading(QFile& file, const QString& path);

// The path the system has for an open file, with every name spelled as the file system stores
// it, which may differ from the spelling that opened it. Empty where the system cannot say;
// only Windows answers.
[[nodiscard]] QString openedPath(const QFile& file);

// The same for an existing entry that is not opened for reading: a link names itself, not what
// it leads to. Only Windows answers.
[[nodiscard]] QString entryPath(const QString& path);

// Removes a file, or a folder with its contents, without following links: a link, at `path` or
// anywhere below it, is removed itself and what it leads to is left alone. True when nothing
// is left at `path`.
bool removeRecursively(const QString& path);

// Makes `destination`, which must not exist, the same kind of link as `source` with the same
// target. False when the system refuses; nothing is left at `destination` then.
[[nodiscard]] bool copyLink(const QString& source, const QString& destination);

} // namespace faifocode::path_links
