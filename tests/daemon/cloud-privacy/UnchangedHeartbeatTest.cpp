// A heartbeat whose sessions and worktrees are the snapshot the relay last applied in full sends
// that snapshot's digest in their place; anything the relay refuses brings the snapshot back.
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
using Access = CloudPrivacyTestAccess;
const QString route = QStringLiteral("/v2/daemon/heartbeat");
const QString digest = QStringLiteral("1.100.first");

QByteArray answer(const QString& snapshot = {}) {
    QJsonObject body{{"ok", true}, {"accepted", true}, {"rejectedSessions", QJsonArray{}}};
    if (!snapshot.isEmpty())
        body.insert("snapshot", snapshot);
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

QJsonArray sessions(const QString& title) {
    return {QJsonObject{{"id", "session-one"}, {"title", title}, {"generation", 1}}};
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
        transport.responseForPath.insert(route, answer(digest));
    }

    QList<QJsonObject> heartbeats() const {
        QList<QJsonObject> bodies;
        for (qsizetype i = 0; i < transport.requests.size(); ++i)
            if (transport.requests.at(i).url().path() == route)
                bodies.append(QJsonDocument::fromJson(transport.bodies.at(i)).object());
        return bodies;
    }
    // Sends one heartbeat of these batches and returns the requests it made.
    QList<QJsonObject> beat(const QList<QJsonArray>& batches) {
        const auto before = heartbeats().size();
        Access::heartbeat(client, batches);
        if (!QTest::qWaitFor([&] { return Access::heartbeatIdle(client); }, 5'000))
            qFatal("heartbeat did not finish");
        return heartbeats().mid(before);
    }
};

bool full(const QJsonObject& body, const QJsonArray& expected) {
    return !body.contains("unchanged") && body.value("sessions").toArray() == expected &&
           body.value("worktrees").isArray();
}

bool compact(const QJsonObject& body, const QString& expected) {
    return body.value("unchanged").toString() == expected && !body.contains("sessions") &&
           !body.contains("worktrees") && !body.contains("deletions") &&
           body.value("machineId").toString() == QStringLiteral("machine-synthetic") &&
           !body.value("daemonVersion").toString().isEmpty() &&
           body.value("capabilities").isArray();
}
} // namespace

class UnchangedHeartbeatTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() { r03::resetCredentials(); }

    void anUnchangedSnapshotSendsOnlyItsDigest() {
        Fixture f;
        const auto first = sessions("First");
        auto sent = f.beat({first});
        QCOMPARE(sent.size(), 1);
        QVERIFY(full(sent.first(), first));
        for (int beat = 0; beat < 3; ++beat) {
            sent = f.beat({first});
            QCOMPARE(sent.size(), 1);
            QVERIFY2(compact(sent.first(), digest),
                     QJsonDocument(sent.first()).toJson().constData());
        }
        // Anything in the snapshot changed: the whole snapshot again, and its new digest after.
        const auto renamed = sessions("Renamed");
        f.transport.responseForPath.insert(route, answer("1.100.renamed"));
        sent = f.beat({renamed});
        QCOMPARE(sent.size(), 1);
        QVERIFY(full(sent.first(), renamed));
        sent = f.beat({renamed});
        QVERIFY(compact(sent.first(), "1.100.renamed"));
        // An answer that no longer names the digest ends it.
        f.transport.responseForPath.insert(route, answer());
        QVERIFY(compact(f.beat({renamed}).first(), "1.100.renamed"));
        QVERIFY(full(f.beat({renamed}).first(), renamed));
    }

    void aRefusedDigestSendsTheSnapshotAtOnce() {
        Fixture f;
        const auto snapshot = sessions("Same");
        f.beat({snapshot});
        // The relay holds another snapshot, or a new day began: 409 snapshot_required.
        f.transport.queuedForPath[route] = {{409, R"({"code":"snapshot_required"})"},
                                            {202, answer("1.101.next")}};
        auto sent = f.beat({snapshot});
        QCOMPARE(sent.size(), 2);
        QVERIFY(compact(sent.at(0), digest));
        QVERIFY(full(sent.at(1), snapshot));
        QVERIFY(Access::error(f.client).isEmpty());
        f.transport.responseForPath.insert(route, answer("1.101.next"));
        QVERIFY(compact(f.beat({snapshot}).first(), "1.101.next"));
        // A relay rolled back to before unchanged heartbeats refuses one as invalid.
        f.transport.queuedForPath[route] = {{422, R"({"code":"invalid_heartbeat"})"},
                                            {202, answer()}};
        sent = f.beat({snapshot});
        QCOMPARE(sent.size(), 2);
        QVERIFY(compact(sent.at(0), "1.101.next"));
        QVERIFY(full(sent.at(1), snapshot));
        QVERIFY(full(f.beat({snapshot}).first(), snapshot));
    }

    void aFailedHeartbeatForgetsTheDigest() {
        Fixture f;
        const auto snapshot = sessions("Same");
        f.beat({snapshot});
        f.transport.queuedForPath[route] = {{503, R"({"code":"unavailable"})"}};
        auto sent = f.beat({snapshot});
        QCOMPARE(sent.size(), 1);
        QVERIFY(compact(sent.first(), digest));
        QVERIFY(!Access::error(f.client).isEmpty());
        QVERIFY(full(f.beat({snapshot}).first(), snapshot));
    }

    void aRelayWithoutDigestsGetsFullHeartbeats() {
        Fixture f;
        f.transport.responseForPath.insert(route, answer());
        const auto snapshot = sessions("Same");
        for (int beat = 0; beat < 3; ++beat)
            QVERIFY(full(f.beat({snapshot}).first(), snapshot));
    }

    void splitHeartbeatsNeverSendADigest() {
        Fixture f;
        const QList<QJsonArray> batches{sessions("One"), sessions("Two")};
        for (int beat = 0; beat < 2; ++beat) {
            const auto sent = f.beat(batches);
            QCOMPARE(sent.size(), 2);
            QVERIFY(full(sent.at(0), batches.at(0)));
            QVERIFY(full(sent.at(1), batches.at(1)));
        }
    }

    void pendingDeletionsGoInAFullHeartbeat() {
        Fixture f;
        const auto snapshot = sessions("Same");
        f.beat({snapshot});
        StoredSession gone;
        gone.id = "session-gone";
        gone.worktreePath = f.directory.filePath("gone");
        gone.adapter = "codex";
        gone.state = "ready";
        gone.generation = 1;
        QVERIFY(f.journal.upsertSession(gone));
        QVERIFY(f.journal.deleteSession("session-gone", 1));
        const auto sent = f.beat({snapshot});
        QCOMPARE(sent.size(), 1);
        QVERIFY(full(sent.first(), snapshot));
        QCOMPARE(sent.first().value("deletions").toArray().size(), 1);
    }
};

QTEST_GUILESS_MAIN(UnchangedHeartbeatTest)
#include "UnchangedHeartbeatTest.moc"
