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
    bool addWorktree(const QString& name) {
        return QDir(directory.path()).mkdir(name) &&
               journal.rememberWorktree(directory.filePath(name));
    }
    // A phone asks for the worktrees, which publishes them.
    void listWorktrees(const QString& worktree) {
        transport.statusForPath.insert(QStringLiteral("/v2/commands/command-list/ack"), 200);
        Access::answerWorktrees(client, {{"id", "command-list"}, {"kind", "session.worktrees"}},
                                {{"ok", true}, {"worktree_path", directory.filePath(worktree)}});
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

    // The heartbeat request a phone's command waits for is not the periodic one.
    void aHeartbeatThatIsGivenUpLeavesACommandAlone() {
        Fixture f;
        QVERIFY(f.addWorktree("one"));
        f.transport.heldPaths.insert(route);
        Access::heartbeatDeadline(f.client, 200);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(route), 1);
        f.listWorktrees("one");
        QTRY_COMPARE(f.count(route), 2);
        const auto held = f.transport.heldReplies;
        QCOMPARE(held.size(), 2);
        f.transport.heldPaths.clear();
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 3 && Access::heartbeatIdle(f.client), 3'000);
        QVERIFY(held.first() && held.last());
        QCOMPARE(held.first()->error(), QNetworkReply::OperationCanceledError);
        QCOMPARE(held.last()->error(), QNetworkReply::NoError);
        f.transport.release(route);
        QTRY_COMPARE(f.count(QStringLiteral("/v2/commands/command-list/ack")), 1);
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

    // Before, a machine whose first snapshot after a start was slow had nothing to send and
    // stayed offline until git was done.
    void slowWorktreesAfterAStartDoNotKeepTheMachineOffline() {
        Fixture f;
        const QString devices = QStringLiteral("/v2/devices");
        QVERIFY(f.remember("session-one"));
        QVERIFY(QDir(f.directory.path()).mkdir("session-one"));
        QSemaphore gate;
        Access::holdWorktreeReads(f.client, gate);
        const auto open = qScopeGuard([&gate] { gate.release(); });
        Access::heartbeatDeadline(f.client, 200);
        const auto restore = captureLog();
        Access::publishHeartbeat(f.client);
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 1 && Access::heartbeatIdle(f.client), 3'000);
        const QJsonObject presence = f.lastHeartbeat();
        QVERIFY(presence.value("sessions").isArray());
        QVERIFY(sessionIds(presence).isEmpty());
        QVERIFY(!presence.contains("unchanged"));
        QVERIFY(Access::error(f.client).isEmpty());
        QCOMPARE(logged().size(), 2);
        QVERIFY2(logged().first().startsWith("relay heartbeat failed: worktrees_slow after "),
                 qPrintable(logged().first()));

        // It goes on for as long as git takes.
        QVERIFY(f.publish());
        QCOMPARE(f.lastHeartbeat().value("unchanged").toString(), digest);
        // Which conversations the relay refuses is not known: their events and keys wait.
        QCOMPARE(f.count(devices), 0);

        gate.release();
        QTRY_COMPARE_WITH_TIMEOUT(sessionIds(f.lastHeartbeat()), QStringList{"session-one"}, 5'000);
        // Rows the presence left out would have become inactive on the relay.
        QVERIFY(!presence.value("worktrees").toArray().isEmpty());
        QCOMPARE(presence.value("worktrees"), f.lastHeartbeat().value("worktrees"));
        QTRY_VERIFY(f.count(devices) >= 1);
    }

    // Files a device reads keep their worktree's revision fresh. A heartbeat that is given up while
    // git is slow must not forget them.
    void readsByADeviceOutliveAHeartbeatThatIsGivenUp() {
        Fixture f;
        const QStringList ids{"session-one", "session-two"};
        for (const QString& id : ids) {
            QVERIFY(f.remember(id));
            QVERIFY(QDir(f.directory.path()).mkdir(id));
        }
        const QString before = f.directory.filePath(ids.first());
        const QString meanwhile = f.directory.filePath(ids.last());
        QSemaphore gate;
        Access::holdWorktreeReads(f.client, gate);
        const auto open = qScopeGuard([&gate] { gate.release(); });
        Access::noteWorktreeRead(f.client, before);
        Access::heartbeatDeadline(f.client, 200);
        Access::publishHeartbeat(f.client);
        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 1 && Access::heartbeatIdle(f.client), 3'000);
        Access::noteWorktreeRead(f.client, meanwhile);
        QVERIFY(f.publish());
        QCOMPARE(Access::worktreesRead(f.client), QSet<QString>{meanwhile});

        Access::heartbeatDeadline(f.client, 0);
        gate.release();
        QTRY_VERIFY_WITH_TIMEOUT(
            sessionIds(f.lastHeartbeat()) == ids && Access::heartbeatIdle(f.client), 5'000);
        QVERIFY(f.publish());
        QVERIFY(Access::worktreesRead(f.client).isEmpty());

        // A revision that stayed the same is next computed after twice as long, unless it was read.
        WorktreeRevisionCache cache = Access::revisionCache(f.client);
        const QList<StoredSession> stored = f.journal.sessions();
        for (const QString& worktree : {before, meanwhile}) {
            QList<StoredSession> sessions;
            std::copy_if(
                stored.cbegin(), stored.cend(), std::back_inserter(sessions),
                [&](const StoredSession& session) { return session.worktreePath == worktree; });
            QCOMPARE(sessions.size(), 1);
            int computed = 0;
            const auto compute = [&computed](const QString&) {
                ++computed;
                return QString();
            };
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            for (int age = 1; age <= 2; ++age)
                cache.revision(worktree, sessions, now + age * WorktreeRevisionCache::maximumAgeMs,
                               compute);
            QCOMPARE(computed, 2);
        }
    }

    // A list without a worktree marks it as gone on the relay.
    void slowWorktreesDoNotHideOneACommandPublished() {
        Fixture f;
        QVERIFY(f.addWorktree("one"));
        QVERIFY(f.remember("session-one"));
        QVERIFY(f.publish());
        const auto before = f.lastHeartbeat().value("worktrees").toArray();
        QSemaphore gate;
        Access::holdWorktreeReads(f.client, gate);
        const auto open = qScopeGuard([&gate] { gate.release(); });
        Access::heartbeatDeadline(f.client, 400);
        Access::publishHeartbeat(f.client);
        QVERIFY(f.addWorktree("two"));
        f.listWorktrees("two");
        QTRY_COMPARE(f.count(route), 2);
        const auto published = f.lastHeartbeat().value("worktrees").toArray();
        QCOMPARE(published.size(), before.size() + 1);

        QTRY_VERIFY_WITH_TIMEOUT(f.count(route) == 3 && Access::heartbeatIdle(f.client), 3'000);
        QCOMPARE(sessionIds(f.lastHeartbeat()), QStringList{"session-one"});
        QCOMPARE(f.lastHeartbeat().value("worktrees").toArray(), published);
    }

    // The command's heartbeat replaces the snapshot, so the relay refuses the digest of the old
    // one.
    void aRefusedDigestIsFollowedByTheCurrentWorktrees() {
        Fixture f;
        QVERIFY(f.addWorktree("one"));
        QVERIFY(f.publish());
        f.transport.queuedForPath[route] = {{409, "{}"}};
        f.transport.heldPaths.insert(route);
        Access::publishHeartbeat(f.client);
        QTRY_COMPARE(f.count(route), 2);
        QCOMPARE(f.lastHeartbeat().value("unchanged").toString(), digest);
        f.transport.heldPaths.clear();
        QVERIFY(f.addWorktree("two"));
        f.listWorktrees("two");
        QTRY_COMPARE(f.count(route), 3);
        const auto published = f.lastHeartbeat().value("worktrees").toArray();
        QCOMPARE(published.size(), 2);
        f.transport.release(route);
        QTRY_VERIFY(f.count(route) == 4 && Access::heartbeatIdle(f.client));
        QCOMPARE(f.lastHeartbeat().value("worktrees").toArray(), published);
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

    // Lower-case letters and digits, as a failure code: only known names may be logged.
    void aSecretThatLooksLikeAFailureCodeIsNotLogged_data() {
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("named");
        QTest::newRow("token") << "token_" + QString(24, u'7') << "unnamed_failure";
        QTest::newRow("hexadecimal token") << "a3f1" + QString(60, u'0') << "unnamed_failure";
        QTest::newRow("device") << "device_7f3a9c21b4" << "unnamed_failure";
        QTest::newRow("known") << "invalid_heartbeat" << "invalid_heartbeat";
    }
    void aSecretThatLooksLikeAFailureCodeIsNotLogged() {
        QFETCH(QString, code);
        QFETCH(QString, named);
        Fixture f;
        f.transport.statusForPath.insert(route, 503);
        f.transport.responseForPath.insert(
            route, QJsonDocument(QJsonObject{{"code", code}}).toJson(QJsonDocument::Compact));
        const auto restore = captureLog();
        QVERIFY(f.publish());
        QCOMPARE(logged().size(), 1);
        QVERIFY2(logged().first().startsWith("relay heartbeat failed: " + named + " after "),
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
