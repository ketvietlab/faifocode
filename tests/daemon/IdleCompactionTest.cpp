// ADR 0139: a resting conversation, or a team's leader, compacts its native context shortly
// before the provider's prompt cache expires. The policy cases are pure; the protocol cases
// run the scripted fake providers with a fake clock. No real provider is started.
#include "runtime/IdleCompaction.h"
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"

#include <QStandardPaths>
#include <QTest>
#include <QTimeZone>

using namespace faifocode::daemon;

namespace {

const QDateTime base(QDate(2026, 1, 1), QTime(9, 0), QTimeZone::UTC);

std::optional<StoredSession> storedSession(const LocalJournal& journal, const QString& id) {
    for (const StoredSession& session : journal.sessions())
        if (session.id == id)
            return session;
    return std::nullopt;
}

idle_compaction::Thread resting(const QString& provider, const QString& ttl = {},
                                const QString& role = {}) {
    return {.provider = provider, .role = role, .cacheTtl = ttl, .lastTurnEnded = base};
}

} // namespace

class IdleCompactionTest final : public QObject {
    Q_OBJECT

  private:
    struct Run final {
        agent_test::Fixture fixture;
        qint64 minutes{0};
        bool open() {
            if (!fixture.open())
                return false;
            fixture.host->setClockForTest([this] { return base.addSecs(minutes * 60); });
            return true;
        }
        bool ready(const QString& session) const {
            const auto stored = storedSession(*fixture.journal, session);
            return stored && stored->state == QStringLiteral("ready");
        }
        // Lets the conversation rest until `at` minutes after its turn ended, then runs the
        // compactions due by then.
        void restUntil(const qint64 at) {
            minutes = at;
            fixture.host->runDueIdleCompactions();
        }
        int compactions(const QString& session) const {
            int total = 0;
            for (const QJsonObject& payload : fixture.payloads(session, "turn.completed"))
                total += payload.value("compaction").toString() == QStringLiteral("idle");
            return total;
        }
        QJsonObject command(const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        }
    };

    static bool turn(Run& run, const QString& provider, const QString& prompt, QString& session) {
        const int before = session.isEmpty() ? 0 : run.fixture.count(session, "turn.completed");
        const QString started = run.fixture.start(provider, prompt, session);
        if (started.isEmpty())
            return false;
        session = started;
        return QTest::qWaitFor(
            [&] {
                return run.fixture.count(session, "turn.completed") > before && run.ready(session);
            },
            5000);
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void aWarmCacheIsCompactedAtNinetyPercentOfItsLifetime() {
        QCOMPARE(idle_compaction::dueAt(resting("claude", "1h")), base.addSecs(54 * 60));
        QCOMPARE(idle_compaction::dueAt(resting("codex")), base.addSecs(27 * 60));
        QCOMPARE(idle_compaction::dueAt(resting("claude", "1h", "leader")), base.addSecs(54 * 60));
    }

    void threadsThatAreNeverCompactedWhileTheyRest() {
        // A five-minute or unknown Claude cache, providers without a compaction command.
        QVERIFY(!idle_compaction::dueAt(resting("claude", "5m")));
        QVERIFY(!idle_compaction::dueAt(resting("claude")));
        QVERIFY(!idle_compaction::dueAt(resting("cursor")));
        QVERIFY(!idle_compaction::dueAt(resting("copilot")));
        // Developers and reviewers without an unfinished task do not compact.
        QVERIFY(!idle_compaction::dueAt(resting("claude", "1h", "developer")));
        QVERIFY(!idle_compaction::dueAt(resting("codex", {}, "reviewer")));
        auto reviewer = resting("codex", {}, "reviewer");
        reviewer.unfinishedReviewTask = true;
        QCOMPARE(idle_compaction::dueAt(reviewer), base.addSecs(27 * 60));
        auto off = resting("codex");
        off.enabled = false;
        QVERIFY(!idle_compaction::dueAt(off));
        auto compacted = resting("codex");
        compacted.lastTurnCompacted = true;
        QVERIFY(!idle_compaction::dueAt(compacted));
        QVERIFY(!idle_compaction::dueAt({.provider = "codex"}));
    }

    void aDueCompactionChecksTheConversationFirst() {
        const QDateTime due = base.addSecs(54 * 60);
        const idle_compaction::Moment ready{
            .due = due, .now = due, .contextTokens = 250'000, .idle = true, .hasThread = true};
        QCOMPARE(idle_compaction::refusal(ready), QString{});
        auto late = ready;
        late.now = due.addSecs(30);
        QCOMPARE(idle_compaction::refusal(late), QString{});
        late.now = due.addSecs(61);
        QCOMPARE(idle_compaction::refusal(late), QStringLiteral("lapsed"));
        auto small = ready;
        small.contextTokens = 199'999;
        QCOMPARE(idle_compaction::refusal(small), QStringLiteral("small"));
        small.contextTokens = -1;
        QCOMPARE(idle_compaction::refusal(small), QStringLiteral("small"));
        auto busy = ready;
        busy.idle = false;
        QCOMPARE(idle_compaction::refusal(busy), QStringLiteral("busy"));
        auto fresh = ready;
        fresh.hasThread = false;
        QCOMPARE(idle_compaction::refusal(fresh), QStringLiteral("no_thread"));
    }

    // Through the daemon: Claude's /compact on the resumed thread, 54 minutes after a turn
    // that wrote a one-hour cache, as a quiet turn that schedules no other.
    void aRestingClaudeConversationCompactsBeforeItsCacheExpires() {
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(turn(run, "claude", "big-context", session));
        const QString thread = storedSession(*run.fixture.journal, session)->threadId;
        // The user read the answer before resting.
        const QJsonObject seen = run.fixture.host->handleCommand(
            agent_test::request("session.mark_seen", {}, session, 1), "desktop-test");
        QVERIFY2(seen.value("ok").toBool(), qPrintable(agent_test::text(seen)));
        run.restUntil(53);
        QCOMPARE(run.compactions(session), 0);
        run.restUntil(54);
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        // Read before, read after: the compaction is not news.
        const auto compacted = storedSession(*run.fixture.journal, session);
        QVERIFY(compacted->lastSeenCursor > seen.value("last_seen_cursor").toInteger());
        QVERIFY(agent_test::logText(run.fixture.claudeLog)
                    .contains(("compact:" + session + ":/compact:" + thread).toUtf8()));
        const QList<QJsonObject> messages = run.fixture.payloads(session, "user.message");
        QCOMPARE(messages.last().value("compaction").toString(), QStringLiteral("idle"));
        QVERIFY(run.fixture.count(session, "item.completed") >= 2);
        QCOMPARE(storedSession(*run.fixture.journal, session)->threadId, thread);
        // The compaction's own end schedules nothing.
        run.restUntil(54 + 120);
        QCOMPARE(run.compactions(session), 1);
        // The next turn the user sends runs normally and schedules again.
        QVERIFY(turn(run, "claude", "big-context again", session));
        const qint64 ended = run.minutes;
        run.restUntil(ended + 54);
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session), 2, 5000);
    }

