#include "DaemonPaths.h"
#include <QDir>
#include <QStandardPaths>
namespace faifocode::remote {
namespace {
QString configured(const char* name, const QString& fallback) {
    const auto value = qEnvironmentVariable(name).trimmed();
    return value.isEmpty() ? fallback : value;
}
} // namespace
QString DaemonPaths::dataDirectory() {
    return configured("FAIFOCODE_DAEMON_DATA_DIR",
                      QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
                          .filePath("Ketsuite/KetPlus"));
}
QString DaemonPaths::socket() {
#if defined(Q_OS_WIN)
    // A QLocalServer name is a named-pipe name here, not a path. The pipe namespace is shared by
    // every session on the machine, so the user is part of the name; access is limited to the
    // user by the server (QLocalServer::UserAccessOption).
    return configured("FAIFOCODE_DAEMON_SOCKET",
                      QStringLiteral("ketplus-daemon-v0-") +
                          qEnvironmentVariable("USERNAME", QStringLiteral("user")));
#endif
    auto runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = dataDirectory();
    return configured("FAIFOCODE_DAEMON_SOCKET", QDir(runtime).filePath("ketplus-daemon-v0"));
}
QString DaemonPaths::state() {
    return configured("FAIFOCODE_DAEMON_STATE",
                      QDir(dataDirectory()).filePath("daemon/journal.sqlite3"));
}
QString DaemonPaths::token() {
    return configured("FAIFOCODE_DAEMON_TOKEN_FILE",
                      QDir(dataDirectory()).filePath("daemon/local.token"));
}
} // namespace faifocode::remote
