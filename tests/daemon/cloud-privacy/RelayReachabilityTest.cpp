// The relay shows a machine offline 45 s after its last heartbeat. One that gets stuck, a worktree
// that is slow to read, and a wake or another network must not take that long to get over.
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
using Access = CloudPrivacyTestAccess;
const QString route = QStringLiteral("/v2/daemon/heartbeat");
const QString challenges = QStringLiteral("/v2/daemon/challenges");
const QString digest = QStringLiteral("1.100.first");

QStringList& logged() {
    static QStringList lines;
    return lines;
}
auto captureLog() {
    logged().clear();
    const auto previous =
        qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
            logged().append(message);
        });
    return qScopeGuard([previous] { qInstallMessageHandler(previous); });
}

struct Fixture {
    QTemporaryDir directory;
    LocalJournal journal{directory.filePath("journal.sqlite")};
    CodexAdapter provider{directory.filePath("no-provider")};
    SessionHost host{&journal, &provider};
    r03::Transport transport;
    CloudControlClient client{&journal, &host};

    Fixture() {
        Access::configure(client, transport);
        Access::pathSalt(client, QByteArray(32, 's'));
        transport.statusForPath.insert(route, 202);
        transport.responseForPath.insert(
            route, QJsonDocument(QJsonObject{{"ok", true},
                                             {"accepted", true},
                                             {"snapshot", digest},
                                             {"rejectedSessions", QJsonArray{}}})
                       .toJson(QJsonDocument::Compact));
    }
    int count(const QString& path) const {
        return int(std::count_if(
            transport.requests.cbegin(), transport.requests.cend(),
            [&path](const QNetworkRequest& request) { return request.url().path() == path; }));
    }
    QJsonObject lastHeartbeat() const {
        for (qsizetype i = transport.requests.size() - 1; i >= 0; --i)
            if (transport.requests.at(i).url().path() == route)
                return QJsonDocument::fromJson(transport.bodies.at(i)).object();
        return {};
    }
    bool remember(const QString& id) {
        StoredSession session;
        session.id = id;
        session.worktreePath = directory.filePath(id);
        session.adapter = "codex";
        session.state = "ready";
        session.generation = 1;
        return journal.upsertSession(session);
    }
    bool publish() {
        const int before = count(route);
        Access::publishHeartbeat(client);
        return QTest::qWaitFor(
            [&] { return count(route) > before && Access::heartbeatIdle(client); }, 5'000);
    }
};

QStringList sessionIds(const QJsonObject& body) {
    QStringList ids;
    for (const QJsonValue& session : body.value("sessions").toArray())
        ids.append(session.toObject().value("id").toString());
    ids.sort();
    return ids;
}
} // namespace

class RelayReachabilityTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() { r03::resetCredentials(); }

    // 15 s between heartbeats and this deadline leave the replacement 20 s of the relay's 45.
    void aHeartbeatGetsTenSeconds() {
        Fixture f;
        f.transport.heldPaths.insert(route);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(route), 1);
        // Qt may let timers this long run 5% late.
        const int left = Access::heartbeatDeadlineLeft(f.client);
        QVERIFY2(left > 0 && left <= 10'500, qPrintable(QString::number(left)));
    }

    // Before, a request nothing answered kept every later heartbeat back for 30 s.
    void aStuckHeartbeatIsReplaced() {
        Fixture f;
        f.transport.heldPaths.insert(route);
        Access::heartbeatDeadline(f.client, 200);
        const auto restore = captureLog();
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(route), 1);
        f.transport.heldPaths.clear();
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 2 && Access::heartbeatIdle(f.client), 3'000);
        QVERIFY(Access::error(f.client).isEmpty());

        // Its own late answer changes nothing.
        Access::publishHeartbeat(f.client);
        f.transport.release(route);
        QTRY_VERIFY(Access::heartbeatIdle(f.client));
        QCOMPARE(f.count(route), 3);

        QCOMPARE(logged().size(), 2);
        QVERIFY2(logged().first().startsWith("relay heartbeat failed: no_answer after "),
                 qPrintable(logged().first()));
        QVERIFY2(logged().last().startsWith("relay heartbeat accepted again after 1 failed, "),
                 qPrintable(logged().last()));
    }

    void aStuckCredentialRequestIsReplaced() {
        Fixture f;
        Access::expireCredential(f.client);
        f.transport.heldPaths.insert(challenges);
        Access::heartbeatDeadline(f.client, 200);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(challenges), 1);
        QTRY_VERIFY_WITH_TIMEOUT(f.count(challenges) >= 2, 3'000);
    }

    // The relay hears from this machine while git takes its time, and gets the new snapshot after.
    void slowWorktreesDoNotTakeTheMachineOffline() {
        Fixture f;
        QVERIFY(f.remember("session-one"));
        QVERIFY(f.publish());
        QCOMPARE(sessionIds(f.lastHeartbeat()), QStringList{"session-one"});

        QSemaphore gate;
        Access::holdWorktreeReads(f.client, gate);
        const auto open = qScopeGuard([&gate] { gate.release(); });
        QVERIFY(f.remember("session-two"));
        Access::heartbeatDeadline(f.client, 200);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE_WITH_TIMEOUT(f.count(route), 2, 3'000);
        QCOMPARE(f.lastHeartbeat().value("unchanged").toString(), digest);
        QTRY_VERIFY(Access::heartbeatIdle(f.client));
        // Each later one goes out at once, still without waiting for git.
        QVERIFY(f.publish());
        QCOMPARE(f.lastHeartbeat().value("unchanged").toString(), digest);

        gate.release();
        QTRY_COMPARE_WITH_TIMEOUT(sessionIds(f.lastHeartbeat()),
                                  (QStringList{"session-one", "session-two"}), 5'000);
    }

    void aDeletedConversationIsNotReportedAgain() {
        Fixture f;
        QVERIFY(f.remember("session-one"));
        QVERIFY(f.remember("session-gone"));
        QVERIFY(f.publish());
        QSemaphore gate;
        Access::holdWorktreeReads(f.client, gate);
        const auto open = qScopeGuard([&gate] { gate.release(); });
        QVERIFY(f.journal.deleteSession("session-gone", 1));
        Access::heartbeatDeadline(f.client, 200);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE_WITH_TIMEOUT(f.count(route), 2, 3'000);
        QCOMPARE(sessionIds(f.lastHeartbeat()), QStringList{"session-one"});
    }

    void aPathChangeSendsAHeartbeatNow() {
        Fixture f;
        const auto restore = captureLog();
        // The system reports one change as several.
        for (int report = 0; report < 4; ++report)
            Access::notePathChange(f.client, "the network changed");
        QTRY_COMPARE_WITH_TIMEOUT(f.count(route), 1, 2'000);
        QTRY_VERIFY(f.count(QStringLiteral("/v2/commands:poll")) >= 1);
        QTest::qWait(400);
        QCOMPARE(f.count(route), 1);
        QCOMPARE(logged().filter("checking the relay connection now: the network changed").size(),
                 1);
    }

    void aPathChangeReplacesAHeartbeatOnTheOldPath() {
        Fixture f;
        f.transport.heldPaths.insert(route);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(route), 1);
        f.transport.heldPaths.clear();
        Access::notePathChange(f.client, "the machine woke");
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 2 && Access::heartbeatIdle(f.client), 2'000);
    }

    // The network is often not up yet right after a wake; the next tick is up to 15 s away.
    void aHeartbeatThatFailsAfterAWakeIsRepeatedSoon() {
        Fixture f;
        f.transport.queuedForPath[route] = {{503, "{}"}};
        Access::notePathChange(f.client, "the machine woke");
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 2 && Access::heartbeatIdle(f.client), 4'000);
        QTest::qWait(1'500);
        QCOMPARE(f.count(route), 2);
    }

    void repeatedFailuresAreLoggedOnceAndWithoutTheRelaysText() {
        Fixture f;
        f.transport.statusForPath.insert(route, 503);
        f.transport.responseForPath.insert(route, R"({"code":"Bearer secret 10.0.0.1"})");
        const auto restore = captureLog();
        for (int beat = 0; beat < 10; ++beat)
            QVERIFY(f.publish());
        QCOMPARE(logged().size(), 1);
        QVERIFY2(logged().first().startsWith("relay heartbeat failed: unnamed_failure after "),
                 qPrintable(logged().first()));
    }

    void theSystemReportsNetworkChanges() {
#ifndef Q_OS_MACOS
        QSKIP("Only macOS reports them");
#endif
        Fixture f;
        QVERIFY(Access::watchesNetwork(f.client));
    }
};

QTEST_GUILESS_MAIN(RelayReachabilityTest)
#include "RelayReachabilityTest.moc"