    void aShortCacheASmallContextOrALateTimerIsLeftAlone() {
        Run run;
        QVERIFY(run.open());
        QString shortCache;
        QVERIFY(turn(run, "claude", "big-context short-cache", shortCache));
        QString small;
        QVERIFY(turn(run, "codex", "hello", small));
        QString late;
        QVERIFY(turn(run, "codex", "big-context", late));
        // The computer slept through every due time.
        run.restUntil(180);
        for (const QString& session : {shortCache, small, late})
            QCOMPARE(run.compactions(session), 0);
        QVERIFY(!agent_test::logText(run.fixture.codexLog).contains("compact:"));
        QVERIFY(!agent_test::logText(run.fixture.claudeLog).contains("compact:"));
    }

    // Codex has no cache lifetime to report; its thread compacts through the app-server's
    // thread/compact/start after 27 minutes.
    void aRestingCodexConversationCompactsThroughTheAppServer() {
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(turn(run, "codex", "big-context", session));
        const QString thread = storedSession(*run.fixture.journal, session)->threadId;
        run.restUntil(26);
        QCOMPARE(run.compactions(session), 0);
        run.restUntil(27);
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QVERIFY(agent_test::logText(run.fixture.codexLog).contains(("compact:" + thread).toUtf8()));
        run.restUntil(27 + 60);
        QCOMPARE(run.compactions(session), 1);
    }

