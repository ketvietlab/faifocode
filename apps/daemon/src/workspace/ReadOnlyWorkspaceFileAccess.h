#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

class QFile;

namespace faifocode::daemon::workspace_file_access {

enum class OpenResult { Opened, Missing, Symlink, NotRegular, Failed };

bool isGitSegment(const QString& segment);
OpenResult openBeneath(const QString& root, const QString& clean, QFile* file, qint64* size,
                       QByteArray* stamp = nullptr);
#if defined(Q_OS_UNIX)
// The same beneath a folder that is already open. Closes `directory`.
OpenResult openBeneathDirectory(int directory, const QStringList& segments, QFile* file,
                                qint64* size, QByteArray* stamp = nullptr);
#endif
QJsonObject failure(const QString& code);
bool textContent(const QByteArray& data);
QJsonObject readTextFile(QFile& source, qint64 size, const QString& path);

} // namespace faifocode::daemon::workspace_file_access
