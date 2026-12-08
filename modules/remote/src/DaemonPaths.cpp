#include "DaemonPaths.h"
#include "core/LegacyAppData.h"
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
    return configured("FAIFOCODE_DAEMON_DATA_DIR", productDataDirectory());
}
bool DaemonPaths::moveLegacyDataDirectory() {
    // A configured directory is the user's; it does not move.
    if (!qEnvironmentVariable("FAIFOCODE_DAEMON_DATA_DIR").trimmed().isEmpty())
        return false;
    return moveLegacyProductDataDirectory(
        QDir(legacyProductDataDirectory()).filePath("daemon/journal.sqlite3.lock"));
}
namespace {
QString defaultSocket(const QString& name) {
#if defined(Q_OS_WIN)
    // A QLocalServer name is a named-pipe name here, not a path. The pipe namespace is shared by
    // every session on the machine, so the user is part of the name; access is limited to the
    // user by the server (QLocalServer::UserAccessOption).
    return name + QStringLiteral("-") + qEnvironmentVariable("USERNAME", QStringLiteral("user"));
#else
    auto runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = DaemonPaths::dataDirectory();
    return QDir(runtime).filePath(name);
#endif
}
} // namespace
QString DaemonPaths::socket() {
    return configured("FAIFOCODE_DAEMON_SOCKET", defaultSocket(QStringLiteral("faifoagent-v0")));
}
QString DaemonPaths::legacySocket() {
    if (!qEnvironmentVariable("FAIFOCODE_DAEMON_SOCKET").trimmed().isEmpty())
        return {};
    return defaultSocket(QStringLiteral("ketplus-daemon-v0"));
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
