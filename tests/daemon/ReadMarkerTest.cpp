// The read marker against the daemon's own bookkeeping events (T-23). A client marks what it
// received; an event the daemon recorded around that moment must not bring the unread mark back,
// and nothing the user has not seen may be skipped. Scripted fake providers only.
#include "storage/ReadMarker.h"
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>

using namespace faifocode::daemon;

namespace {

struct Conversation final {
    agent_test::Fixture fixture;
    QString id;

    // One finished turn whose provider reported everything it had to say.
    bool open() {
        if (!fixture.open())
            return false;
        id = fixture.start("claude", "hello");
        return !id.isEmpty() && turnEnds(1);
    }
    bool turnEnds(const int count) {
        return QTest::qWaitFor(
            [&] {
                return fixture.count(id, "turn.completed") == count && stored().state == "ready";
            },
            5000);
    }
    StoredSession stored() const {
        for (const auto& session : fixture.journal->sessions())
            if (session.id == id)
                return session;
        return {};
    }
    qint64 last() const { return stored().lastCursor; }
    bool read() const { return stored().lastSeenCursor >= stored().lastCursor; }
    QJsonObject markSeen(const qint64 cursor) {
        return fixture.host->handleCommand(
            agent_test::request("session.mark_seen", {{"cursor", cursor}}, id, 1), "desktop-test");
    }
    // As the provider's adapter reports it, through the host and its one append path.
    bool record(const QString& type) {
        const qint64 before = last();
        const QString status =
            type == "turn.completed" ? QStringLiteral("completed") : QStringLiteral("other");
        emit fixture.claude->canonicalEvent(
            id, type,
            {{"status", status},
             {"tasks", QJsonArray{QJsonObject{{"task_id", QString::number(before)},
                                              {"status", "completed"},
                                              {"title", "Fixture task"}}}},
             {"mode", "runtime"}});
        return last() > before;
    }
    bool rename(const QString& title) {
        const qint64 before = last();
        return fixture.host
                   ->handleCommand(agent_test::request("session.rename", {{"title", title}}, id, 1),
                                   "desktop-test")
                   .value("ok")
                   .toBool() &&
               last() == before + 1;
    }
};

bool storeSession(LocalJournal& journal, const QString& id, const QString& worktree) {
    StoredSession session;
    session.id = id;
    session.worktreePath = worktree;
    session.adapter = QStringLiteral("codex");
    session.state = QStringLiteral("ready");
    session.generation = 1;
    session.title = id;
    return journal.upsertSession(session);
}

const QStringList news{"turn.completed",
                       "turn.steered",
                       "turn.interrupt_failed",
                       "runtime.error",
                       "runtime.stopped",
                       "user.message",
                       "item.completed",
                       "assistant.delta",
                       "approval.requested",
                       "question.deferred",
                       "question.expired",
                       "agent_message.state",
                       "provider.runtime",
                       "session.configuration_changed",
                       "conversation.context_changed",
                       "task.child_linked",
                       "an.event_added_later",
                       "usage",
                       "usage.limits.reached",
                       ""};

} // namespace

class ReadMarkerTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void onlyTheListedTypesAreBookkeeping() {
        for (const auto type : read_marker::bookkeeping)
            QVERIFY(read_marker::isBookkeeping(type));
        for (const QString& type : news)
            QVERIFY2(!read_marker::isBookkeeping(type), qPrintable(type));
    }

    // The order that lost the mark: the rename is journaled, then the client that has not
    // received it yet marks the end of the turn.
    void bookkeepingRecordedBeforeTheMarkIsRead() {
        Conversation conversation;
        QVERIFY(conversation.open());
        const qint64 received = conversation.last();
        QVERIFY(!conversation.read());
        QVERIFY(conversation.rename("Named while it was opened"));
        QVERIFY(conversation.record("tasks.changed"));
        const auto reply = conversation.markSeen(received);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(agent_test::text(reply)));
        QCOMPARE(conversation.last(), received + 2);
        QCOMPARE(reply.value("last_event_cursor").toInteger(), received + 2);
        QCOMPARE(reply.value("last_seen_cursor").toInteger(), received + 2);
        QVERIFY(conversation.read());
    }

    void bookkeepingRecordedAfterTheMarkStaysRead() {
        Conversation conversation;
        QVERIFY(conversation.open());
        QVERIFY(conversation.markSeen(conversation.last()).value("ok").toBool());
        QVERIFY(conversation.read());
        QVERIFY(conversation.rename("Named after it was read"));
        QVERIFY(conversation.read());
        QVERIFY(conversation.record("tasks.changed"));
        QVERIFY(conversation.record("usage.session"));
        QVERIFY(conversation.read());
        // The marker is durable, and the catalog a client restores from says the same.
        conversation.fixture.restart();
        QVERIFY(conversation.read());
        const auto listed = conversation.fixture.host->handleCommand(
            agent_test::request("session.list"), "desktop-test");
        const auto row = listed.value("sessions").toArray().first().toObject();
        QCOMPARE(row.value("session_id").toString(), conversation.id);
        QCOMPARE(row.value("last_seen_cursor").toInteger(), conversation.last());
        QCOMPARE(row.value("last_event_cursor").toInteger(), conversation.last());
    }

    void anUnreadResultStaysUnreadPastBookkeeping() {
        Conversation conversation;
        QVERIFY(conversation.open());
        const qint64 seen = conversation.stored().lastSeenCursor;
        QVERIFY(conversation.rename("Named while nobody looked"));
        QVERIFY(!conversation.read());
        QCOMPARE(conversation.stored().lastSeenCursor, seen);
    }

    // mark_seen for the first turn arrives after the second one ended, with bookkeeping on both
    // sides of it.
    void aLateMarkDoesNotHideTheNextResult() {
        Conversation conversation;
        QVERIFY(conversation.open());
        const qint64 first = conversation.last();
        QVERIFY(conversation.rename("Between the two turns"));
        const qint64 renamed = conversation.last();
        QCOMPARE(conversation.fixture.start("claude", "again", conversation.id), conversation.id);
        QVERIFY(conversation.turnEnds(2));
        QVERIFY(conversation.rename("After the second turn"));
        QVERIFY(conversation.markSeen(first).value("ok").toBool());
        QVERIFY(!conversation.read());
        QCOMPARE(conversation.stored().lastSeenCursor, renamed);
        // Bookkeeping recorded now does not carry the marker over the unread turn either.
        QVERIFY(conversation.rename("Later still"));
        QCOMPARE(conversation.stored().lastSeenCursor, renamed);
        // Reading the second turn does, and an older mark cannot take that back.
        QVERIFY(conversation.markSeen(conversation.last()).value("ok").toBool());
        QVERIFY(conversation.read());
        QVERIFY(conversation.markSeen(first).value("ok").toBool());
        QVERIFY(conversation.read());
    }

    void otherEventsMakeAReadConversationUnread_data() {
        QTest::addColumn<QString>("type");
        for (const QString& type :
             {QStringLiteral("runtime.error"), QStringLiteral("runtime.stopped"),
              QStringLiteral("turn.completed"), QStringLiteral("approval.requested"),
              QStringLiteral("agent_message.state"), QStringLiteral("an.event_added_later")})
            QTest::newRow(qPrintable(type)) << type;
    }

    void otherEventsMakeAReadConversationUnread() {
        QFETCH(QString, type);
        // Recorded after the mark, and between what the client received and the mark.
        for (const bool beforeTheMark : {false, true}) {
            Conversation conversation;
            QVERIFY(conversation.open());
            const qint64 received = conversation.last();
            if (!beforeTheMark) {
                QVERIFY(conversation.markSeen(received).value("ok").toBool());
                QVERIFY(conversation.read());
            }
            QVERIFY(conversation.record(type));
            QVERIFY(conversation.rename("Recorded on top"));
            if (beforeTheMark)
                QVERIFY(conversation.markSeen(received).value("ok").toBool());
            QVERIFY(!conversation.read());
            QCOMPARE(conversation.stored().lastSeenCursor, received);
        }
    }

    void theMarkerFollowsBookkeepingInItsOwnGenerationOnly() {
        QTemporaryDir directory;
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        QVERIFY(storeSession(journal, "one", directory.path()));
        QVERIFY(storeSession(journal, "two", directory.path()));
        const auto append = [&](const QString& id, const QString& type) {
            return journal.appendEvent(id, 1, type, {{"value", 1}});
        };
        for (const QString& type : news) {
            if (type.isEmpty())
                continue;
            const qint64 marker = append("one", "turn.completed");
            for (const auto quiet : read_marker::bookkeeping)
                QVERIFY(append("one", quiet.toString()) > 0);
            const qint64 through = marker + qint64(read_marker::bookkeeping.size());
            QCOMPARE(journal.readThrough("one", 1, marker), through);
            QCOMPARE(append("one", type), through + 1);
            QVERIFY(append("one", "session.renamed") > 0);
            QVERIFY2(journal.readThrough("one", 1, marker) == through, qPrintable(type));
        }
        // Another conversation or generation neither lends nor takes events.
        QCOMPARE(append("two", "turn.completed"), 1);
        QCOMPARE(journal.readThrough("two", 1, 1), 1);
        QCOMPARE(journal.readThrough("one", 2, 1), 1);
    }

    // The query runs on the daemon's main thread, so it seeks and stays bounded.
    void theMarkerQueryIsASeekWithABound() {
        QTemporaryDir directory;
        const QString path = directory.filePath("journal.sqlite3");
        LocalJournal journal(path);
        QVERIFY(storeSession(journal, "long", directory.path()));
        const int bound = read_marker::maximumBookkeepingRun;
        const qint64 marker = journal.appendEvent("long", 1, "turn.completed", {});
        const QString name = QStringLiteral("read-marker-plan");
        QString plan;
        bool prepared = false;
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", name);
            database.setDatabaseName(path);
            QVERIFY(database.open());
            QSqlQuery query(database);
            prepared = query.prepare(QStringLiteral("EXPLAIN QUERY PLAN ") +
                                     QString::fromLatin1(read_marker::eventsAfterMarker));
            for (const QVariant& value : {QVariant("long"), QVariant(1), QVariant(1), QVariant(9)})
                query.addBindValue(value);
            prepared = prepared && query.exec();
            while (query.next())
                plan += query.value(3).toString() + u'\n';
        }
        QSqlDatabase::removeDatabase(name);
        QVERIFY(prepared);
        QCOMPARE(plan.trimmed(),
                 QStringLiteral("SEARCH events USING INDEX sqlite_autoindex_events_1 "
                                "(session_id=? AND generation=? AND cursor>?)"));
        for (int index = 0; index < bound + 3; ++index)
            QVERIFY(journal.appendEvent("long", 1, "usage.limits", {}) > 0);
        QCOMPARE(journal.readThrough("long", 1, marker), marker + bound);
        QCOMPARE(journal.readThrough("long", 1, marker + bound), marker + bound + 3);
    }
};

QTEST_GUILESS_MAIN(ReadMarkerTest)
#include "ReadMarkerTest.moc"