    void theAgentOptionTurnsItOff() {
        Run run;
        QVERIFY(run.open());
        QJsonObject read = run.command("agent.options.read", {});
        QVERIFY2(read.value("ok").toBool(), qPrintable(agent_test::text(read)));
        QCOMPARE(read.value("revision").toInteger(), 0);
        QCOMPARE(read.value("options").toObject().value("idle_compaction").toBool(), true);
        QString session;
        QVERIFY(turn(run, "codex", "big-context", session));
        // Turned off while the conversation rests: the waiting compaction is dropped.
        const QJsonObject off = run.command(
            "agent.options.apply",
            {{"options", QJsonObject{{"idle_compaction", false}}}, {"expected_revision", 0}});
        QVERIFY2(off.value("ok").toBool(), qPrintable(agent_test::text(off)));
        QCOMPARE(off.value("revision").toInteger(), 1);
        run.restUntil(27);
        QCOMPARE(run.compactions(session), 0);
        // Off, a turn's end schedules none.
        QVERIFY(turn(run, "codex", "big-context", session));
        run.restUntil(run.minutes + 27);
        QCOMPARE(run.compactions(session), 0);
        // Stale and malformed changes are refused.
        QCOMPARE(
            run.command("agent.options.apply", {{"options", QJsonObject{{"idle_compaction", true}}},
                                                {"expected_revision", 0}})
                .value("error_code")
                .toString(),
            QStringLiteral("options_conflict"));
        QCOMPARE(run.command("agent.options.apply",
                             {{"options", QJsonObject{{"idle_compaction", "yes"}}},
                              {"expected_revision", 1}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_options"));
        read = run.command("agent.options.read", {});
        QCOMPARE(read.value("options").toObject().value("idle_compaction").toBool(), false);
        // A phone cannot change it.
        QCOMPARE(
            run.fixture.host
                ->handleCommand(agent_test::request("agent.options.read", {}), "cloud-control-v2")
                .value("error_code")
                .toString(),
            QStringLiteral("unknown_operation"));
    }

    void aTeamDeveloperDoesNotCompact() {
        Run run;
        QVERIFY(run.open());
        const QJsonObject created = run.command(
            "team.create",
            {{"repository", run.fixture.directory.path()},
             {"name", "Idle"},
             {"goal", "Rest"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        QString leader = members.at(0).toObject().value("session_id").toString();
        QString developer = members.at(1).toObject().value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QVERIFY(turn(run, "claude", "big-context", leader));
        QVERIFY(turn(run, "codex", "big-context", developer));
        run.restUntil(27);
        run.restUntil(54);
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader), 1, 5000);
        QCOMPARE(run.compactions(developer), 0);
        QVERIFY(!agent_test::logText(run.fixture.codexLog).contains("compact:"));
    }

    void aReviewerOnlyCompactsItsCurrentUnfinishedTask_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("switchBeforeDue");
        QTest::newRow("current task in review") << QString("in_review") << false;
        QTest::newRow("current task already done") << QString("done") << false;
        QTest::newRow("context replaced before due") << QString("in_review") << true;
    }

    void aReviewerOnlyCompactsItsCurrentUnfinishedTask() {
        QFETCH(QString, state);
        QFETCH(bool, switchBeforeDue);
        Run run;
        QVERIFY(run.open());
        const auto created = run.command(
            "team.create",
            {{"repository", run.fixture.directory.path()},
             {"name", "Review"},
             {"goal", "Review the task"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        QStringList ids;
        QString reviewer;
        for (const auto& value : created.value("team").toObject().value("members").toArray()) {
            const auto member = value.toObject();
            ids.append(member.value("session_id").toString());
            if (member.value("role") == "reviewer")
                reviewer = ids.last();
        }
        QVERIFY(!reviewer.isEmpty());
        QVERIFY(turn(run, "claude", "big-context", reviewer));
        const QString thread = storedSession(*run.fixture.journal, reviewer)->threadId;
        QVERIFY(!thread.isEmpty());
        auto document = run.fixture.journal->teamDocuments().first();
        const auto teamId = document.value("id").toString().toLongLong();
        QVERIFY(teamId > 0);
        const auto revision = document.value("revision").toInteger();
        document.insert("revision", revision + 1);
        document.insert("tasks", QJsonArray{QJsonObject{{"id", "T-1"}, {"state", state}}});
        document.insert("contexts",
                        QJsonObject{{reviewer, QJsonObject{{"task", "T-1"}, {"thread", thread}}}});
        QVERIFY(run.fixture.journal->saveTeam(teamId, revision, document, ids));
        run.fixture.restart();
        run.fixture.host->setClockForTest([&run] { return base.addSecs(run.minutes * 60); });
        QVERIFY(turn(run, "claude", "big-context", reviewer));
        if (switchBeforeDue) {
            auto* coordinator = run.fixture.host->findChild<teams::TeamCoordinator*>();
            QVERIFY(coordinator);
            coordinator->noteContextReset(reviewer, {.next = {.task = "T-2", .thread = thread}});
        }
        run.restUntil(54);
        if (state != "done" && !switchBeforeDue) {
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(reviewer), 1, 5000);
        } else {
            for (const auto& payload : run.fixture.payloads(reviewer, "user.message"))
                QVERIFY(payload.value("compaction") != "idle");
        }
    }
};

QTEST_GUILESS_MAIN(IdleCompactionTest)
#include "IdleCompactionTest.moc"
