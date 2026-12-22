#pragma once

#include <QJsonObject>
#include <QString>

class QFile;

namespace faifocode::daemon::workspace_file_access {

enum class OpenResult { Opened, Missing, Symlink, NotRegular, Failed };

bool isGitSegment(const QString& segment);
// A request path reduced to its plain relative form; empty when it may not be used at all.
QString relativeClean(const QString& value);
OpenResult openBeneath(const QString& root, const QString& clean, QFile* file, qint64* size,
                       QByteArray* stamp = nullptr);
QJsonObject failure(const QString& code);
bool textContent(const QByteArray& data);
QJsonObject readTextFile(QFile& source, qint64 size, const QString& path);

} // namespace faifocode::daemon::workspace_file_access
