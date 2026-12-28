// ADR 0139: a resting conversation, or a team's leader, compacts its native context shortly
// before the provider's prompt cache expires. The policy cases are pure; the protocol cases
// run the scripted fake providers with a fake clock. No real provider is started.
#include "runtime/IdleCompaction.h"
#include "AgentTestFixture.h"
#include "storage/LocalJournal.h"

#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <QTimeZone>

#include <optional>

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
        bool open(bool endpoint = false) {
            if (!fixture.open(endpoint))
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
        int compactions(const QString& session, const QString& source = "idle") const {
            int total = 0;
            for (const QJsonObject& payload : fixture.payloads(session, "turn.completed"))
                total += payload.value("compaction").toString() == source;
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

    static QString createTeam(Run& run, const QString& provider, const QString& role = "leader",
                              const std::optional<int> leaderLimit = std::nullopt) {
        QJsonObject payload{
            {"repository", run.fixture.directory.path()},
            {"name", "Post-turn compact"},
            {"goal", "Exercise the completion boundary"},
            {"integration_branch", "integration"},
            {"execution_policy", "full"},
            {"risk_acknowledged", true},
            {"plan", QJsonObject{{"leader", QJsonObject{{"provider", provider}}},
                                 {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                 {"reviewer", QJsonObject{{"provider", provider}}}}}};
        if (leaderLimit)
            payload.insert("leader_compact_tokens", *leaderLimit);
        const auto created = run.command("team.create", payload);
        for (const auto& value : created.value("team").toObject().value("members").toArray()) {
            const auto member = value.toObject();
            if (member.value("role") == role)
                return member.value("session_id").toString();
        }
        return {};
    }

    static bool setIdleEnabled(Run& run, bool enabled) {
        const auto options = run.command("agent.options.read", {});
        return run
            .command("agent.options.apply",
                     {{"expected_revision", options.value("revision")},
                      {"options", QJsonObject{{"idle_compaction", enabled}}}})
            .value("ok")
            .toBool();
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

    void aTeamLeaderCompactsFromCurrentTurnUsage_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<int>("tokens");
        QTest::addColumn<QString>("behavior");
        QTest::addColumn<bool>("expected");
        for (const QString provider : {QStringLiteral("codex"), QStringLiteral("claude")}) {
            for (const int tokens : {149999, 150000, 150001})
                QTest::newRow(qPrintable(provider + QString::number(tokens)))
                    << provider << tokens << QString("normal") << (tokens > 150000);
            for (const QString behavior : {QStringLiteral("missing"), QStringLiteral("failed"),
                                           QStringLiteral("interrupted"), QStringLiteral("native")})
                QTest::newRow(qPrintable(provider + behavior))
                    << provider << 250000 << behavior << false;
        }
        QTest::newRow("codex-stale") << QString("codex") << 250000 << QString("stale") << false;
        QTest::newRow("claude-live-background")
            << QString("claude") << 250000 << QString("background") << false;
    }

    void aTeamLeaderCompactsFromCurrentTurnUsage() {
        QFETCH(QString, provider);
        QFETCH(int, tokens);
        QFETCH(QString, behavior);
        QFETCH(bool, expected);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, provider);
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QVERIFY(setIdleEnabled(run, behavior == "native"));
        const int before = run.fixture.count(leader, "turn.completed");
        QCOMPARE(run.fixture.start(provider, QString("post-turn %1 %2").arg(tokens).arg(behavior),
                                   leader),
                 leader);
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") > before, 5000);
        if (expected) {
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
            const auto complete = run.fixture.payloads(leader, "turn.completed").last();
            const auto usage = run.fixture.payloads(leader, "usage.context").last();
            QCOMPARE(usage.value("tokenUsage")
                         .toObject()
                         .value("last")
                         .toObject()
                         .value("totalTokens")
                         .toInteger(),
                     20000);
            QVERIFY(!complete.contains("work_report"));
            QVERIFY(run.ready(leader));
            QVERIFY(turn(run, provider, "post-turn 250000 missing", leader));
        }
        run.restUntil(provider == "codex" ? 27 : 54);
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "post_turn"), expected ? 1 : 0);
        QCOMPARE(run.compactions(leader), 0);
    }

    // T-14: the team's own limit of the leader, in place of the 150,000 of a new team.
    void aLeaderCompactsAboveItsTeamsLimit_data() {
        QTest::addColumn<int>("limit");
        QTest::addColumn<int>("tokens");
        QTest::addColumn<bool>("expected");
        QTest::newRow("below") << 200000 << 199999 << false;
        QTest::newRow("at") << 200000 << 200000 << false;
        QTest::newRow("above") << 200000 << 200001 << true;
        QTest::newRow("lower than a new team's") << 100000 << 120000 << true;
        QTest::newRow("native") << 0 << 900000 << false;
    }

    void aLeaderCompactsAboveItsTeamsLimit() {
        QFETCH(int, limit);
        QFETCH(int, tokens);
        QFETCH(bool, expected);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex", "leader", limit);
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QVERIFY(turn(run, "codex", QString("post-turn %1 normal").arg(tokens), leader));
        if (expected)
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "post_turn"), expected ? 1 : 0);
    }

    // A limit changed while the leader works, or as its turn ends, counts for that turn's end
    // and does not stop the turn.
    void aLimitChangedDuringATurnCountsAtItsEnd_data() {
        QTest::addColumn<QString>("when");
        QTest::addColumn<int>("before");
        QTest::addColumn<int>("after");
        QTest::addColumn<bool>("expected");
        QTest::newRow("raised") << "turn.started" << 150000 << 300000 << false;
        QTest::newRow("native") << "turn.started" << 150000 << 0 << false;
        QTest::newRow("lowered") << "turn.started" << 300000 << 200000 << true;
        QTest::newRow("native at the end") << "turn.completed" << 150000 << 0 << false;
    }

    void aLimitChangedDuringATurnCountsAtItsEnd() {
        QFETCH(QString, when);
        QFETCH(int, before);
        QFETCH(int, after);
        QFETCH(bool, expected);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex", "leader", before);
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        const auto teamId = run.fixture.journal->teamDocuments().first().value("id");
        bool sent = false;
        QJsonObject changed;
        connect(run.fixture.host.get(), &SessionHost::eventReady, this,
                [&](const QJsonObject& event) {
                    if (sent || event.value("session_id") != leader ||
                        event.value("event_type") != when)
                        return;
                    sent = true;
                    changed = run.command("team.update",
                                          {{"team_id", teamId}, {"leader_compact_tokens", after}});
                });
        const int turns = run.fixture.count(leader, "turn.completed");
        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QVERIFY2(changed.value("ok").toBool(), qPrintable(agent_test::text(changed)));
        const auto ended = run.fixture.payloads(leader, "turn.completed").at(turns);
        QVERIFY(ended.value("reason").toString().isEmpty());
        if (expected)
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "post_turn"), expected ? 1 : 0);
    }

    void theLeaderIsNativeWhilePlanning_data() {
        QTest::addColumn<QString>("provider");
        QTest::newRow("codex") << QString("codex");
        QTest::newRow("claude") << QString("claude");
    }

    void theLeaderIsNativeWhilePlanning() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, provider);
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        const auto teamId = run.fixture.journal->teamDocuments().first().value("id");
        const auto plan = [&](bool planning) {
            const int turns = run.fixture.count(leader, "turn.completed");
            const auto changed =
                run.command("team.update", {{"team_id", teamId}, {"planning", planning}});
            // Opening or ending planning may tell the leader in a turn of its own.
            QTest::qWait(200);
            return changed.value("ok").toBool() &&
                   QTest::qWaitFor([&] { return run.ready(leader); }, 5000) &&
                   run.fixture.count(leader, "turn.completed") >= turns;
        };
        QVERIFY(plan(true));
        QVERIFY(turn(run, provider, "post-turn 250000 normal", leader));
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "post_turn"), 0);
        // Ending planning compacts nothing by itself; the next turn that ends above does.
        QVERIFY(plan(false));
        QCOMPARE(run.compactions(leader, "post_turn"), 0);
        QVERIFY(turn(run, provider, "post-turn 250000 normal", leader));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
    }

    // Planning opened as the turn ends drops the compaction that turn was due.
    void planningOpenedAsTheTurnEndsDropsTheCompaction() {
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex");
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        const auto teamId = run.fixture.journal->teamDocuments().first().value("id");
        bool sent = false;
        QJsonObject changed;
        connect(run.fixture.host.get(), &SessionHost::eventReady, this,
                [&](const QJsonObject& event) {
                    if (sent || event.value("session_id") != leader ||
                        event.value("event_type") != "turn.completed")
                        return;
                    sent = true;
                    changed = run.command("team.update", {{"team_id", teamId}, {"planning", true}});
                });
        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QVERIFY2(changed.value("ok").toBool(), qPrintable(agent_test::text(changed)));
        QTest::qWait(200);
        QCOMPARE(run.compactions(leader, "post_turn"), 0);
    }

    void anAgentMessageAtCompletionHasPriority() {
        Run run;
        QVERIFY(run.open(true));
        QString leader = createTeam(run, "codex");
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QString sender;
        QVERIFY(turn(run, "codex", "sender", sender));
        bool sent = false;
        QJsonObject receipt;
        connect(run.fixture.host.get(), &SessionHost::eventReady, this,
                [&](const QJsonObject& event) {
                    if (!sent && event.value("session_id") == leader &&
                        event.value("event_type") == "turn.completed") {
                        sent = true;
                        receipt = run.fixture.agents(
                            sender, "agents.send",
                            {{"to", run.fixture.number(leader)}, {"text", "queued at completion"}});
                    }
                });
        const int before = run.fixture.count(leader, "turn.completed");
        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QVERIFY2(receipt.value("ok").toBool(), qPrintable(agent_test::text(receipt)));
        QTRY_COMPARE_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed"), before + 2, 5000);
        QCOMPARE(run.compactions(leader, "post_turn"), 0);
        bool delivered = false;
        for (const auto& message : run.fixture.payloads(leader, "user.message"))
            delivered |= agent_test::text(message).contains("queued at completion");
        QVERIFY(delivered);
    }

    void aCodexLeaderInAGitCheckoutCompactsAfterTheTurn() {
        Run run;
        QVERIFY(run.open());
        QVERIFY(setIdleEnabled(run, false));
        const QString repository = run.fixture.directory.filePath("repository");
        QVERIFY(QDir().mkpath(repository));
        QCOMPARE(QProcess::execute("git", {"-C", repository, "init", "-q", "-b", "integration"}),
                 0);
        QCOMPARE(QProcess::execute("git", {"-C", repository, "-c", "user.name=Fixture", "-c",
                                           "user.email=fixture@example.invalid", "-c",
                                           "commit.gpgsign=false", "commit", "-q", "--allow-empty",
                                           "-m", "start"}),
                 0);
        const auto created = run.command(
            "team.create",
            {{"repository", repository},
             {"name", "Git checkout"},
             {"goal", "Exercise the leader's integration checkout"},
             {"integration_branch", "integration"},
             {"execution_policy", "full"},
             {"risk_acknowledged", true},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "codex"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const auto members = created.value("team").toObject().value("members").toArray();
        const QString leader = members.first().toObject().value("session_id").toString();
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        const auto before = storedSession(*run.fixture.journal, leader);
        QVERIFY(before && run.ready(leader));
        QVERIFY(before->worktreePath != repository);

        QJsonObject receipt;
        run.fixture.host->handleCommandDeferred(
            agent_test::request("session.start_turn",
                                {{"prompt", "post-turn 300459 normal"},
                                 {"expected_context_revision", before->contextRevision}},
                                leader, before->generation),
            "desktop-test", [&](const QJsonObject& result) { receipt = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!receipt.isEmpty(), 5000);
        QVERIFY2(receipt.value("ok").toBool(), qPrintable(agent_test::text(receipt)));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
        const auto after = storedSession(*run.fixture.journal, leader);
        QVERIFY(after && run.ready(leader));
        QCOMPARE(after->threadId, before->threadId);
        QCOMPARE(after->contextRevision, before->contextRevision);
        QCOMPARE(after->worktreePath, before->worktreePath);
        QCOMPARE(agent_test::logText(run.fixture.codexLog).count("compact:"), 1);
    }

    void stopOrRestartDiscardsAnUndispatchedCompaction_data() {
        QTest::addColumn<bool>("restart");
        QTest::newRow("stop") << false;
        QTest::newRow("daemon restart") << true;
    }

    void stopOrRestartDiscardsAnUndispatchedCompaction() {
        QFETCH(bool, restart);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex");
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QVERIFY(setIdleEnabled(run, false));
        bool cancelled = false;
        connect(
            run.fixture.host.get(), &SessionHost::eventReady, this, [&](const QJsonObject& event) {
                if (cancelled || event.value("session_id") != leader ||
                    event.value("event_type") != "turn.completed")
                    return;
                if (restart) {
                    QTimer::singleShot(0, this, [&] {
                        run.fixture.restart();
                        cancelled = true;
                    });
                } else {
                    (void)run.fixture.host->handleCommand(
                        agent_test::request("session.interrupt", {}, leader, 1), "desktop-test");
                    cancelled = true;
                }
            });
        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QTRY_VERIFY_WITH_TIMEOUT(cancelled, 5000);
        QVERIFY(turn(run, "codex", "post-turn 250000 missing", leader));
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "post_turn"), 0);
        QVERIFY(!agent_test::logText(run.fixture.codexLog).contains("compact:"));
    }

    void aPostTurnCompactionConsumesTheIdleOpportunity() {
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex");
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
        run.restUntil(27);
        QCOMPARE(run.compactions(leader), 0);
        QCOMPARE(run.compactions(leader, "post_turn"), 1);
    }

    void aFailedPostTurnCompactionLeavesTheSessionReady_data() {
        QTest::addColumn<QString>("provider");
        QTest::newRow("codex") << QString("codex");
        QTest::newRow("claude") << QString("claude");
    }

    void aFailedPostTurnCompactionLeavesTheSessionReady() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, provider);
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QFile failure((provider == "codex" ? run.fixture.codexLog : run.fixture.claudeLog) +
                      ".fail-compact");
        QVERIFY(failure.open(QIODevice::WriteOnly));
        failure.close();
        QVERIFY(turn(run, provider, "post-turn 250000 normal", leader));
        QTRY_COMPARE_WITH_TIMEOUT(run.fixture.count(leader, "runtime.error"), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        const auto errors = run.fixture.payloads(leader, "runtime.error");
        QCOMPARE(errors.last().value("compaction"), QJsonValue("post_turn"));
        run.restUntil(provider == "codex" ? 27 : 54);
        QCOMPARE(run.fixture.count(leader, "runtime.error"), 1);
        run.fixture.restart();
        run.fixture.host->setClockForTest([&run] { return base.addSecs(run.minutes * 60); });
        QVERIFY(turn(run, provider, "post-turn 85000 missing", leader));
        run.restUntil(run.minutes + (provider == "codex" ? 27 : 54));
        QTest::qWait(50);
        QCOMPARE(run.fixture.count(leader, "runtime.error"), 1);
    }

    void aTerminalCodexErrorBeforeCompactStartsLeavesTheNextTurnAlone() {
        Run run;
        QVERIFY(run.open());
        QString leader = createTeam(run, "codex");
        QVERIFY(!leader.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed") >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        QFile failure(run.fixture.codexLog + ".fail-compact-before-start");
        QVERIFY(failure.open(QIODevice::WriteOnly));
        failure.close();

        QVERIFY(turn(run, "codex", "post-turn 250000 normal", leader));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "post_turn"), 1, 5000);
        QVERIFY(run.ready(leader));
        const auto failed = run.fixture.payloads(leader, "turn.completed").last();
        QCOMPARE(failed.value("status"), QJsonValue("failed"));
        const int started = run.fixture.count(leader, "turn.started");
        const int completed = run.fixture.count(leader, "turn.completed");

        // The fake sends the failed compact's late notifications ahead of the new turn's reply.
        QVERIFY(turn(run, "codex", "after-failed-compact", leader));
        QCOMPARE(run.fixture.count(leader, "turn.started"), started + 1);
        QCOMPARE(run.fixture.count(leader, "turn.completed"), completed + 1);
        QCOMPARE(run.fixture.payloads(leader, "turn.completed").last().value("status"),
                 QJsonValue("completed"));
        QCOMPARE(run.fixture.count(leader, "runtime.error"), 1);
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
        QTest::addColumn<bool>("postTurn");
        // The reviewers' limit in the saved team; -1 for a team saved before the setting.
        QTest::addColumn<int>("limit");
        QTest::newRow("current task in review") << QString("in_review") << false << false << 150000;
        QTest::newRow("current task already done") << QString("done") << false << false << 150000;
        QTest::newRow("context replaced before due")
            << QString("in_review") << true << false << 150000;
        QTest::newRow("post-turn current") << QString("in_review") << false << true << 150000;
        QTest::newRow("post-turn done") << QString("done") << false << true << 150000;
        QTest::newRow("post-turn older team") << QString("in_review") << false << true << -1;
        QTest::newRow("post-turn native") << QString("in_review") << false << true << 0;
        QTest::newRow("post-turn below") << QString("in_review") << false << true << 300000;
        QTest::newRow("post-turn switched") << QString("in_review") << true << true << 150000;
        // The context was tied to the task before the team changed to `never`.
        QTest::newRow("post-turn never") << QString("in_review") << false << true << 150000;
        QTest::newRow("post-turn never done") << QString("done") << false << true << 150000;
    }

    void aReviewerOnlyCompactsItsCurrentUnfinishedTask() {
        QFETCH(QString, state);
        QFETCH(bool, switchBeforeDue);
        QFETCH(bool, postTurn);
        QFETCH(int, limit);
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
        if (QByteArray(QTest::currentDataTag()).contains("never"))
            document.insert("context_reset", "never");
        document.remove("reviewer_compact_tokens");
        if (limit >= 0)
            document.insert("reviewer_compact_tokens", limit);
        document.insert("contexts",
                        QJsonObject{{reviewer, QJsonObject{{"task", "T-1"}, {"thread", thread}}}});
        QVERIFY(run.fixture.journal->saveTeam(teamId, revision, document, ids));
        run.fixture.restart();
        run.fixture.host->setClockForTest([&run] { return base.addSecs(run.minutes * 60); });
        auto* coordinator = run.fixture.host->findChild<teams::TeamCoordinator*>();
        QVERIFY(coordinator);
        // What the usage card reads agrees with what the daemon does below.
        for (const auto& value :
             coordinator->directoryJson(*coordinator->team(teamId)).value("members").toArray())
            if (value.toObject().value("session_id") == reviewer)
                QCOMPARE(value.toObject().value("unfinished_review_task").toString(),
                         state == "done" ? QString{} : QStringLiteral("T-1"));
        const auto switchTask = [coordinator, reviewer, thread] {
            coordinator->noteContextReset(reviewer, {.next = {.task = "T-2", .thread = thread}});
        };
        if (postTurn && switchBeforeDue) {
            connect(run.fixture.host.get(), &SessionHost::eventReady, this,
                    [reviewer, switchTask](const QJsonObject& event) {
                        if (event.value("session_id") == reviewer &&
                            event.value("event_type") == "turn.completed")
                            switchTask();
                    });
        }
        QVERIFY(
            turn(run, "claude", postTurn ? "post-turn 250000 normal" : "big-context", reviewer));
        if (!postTurn && switchBeforeDue)
            switchTask();
        const QString source = postTurn ? "post_turn" : "idle";
        if (!postTurn)
            run.restUntil(54);
        const bool within = postTurn && (limit == 0 || limit > 250000);
        if (state != "done" && !switchBeforeDue && !within) {
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(reviewer, source), 1, 5000);
        } else {
            QTest::qWait(50);
            for (const auto& payload : run.fixture.payloads(reviewer, "user.message"))
                QVERIFY(payload.value("compaction") != source);
        }
    }
};

QTEST_GUILESS_MAIN(IdleCompactionTest)
#include "IdleCompactionTest.moc"
