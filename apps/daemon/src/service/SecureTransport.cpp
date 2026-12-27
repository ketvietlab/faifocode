#include "service/SecureTransport.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QSslSocket>
#include <QThread>

#if defined(Q_OS_MACOS)
#include <unistd.h>
#endif

namespace faifocode::daemon::secure_transport {
namespace {

constexpr int attempts = 5;
constexpr int waitMilliseconds = 1'000;

#if defined(Q_OS_MACOS)
// Set for the process that replaces this one, so that replacing happens once.
constexpr auto replacedVariable = "FAIFOENGINE_REPLACED_FOR_TLS";
constexpr int checkMilliseconds = 3'000;

bool newProcessWorks() {
    QProcess check;
    check.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--check-runtime")});
    if (!check.waitForFinished(checkMilliseconds)) {
        check.kill();
        check.waitForFinished(1'000);
        return false;
    }
    return check.exitStatus() == QProcess::NormalExit && check.exitCode() == 0 &&
           !check.readAllStandardError().contains("TLS unavailable");
}
#endif

} // namespace

bool load() { return QSslSocket::supportsSsl(); }

void recover(const Restart& restart) {
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (restart.newProcessWorks())
            restart.replaceProcess();
        restart.wait(waitMilliseconds);
    }
}

void recover(char* argv[]) {
#if defined(Q_OS_MACOS)
    const bool replaced = qEnvironmentVariableIsSet(replacedVariable);
    qunsetenv(replacedVariable); // providers and their tools do not inherit it
    if (replaced)
        return;
    recover({newProcessWorks,
             [argv] {
                 qWarning("TLS did not load, a new process of FaifoEngine loads it: replacing "
                          "this one before it starts serving");
                 const QByteArray program =
                     QFile::encodeName(QCoreApplication::applicationFilePath());
                 qputenv(replacedVariable, "1");
                 ::execv(program.constData(), argv);
                 qunsetenv(replacedVariable);
             },
             [](const int milliseconds) { QThread::msleep(ulong(milliseconds)); }});
#else
    Q_UNUSED(argv)
#endif
}

} // namespace faifocode::daemon::secure_transport
