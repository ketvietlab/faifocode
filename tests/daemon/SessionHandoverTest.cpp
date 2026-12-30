// ADR 2026-12-30: a conversation hands over to a new context, on request and above the limit,
// with the scripted fake provider. No real provider is started.
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"

#include <QTest>

using namespace faifocode::daemon;

namespace {

struct Run final {
    agent_test::Fixture fixture;

    QJsonObject command(const QString& type, const QJsonObject& payload,
                        const QString& session = {}) {
        return fixture.host->handleCommand(
            agent_test::request(type, payload, session, session.isEmpty() ? -1 : 1),
            "desktop-test");
    }
    StoredSession stored(const QString& session) const {
        for (const StoredSession& found : fixture.journal->sessions())
            if (found.id == session)
                return found;
        return {};
    }
    bool turn(const QString& prompt, QString& session) {
        const int before = session.isEmpty() ? 0 : fixture.count(session, "turn.completed");
        const QString started = fixture.start("codex", prompt, session);
        if (started.isEmpty())
            return false;
        session = started;
        return QTest::qWaitFor(
            [&] {
                return fixture.count(session, "turn.completed") > before &&
                       stored(session).state == "ready";
            },
            5000);
    }
    bool movedOn(const QString& session) const {
        return QTest::qWaitFor([&] { return fixture.count(session, "session.context_reset") == 1; },
                               5000);
    }
    QByteArray log() const { return agent_test::logText(fixture.codexLog); }
};

} // namespace

class SessionHandoverTest final : public QObject {
    Q_OBJECT
  private slots:
    void theNextTurnOpensANewThreadWithTheNote() {
        Run run;
        QVERIFY(run.fixture.open());
        QString session;
        QVERIFY(run.turn("hello", session));
        const QString before = run.stored(session).threadId;
        QVERIFY(!before.isEmpty());

        const QJsonObject asked = run.command("session.handover", {}, session);
        QVERIFY2(asked.value("ok").toBool(), qPrintable(agent_test::text(asked)));
        QVERIFY(run.movedOn(session));
        QVERIFY(run.stored(session).threadId.isEmpty());

        QVERIFY(run.turn("go on", session));
        QVERIFY(run.stored(session).threadId != before);
        QVERIFY2(run.log().contains("NOTE-FOR-TEST"), run.log().constData());
        // Read once: the turn after it opens with the user's words.
        const int opened = run.log().count("opened:");
        QVERIFY(run.turn("and again", session));
        QCOMPARE(run.log().count("opened:"), opened);
    }

    void aTurnAboveTheLimitHandsOverByItself() {
        Run run;
        QVERIFY(run.fixture.open());
        const QJsonObject saved = run.command(
            "agent.options.apply",
            {{"options", QJsonObject{{"idle_compaction", true}, {"handover_tokens", 200000}}},
             {"expected_revision", 0}});
        QVERIFY2(saved.value("ok").toBool(), qPrintable(agent_test::text(saved)));
        // A client that does not know the limit leaves it.
        const QJsonObject older = run.command(
            "agent.options.apply",
            {{"options", QJsonObject{{"idle_compaction", false}}}, {"expected_revision", 1}});
        QCOMPARE(older.value("options").toObject().value("handover_tokens").toInt(), 200000);

        QString session;
        QVERIFY(run.turn("big-context", session));
        QVERIFY(run.movedOn(session));
        QCOMPARE(run.fixture.count(session, "turn.completed"), 2);
    }

    void aLimitOutOfRangeAndAnUnstartedConversationAreRefused() {
        Run run;
        QVERIFY(run.fixture.open());
        const QJsonObject refused = run.command(
            "agent.options.apply",
            {{"options", QJsonObject{{"idle_compaction", true}, {"handover_tokens", 10}}},
             {"expected_revision", 0}});
        QCOMPARE(refused.value("error_code").toString(), "invalid_options");
        QString session;
        QVERIFY(run.turn("hello", session));
        QVERIFY(run.command("session.handover", {}, session).value("ok").toBool());
        QVERIFY(run.movedOn(session));
        QCOMPARE(run.command("session.handover", {}, session).value("error_code").toString(),
                 "nothing_to_hand_over");
    }
};

QTEST_MAIN(SessionHandoverTest)
#include "SessionHandoverTest.moc"
