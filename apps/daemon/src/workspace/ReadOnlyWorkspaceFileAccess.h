#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

class QFile;

namespace faifocode::daemon::workspace_file_access {

enum class OpenResult { Opened, Missing, Symlink, NotRegular, Failed };

bool isGitSegment(const QString& segment);
// A request path reduced to its plain relative form; empty when it may not be used at all.
QString relativeClean(const QString& value);
#ifdef Q_OS_WIN
// Win32 reads ':' as naming a part of a file and drops trailing dots and spaces, so a segment
// like that names something other than what it says.
bool namesSomethingElse(const QStringList& segments);
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
// The path the system has for an open file, or for an existing entry (a link itself, not its
// target), with every name spelled as the file system stores it. Empty when it cannot say.
QString openedPath(const QFile& file);
QString storedPath(const QString& path);
#endif
OpenResult openBeneath(const QString& root, const QString& clean, QFile* file, qint64* size,
                       QByteArray* stamp = nullptr);
#if defined(Q_OS_UNIX)
// The same beneath a folder that is already open. Closes `directory`.
OpenResult openBeneathDirectory(int directory, const QStringList& segments, QFile* file,
                                qint64* size, QByteArray* stamp = nullptr,
                                bool requireSingleLink = false);
#endif
QJsonObject failure(const QString& code);
bool textContent(const QByteArray& data);
QJsonObject readTextFile(QFile& source, qint64 size, const QString& path);

} // namespace faifocode::daemon::workspace_file_access
