// Replacing the app on disk took TLS away from an engine that had not used it yet: Qt loads its TLS
// plugin for the first connection, from whatever bundle is there by then.
#include "service/SecureTransport.h"
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "service/EngineLog.h"

#include <QCoreApplication>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

using namespace faifocode::daemon;
using Access = CloudPrivacyTestAccess;

namespace {
// Runs the real engine up to the first thing it needs for itself, its state directory, which
// cannot be created. It reads no credential and opens no connection before that.
QByteArray startWithoutState(const QStringList& variables = {}) {
    QTemporaryDir directory;
    QFile file(directory.filePath("file"));
    if (!file.open(QIODevice::WriteOnly))
        return {};
    file.close();
    QProcess engine;
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const QString& variable : variables)
        environment.insert(variable, QStringLiteral("1"));
    engine.setProcessEnvironment(environment);
    engine.start(QStringLiteral(FAIFOENGINE_TEST_EXECUTABLE),
                 {"--state", directory.filePath("file/state/journal.sqlite"), "--token-file",
                  directory.filePath("file/state/token"), "--socket",
                  directory.filePath("socket")});
    if (!engine.waitForFinished(60'000) || engine.exitCode() != 1) {
        engine.kill();
        engine.waitForFinished();
        return {};
    }
    return engine.readAllStandardError();
}
} // namespace

class SecureTransportTest final : public QObject {
    Q_OBJECT
  private slots:
    // Runs first: a backend that is loaded stays loaded.
    void anEngineWithoutTlsSaysSoOnceAndSendsNothing() {
        r03::resetCredentials();
        QTemporaryDir directory;
        LocalJournal journal(directory.filePath("journal.sqlite"));
        QVERIFY(journal.isOpen()); // SQLite is a plugin too
        const QStringList paths = QCoreApplication::libraryPaths();
        QCoreApplication::setLibraryPaths({});
        const auto restorePaths = qScopeGuard([&] { QCoreApplication::setLibraryPaths(paths); });
        if (secure_transport::load())
            QSKIP("This Qt has TLS without a plugin");

        CodexAdapter provider(directory.filePath("no-provider"));
        SessionHost host(&journal, &provider);
        r03::Transport transport;
        CloudControlClient client(&journal, &host);
        Access::configure(client, transport);
        QVERIFY(!Access::status(client).value("tls_unavailable").toBool());

        static QStringList lines;
        lines.clear();
        const auto previous = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& line) {
                if (type == QtCriticalMsg)
                    lines.append(line);
            });
        const auto restore = qScopeGuard([previous] { qInstallMessageHandler(previous); });
        client.start();
        Access::publishHeartbeat(client);
        Access::notePathChange(client, "the network changed");
        QString answer;
        Access::request(
            client, "/v2/commands:poll",
            [&answer](int, const QJsonValue&, const QString& error) { answer = error; });
        QTest::qWait(1'000);
        QVERIFY(transport.requests.isEmpty());
        QVERIFY(!Access::wakeups(client).isOpen());
        QVERIFY(!answer.isEmpty()); // a caller hears of it instead of waiting
        QCOMPARE(lines.size(), 1);
        QVERIFY(lines.first().startsWith("TLS is unavailable in this process"));
        const QJsonObject status = Access::status(client);
        QVERIFY(status.value("tls_unavailable").toBool());
        QCOMPARE(status.value("last_error").toString(), answer);
    }

    void recoveringWaitsForAProgramThatWorks() {
        int checked = 0;
        int replaced = 0;
        int waited = 0;
        secure_transport::recover({[&] { return ++checked >= 3; }, [&] { ++replaced; },
                                   [&](const int milliseconds) { waited += milliseconds; }});
        QCOMPARE(checked, 5); // replaceProcess() came back each time, so it failed
        QCOMPARE(replaced, 3);
        QCOMPARE(waited, 5'000);

        replaced = 0;
        secure_transport::recover({[] { return false; }, [&] { ++replaced; }, [](int) {}});
        QCOMPARE(replaced, 0); // no better program: this one goes on without TLS
    }

    // The engine has its TLS plugin before it does anything else, so a bundle that is replaced
    // later has nothing left to break.
    void theEngineLoadsTlsAtStartup() {
        const QByteArray output = startWithoutState({"QT_DEBUG_PLUGINS"});
        QVERIFY(output.contains("FaifoEngine failed to start"));
        const QRegularExpression loaded(
            QStringLiteral("[^\\n]*[/\\\\]tls[/\\\\][^\\n]*loaded library"),
            QRegularExpression::CaseInsensitiveOption);
        if (!loaded.match(QString::fromUtf8(output)).hasMatch()) {
            QString about;
            for (const QByteArray& line : output.split('\n'))
                if (line.contains("tls"))
                    about += QString::fromUtf8(line) + '\n';
            QFAIL(qPrintable("No TLS plugin was loaded. Lines about it:\n" + about.left(4'000)));
        }
    }

    void everyLineOfTheEngineHasTheTime() {
        const QList<QByteArray> lines = startWithoutState().split('\n');
        QVERIFY(lines.size() >= 3); // the build, the failure, the end
        QVERIFY(lines.last().isEmpty());
        static const QRegularExpression stamped(
            QStringLiteral("^\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}\\.\\d{3}Z ."));
        for (qsizetype i = 0; i + 1 < lines.size(); ++i)
            QVERIFY2(stamped.match(QString::fromUtf8(lines.at(i))).hasMatch(),
                     lines.at(i).constData());
    }

    void theTimeIsUtcAndOnEveryLine() {
        const QDateTime at(QDate(2026, 3, 1), QTime(6, 30, 15, 7), QTimeZone(7 * 3600));
        QCOMPARE(engine_log::stamped("first\nsecond", at),
                 QByteArray("2026-02-28T23:30:15.007Z first\n2026-02-28T23:30:15.007Z second\n"));
    }
};

QTEST_GUILESS_MAIN(SecureTransportTest)
#include "SecureTransportTest.moc"
