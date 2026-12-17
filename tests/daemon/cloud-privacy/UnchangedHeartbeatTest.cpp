// A heartbeat whose sessions and worktrees are the snapshot the relay last applied in full sends
// that snapshot's digest in their place; anything the relay refuses brings the snapshot back.
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "cloud/OwnedElsewhereSessions.h"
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

QByteArray answer(const QString& snapshot = {}, const int batches = 1) {
    QJsonObject body{{"ok", true}, {"accepted", true}, {"rejectedSessions", QJsonArray{}}};
    if (!snapshot.isEmpty())
        body.insert("snapshot", snapshot);
    if (batches > 1)
        body.insert("snapshotBatches", batches);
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
    // Builds a heartbeat from the journal, as the heartbeat timer does, and returns its requests.
    QList<QJsonObject> publish() {
        const auto before = heartbeats().size();
        Access::publishHeartbeat(client);
        if (!QTest::qWaitFor(
                [&] { return heartbeats().size() > before && Access::heartbeatIdle(client); },
                5'000))
            qFatal("heartbeat did not finish");
        return heartbeats().mid(before);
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
           body.value("worktrees").isArray() && !body.contains("batchIndex") &&
           !body.contains("batchCount");
}

// Batch `index` of `count`, sent in full.
bool batch(const QJsonObject& body, const QJsonArray& expected, const int index, const int count) {
    return !body.contains("unchanged") && body.value("sessions").toArray() == expected &&
           body.value("worktrees").isArray() && body.value("batchIndex").toInteger(-1) == index &&
           body.value("batchCount").toInteger(-1) == count;
}

QStringList sessionIds(const QJsonObject& body) {
    QStringList ids;
    for (const QJsonValue& session : body.value("sessions").toArray())
        ids.append(session.toObject().value("id").toString());
    ids.sort();
    return ids;
}

QByteArray refusing(const QString& session, const QString& code, const QString& snapshot = {}) {
    QJsonObject body{
        {"ok", true},
        {"accepted", true},
        {"rejectedSessions", QJsonArray{QJsonObject{{"sessionId", session}, {"code", code}}}}};
    if (!snapshot.isEmpty())
        body.insert("snapshot", snapshot);
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

bool compact(const QJsonObject& body, const QString& expected) {
    return body.value("unchanged").toString() == expected && !body.contains("sessions") &&
           !body.contains("worktrees") && !body.contains("deletions") &&
           !body.contains("batchIndex") && !body.contains("batchCount") &&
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

    void aSplitHeartbeatSendsOneDigestForAllItsBatches() {
        Fixture f;
        const QList<QJsonArray> batches{sessions("One"), sessions("Two"), sessions("Three")};
        // The relay chains the batches and answers only the last with a digest for all three.
        const auto chained = [&](const QString& snapshot) {
            f.transport.queuedForPath[route] = {
                {202, answer()}, {202, answer()}, {202, answer(snapshot, 3)}};
        };
        chained(digest);
        auto sent = f.beat(batches);
        QCOMPARE(sent.size(), 3);
        for (int index = 0; index < 3; ++index)
            QVERIFY(batch(sent.at(index), batches.at(index), index, 3));
        for (int beat = 0; beat < 2; ++beat) {
            sent = f.beat(batches);
            QCOMPARE(sent.size(), 1);
            QVERIFY2(compact(sent.first(), digest),
                     QJsonDocument(sent.first()).toJson().constData());
        }
        // One batch changed: every batch again, then the new digest.
        auto changed = batches;
        changed[1] = sessions("Renamed");
        chained("1.100.changed");
        sent = f.beat(changed);
        QCOMPARE(sent.size(), 3);
        for (int index = 0; index < 3; ++index)
            QVERIFY(batch(sent.at(index), changed.at(index), index, 3));
        QVERIFY(compact(f.beat(changed).first(), "1.100.changed"));
        // The same sessions split another way are another snapshot.
        const QList<QJsonArray> regrouped{changed.at(0), changed.at(1)};
        f.transport.responseForPath.insert(route, answer());
        QCOMPARE(f.beat(regrouped).size(), 2);

        // The relay refused the digest: every batch at once, from the first.
        chained("1.100.changed");
        f.beat(changed);
        f.transport.queuedForPath[route] = {{409, R"({"code":"snapshot_required"})"},
                                            {202, answer()},
                                            {202, answer()},
                                            {202, answer("1.101.next", 3)}};
        sent = f.beat(changed);
        QCOMPARE(sent.size(), 4);
        QVERIFY(compact(sent.at(0), "1.100.changed"));
        for (int index = 0; index < 3; ++index)
            QVERIFY(batch(sent.at(index + 1), changed.at(index), index, 3));
        QVERIFY(Access::error(f.client).isEmpty());
        QVERIFY(compact(f.beat(changed).first(), "1.101.next"));
    }

    void aDigestForFewerBatchesIsNotKept() {
        Fixture f;
        const QList<QJsonArray> batches{sessions("One"), sessions("Two")};
        // A relay that predates batch digests answers each batch for itself; one that broke the
        // chain answers the last batch without one.
        for (const QByteArray& last : {answer(digest), answer(digest, 3), answer()}) {
            f.transport.queuedForPath[route] = {{202, answer(digest)}, {202, last}};
            const auto sent = f.beat(batches);
            QCOMPARE(sent.size(), 2);
            QVERIFY(batch(sent.at(0), batches.at(0), 0, 2));
            QVERIFY(batch(sent.at(1), batches.at(1), 1, 2));
        }
        f.transport.responseForPath.insert(route, answer(digest));
        QCOMPARE(f.beat(batches).size(), 2);
    }

    void aFailedBatchForgetsTheDigest() {
        Fixture f;
        const QList<QJsonArray> batches{sessions("One"), sessions("Two")};
        f.transport.queuedForPath[route] = {{202, answer()}, {202, answer(digest, 2)}};
        f.beat(batches);
        QCOMPARE(f.beat(batches).size(), 1);
        // A heartbeat that stops halfway leaves the relay with part of the chain.
        f.transport.queuedForPath[route] = {{409, R"({"code":"snapshot_required"})"},
                                            {202, answer()},
                                            {503, R"({"code":"unavailable"})"}};
        QCOMPARE(f.beat(batches).size(), 3);
        QVERIFY(!Access::error(f.client).isEmpty());
        f.transport.responseForPath.insert(route, answer());
        QCOMPARE(f.beat(batches).size(), 2);
    }

    void sessionsAnotherMachineOwnsStayOutOfHeartbeats() {
        Fixture f;
        QVERIFY(f.remember("session-here"));
        QVERIFY(f.remember("session-elsewhere"));
        const QString elsewhere = "session_owned_by_other_machine";
        f.transport.queuedForPath[route] = {{202, refusing("session-elsewhere", elsewhere)}};
        auto sent = f.publish();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sessionIds(sent.first()), (QStringList{"session-elsewhere", "session-here"}));
        QVERIFY(Access::refusedSessions(f.client).contains("session-elsewhere"));

        // The next heartbeat leaves it out, and the relay can keep a digest for what is left;
        // the session stays refused, so its events and keys stay here.
        sent = f.publish();
        QCOMPARE(sent.size(), 1);
        QCOMPARE(sessionIds(sent.first()), QStringList{"session-here"});
        QCOMPARE(Access::refusedSessions(f.client), QSet<QString>{"session-elsewhere"});
        for (int beat = 0; beat < 2; ++beat) {
            sent = f.publish();
            QCOMPARE(sent.size(), 1);
            QVERIFY2(compact(sent.first(), digest),
                     QJsonDocument(sent.first()).toJson().constData());
            QCOMPARE(Access::refusedSessions(f.client), QSet<QString>{"session-elsewhere"});
        }
    }

    void aSessionOwnedElsewhereIsOfferedAgainAfterAnHour() {
        OwnedElsewhereSessions owned;
        const QString elsewhere = "session_owned_by_other_machine";
        const QJsonArray sent{QJsonObject{{"id", "a"}}, QJsonObject{{"id", "b"}},
                              QJsonObject{{"sessionId", "c"}}};
        const qint64 start = 1'000'000;
        // Another refusal is not a lasting one: the session goes in every heartbeat.
        owned.note(sent,
                   QJsonDocument::fromJson(refusing("b", "session_generation_conflict")).object(),
                   start);
        QVERIFY(owned.heldBack(start).isEmpty());
        owned.note(sent, QJsonDocument::fromJson(refusing("b", elsewhere)).object(), start);
        owned.note({QJsonObject{{"sessionId", "c"}}},
                   QJsonDocument::fromJson(refusing("c", elsewhere)).object(), start + 10);
        // A request that did not carry a held session leaves it held.
        owned.note({QJsonObject{{"id", "a"}}}, QJsonDocument::fromJson(answer()).object(),
                   start + 20);
        QCOMPARE(owned.heldBack(start + 20), (QSet<QString>{"b", "c"}));
        QCOMPARE(OwnedElsewhereSessions::without(sent, {"b", "c"}),
                 (QJsonArray{QJsonObject{{"id", "a"}}}));
        QCOMPARE(OwnedElsewhereSessions::without(sent, {}), sent);

        const qint64 hour = OwnedElsewhereSessions::retryMilliseconds;
        QCOMPARE(owned.heldBack(start + hour - 1), (QSet<QString>{"b", "c"}));
        QCOMPARE(owned.heldBack(start + hour), QSet<QString>{"c"});
        QVERIFY(owned.heldBack(start + 10 + hour).isEmpty());
        // Offered again: still another machine's waits another hour; accepted is sent from now on.
        owned.note(sent, QJsonDocument::fromJson(refusing("b", elsewhere)).object(),
                   start + 10 + hour);
        QCOMPARE(owned.heldBack(start + 10 + hour), QSet<QString>{"b"});
        owned.retain({"a", "c"});
        QVERIFY(owned.heldBack(start + 10 + hour).isEmpty());
        owned.note(sent, QJsonDocument::fromJson(refusing("a", elsewhere)).object(), start);
        owned.clear();
        QVERIFY(owned.heldBack(start).isEmpty());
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
