#pragma once

#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QUrl>

namespace faifocode::daemon {

// Opens the journal at `path` for reading and writing; returns what went wrong, or an empty
// string. Where there is no journal it fails: as a rule SQLite makes an empty database, which
// would then pass for the journal. Only a URI can ask for this. The connection keeps the plain
// path as its name, which others read and clone.
inline QString openExistingJournal(QSqlDatabase& database, const QString& path) {
    const QFileInfo file(path);
    // Beside an empty file SQLite deletes the log, which may hold the last events of a journal
    // that was moved away.
    if (file.size() == 0)
        return QStringLiteral("There is no journal at its path.");
    const QString absolute = file.absoluteFilePath();
    // Always an empty authority: SQLite refuses the host of a Windows share there.
    const QString root =
        absolute.startsWith(u'/') ? QStringLiteral("file://") : QStringLiteral("file:///");
    database.setDatabaseName(
        root + QString::fromLatin1(QUrl::toPercentEncoding(absolute, QByteArrayLiteral("/:"))) +
        QStringLiteral("?mode=rw"));
    database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_URI"));
    const bool opened = database.open();
    database.setDatabaseName(path);
    database.setConnectOptions();
    return opened ? QString() : database.lastError().text();
}

} // namespace faifocode::daemon
