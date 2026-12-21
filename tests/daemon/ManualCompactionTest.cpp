// ADR 2026-12-21-manual-compaction: the user's /compact through the daemon, with the scripted
// fake providers and a fake clock. No real provider is started.
#include "AgentTestFixture.h"
#include "FakeAntigravity.h"
#include "FakeCopilot.h"
#include "providers/AntigravityAdapter.h"
#include "providers/CopilotAdapter.h"
#include "storage/LocalJournal.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QSignalSpy>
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

struct Run final {
    agent_test::Fixture fixture;
    qint64 minutes{0};

    bool open() {
        if (!fixture.open())
            return false;
        useClock();
        return true;
    }
    void useClock() {
        fixture.host->setClockForTest([this] { return base.addSecs(minutes * 60); });
    }
    StoredSession stored(const QString& session) const {
        return storedSession(*fixture.journal, session).value_or(StoredSession{});
    }
    bool ready(const QString& session) const { return stored(session).state == "ready"; }
    QList<QJsonObject> compactions(const QString& session, const QString& source) const {
        QList<QJsonObject> found;
        for (const auto& payload : fixture.payloads(session, "turn.completed"))
            if (payload.value("compaction").toString() == source)
                found.append(payload);
        return found;
    }
    QJsonObject compact(const QString& session, const QJsonObject& payload = {},
                        const QString& client = "desktop-test") {
        return fixture.host->handleCommand(
            agent_test::request("session.compact", payload, session, 1), client);
    }
    QString refusal(const QString& session, const QJsonObject& payload = {}) {
        const QJsonObject result = compact(session, payload);
        // Every refusal says why.
        return result.value("ok").toBool() || result.value("error_message").toString().isEmpty()
                   ? QStringLiteral("accepted or unexplained: ") + agent_test::text(result)
                   : result.value("error_code").toString();
    }
    // As Local IPC asks: a team leader's request may wait for its checkout before the answer.
    QJsonObject deferred(const QString& type, const QJsonObject& payload, const QString& session) {
        const auto answers = std::make_shared<QList<QJsonObject>>();
        fixture.host->handleCommandDeferred(
            agent_test::request(type, payload, session, 1), "desktop-test",
            [answers](const QJsonObject& result) { answers->append(result); });
        if (!QTest::qWaitFor([&] { return !answers->isEmpty(); }, 10000))
            return {{"error_code", "no answer"}};
        return answers->first();
    }
    // The leader of a new team, resting after its first turn. In a Git repository it works in
    // the team's own checkout, which every request prepares first.
    QString teamLeader(const QString& provider, const bool inGit) {
        const QString path = inGit ? repository() : fixture.directory.path();
        if (inGit && !seedRepository(path))
            return {};
        const auto created = fixture.host->handleCommand(
            agent_test::request(
                "team.create",
                {{"repository", path},
                 {"name", "Manual compact"},
                 {"goal", "Exercise the leader's compaction"},
                 {"integration_branch", "integration"},
                 {"execution_policy", "full"},
                 {"risk_acknowledged", true},
                 {"plan",
                  QJsonObject{{"leader", QJsonObject{{"provider", provider}}},
                              {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                              {"reviewer", QJsonObject{{"provider", provider}}}}}}),
            "desktop-test");
        for (const auto& value : created.value("team").toObject().value("members").toArray()) {
            const auto member = value.toObject();
            const QString leader = member.value("session_id").toString();
            if (member.value("role") == "leader" &&
                QTest::qWaitFor(
                    [&] { return fixture.count(leader, "turn.completed") >= 1 && ready(leader); },
                    10000))
                return leader;
        }
        return {};
    }
    QString repository(const QString& name = QStringLiteral("repository")) const {
        return QDir(QFileInfo(fixture.directory.path()).canonicalFilePath()).filePath(name);
    }
    // A team moves only to a repository with a remote named origin.
    static bool seedRepository(const QString& path) {
        const auto git = [&path](const QStringList& arguments) {
            return QProcess::execute("git", QStringList{"-C", path} + arguments) == 0;
        };
        const QString origin = path + ".git";
        return QDir().mkpath(path) && git({"init", "-q", "-b", "integration"}) &&
               git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                    "commit.gpgsign=false", "commit", "-q", "--allow-empty", "-m", "start"}) &&
               git({"clone", "-q", "--bare", path, origin}) &&
               git({"remote", "add", "origin", origin}) &&
               git({"push", "-q", "-u", "origin", "integration"});
    }
    bool turn(const QString& provider, const QString& prompt, QString& session) {
        const int before = session.isEmpty() ? 0 : fixture.count(session, "turn.completed");
        const QString started = fixture.start(provider, prompt, session);
        if (started.isEmpty())
            return false;
        session = started;
        return QTest::qWaitFor(
            [&] { return fixture.count(session, "turn.completed") > before && ready(session); },
            5000);
    }
    void restUntil(const qint64 at) {
        minutes = at;
        fixture.host->runDueIdleCompactions();
    }
    QString logPath(const QString& provider) const {
        return provider == "codex" ? fixture.codexLog : fixture.claudeLog;
    }
    int sent(const QString& provider) const {
        int total = 0;
        for (const QByteArray& line : agent_test::logText(logPath(provider)).split('\n'))
            total += line.startsWith("compact:");
        return total;
    }
    // The fake's next compactions behave as `behavior` says: noop, hold or fail.
    bool compactionsWill(const QString& provider, const QString& behavior) const {
        QFile file(logPath(provider) + "." + behavior + "-compact");
        return file.open(QIODevice::WriteOnly);
    }
    bool awaitingReply(const QString& session) {
        const auto listed =
            fixture.host->handleCommand(agent_test::request("session.list"), "desktop-test");
        for (const auto& value : listed.value("sessions").toArray())
            if (value.toObject().value("session_id") == session)
                return value.toObject().value("awaiting_reply").toBool();
        return false;
    }
};

// One ACP provider behind the host, with the commands its fake publishes.
struct AcpRun final {
    QTemporaryDir directory{QDir::tempPath() + "/kp-m-XXXXXX"};
    QString provider;
    QString log;
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<CodexAdapter> codex;
    std::unique_ptr<AcpAdapter> adapter;
    std::unique_ptr<SessionHost> host;
    QString session;

    ~AcpRun() {
        if (adapter)
            adapter->stop();
        host.reset();
    }
    bool open(const QString& name, const QString& mode) {
        provider = name;
        log = directory.filePath("acp.log");
        const QString path = directory.filePath(fixtureName(name));
        if (!(name == "copilot" ? writeFakeCopilot(path, log, mode)
                                : writeFakeAntigravity(path, log, mode)))
            return false;
        journal = std::make_unique<LocalJournal>(directory.filePath("journal.sqlite3"));
        codex = std::make_unique<CodexAdapter>(directory.filePath("missing-codex"));
        if (name == "copilot")
            adapter = std::make_unique<CopilotAdapter>(path);
        else
            adapter = std::make_unique<AntigravityAdapter>(path);
        adapter->setCompactCommandWait(400);
        host = std::make_unique<SessionHost>(journal.get(), codex.get(),
                                             QList<ProviderAdapter*>{adapter.get()});
        return journal->isOpen();
    }
    // With the agent tools every turn has its own process.
    void giveEachTurnItsOwnProcess() {
        host->setAgentEndpoint(directory.filePath("daemon.sock"), "/opt/faifoengine");
    }
    int reopened() const {
        int total = 0;
        for (const auto& line : agent_test::logText(log).split('\n'))
            total += QJsonDocument::fromJson(line).object().value("method") == "session/load";
        return total;
    }
    QList<QJsonObject> payloads(const QString& type) const {
        QList<QJsonObject> found;
        for (const auto& value : journal->eventsAfter(session, 1, 0))
            if (value.toObject().value("event_type") == type)
                found.append(value.toObject().value("payload").toObject());
        return found;
    }
    bool ready() const {
        const auto stored = storedSession(*journal, session);
        return stored && stored->state == "ready";
    }
    QJsonObject start(const QString& prompt) {
        return host->handleCommand(
            agent_test::request("session.start_turn",
                                {{"worktree_path", directory.path()},
                                 {"prompt", prompt},
                                 {"options", QJsonObject{{"provider", provider},
                                                         {"permission", "workspace-write"}}}},
                                session, session.isEmpty() ? -1 : 1),
            "desktop-test");
    }
    bool turn(const QString& prompt) {
        const auto before = session.isEmpty() ? 0 : payloads("turn.completed").size();
        const auto result = start(prompt);
        if (!result.value("ok").toBool())
            return false;
        session = result.value("session_id").toString();
        return QTest::qWaitFor(
            [&] { return payloads("turn.completed").size() > before && ready(); }, 8000);
    }
    QJsonObject compact() {
        return host->handleCommand(agent_test::request("session.compact", {}, session, 1),
                                   "desktop-test");
    }
    // Every prompt the agent received, as its content blocks.
    QList<QJsonArray> prompts() const {
        QList<QJsonArray> found;
        for (const auto& line : agent_test::logText(log).split('\n')) {
            const auto message = QJsonDocument::fromJson(line).object();
            if (message.value("method") == "session/prompt")
                found.append(message.value("params").toObject().value("prompt").toArray());
        }
        return found;
    }
    int compactPrompts() const {
        int total = 0;
        for (const auto& prompt : prompts())
            total += prompt.last().toObject().value("text") == "/compact";
        return total;
    }
    bool offered() {
        const auto listed =
            host->handleCommand(agent_test::request("session.list"), "desktop-test");
        return listed.value("sessions")
            .toArray()
            .first()
            .toObject()
            .value("compact_supported")
            .toBool();
    }
};

void bothProviders() {
    QTest::addColumn<QString>("provider");
    QTest::newRow("codex") << QString("codex");
    QTest::newRow("claude") << QString("claude");
}

} // namespace

class ManualCompactionTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void compactsTheSameHistory_data() { bothProviders(); }
    void compactsTheSameHistory() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "first", session));
        const auto before = run.stored(session);
        const auto result =
            run.compact(session, {{"expected_context_revision", before.contextRevision},
                                  {"provider", provider}});
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        const auto end = run.compactions(session, "manual").first();
        QCOMPARE(end.value("status"), QJsonValue("completed"));
        QCOMPARE(end.value("compacted"), QJsonValue(true));
        QCOMPARE(run.fixture.payloads(session, "user.message").last().value("compaction"),
                 QJsonValue("manual"));
        const auto after = run.stored(session);
        QCOMPARE(after.threadId, before.threadId);
        QCOMPARE(after.generation, before.generation);
        QCOMPARE(after.adapter, before.adapter);
        QCOMPARE(after.contextRevision, before.contextRevision);
        QCOMPARE(run.sent(provider), 1);

        QVERIFY(run.turn(provider, "second", session));
        QCOMPARE(run.stored(session).threadId, before.threadId);
        QVERIFY(!run.fixture.payloads(session, "turn.completed").last().contains("compaction"));
    }

    // A retried request is the same compaction, not another one.
    void aRepeatedRequestCompactsOnce() {
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn("codex", "first", session));
        const auto request = agent_test::request("session.compact", {}, session, 1);
        QVERIFY(run.fixture.host->handleCommand(request, "desktop-test").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QVERIFY(run.fixture.host->handleCommand(request, "desktop-test").value("ok").toBool());
        QTest::qWait(100);
        QCOMPARE(run.sent("codex"), 1);
    }

    // Only a native marker proves a compaction. Without it the idle one stays due as it was.
    void onlyAConfirmedCompactionReplacesTheIdleOne_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("noop");
        QTest::newRow("codex confirmed") << QString("codex") << false;
        QTest::newRow("codex no-op") << QString("codex") << true;
        QTest::newRow("claude confirmed") << QString("claude") << false;
        QTest::newRow("claude no-op") << QString("claude") << true;
    }
    void onlyAConfirmedCompactionReplacesTheIdleOne() {
        QFETCH(QString, provider);
        QFETCH(bool, noop);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "big-context", session));
        if (noop)
            QVERIFY(run.compactionsWill(provider, "noop"));
        run.minutes = 10;
        QVERIFY(run.compact(session).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        const auto end = run.compactions(session, "manual").first();
        QCOMPARE(end.value("status"), QJsonValue("completed"));
        QCOMPARE(end.value("compacted"), QJsonValue(!noop));
        run.restUntil(provider == "codex" ? 27 : 54);
        QTest::qWait(100);
        // The fake's report after /compact is 20,000 tokens, below the idle threshold.
        QCOMPARE(run.compactions(session, "idle").size(), 0);
        QVERIFY(run.turn(provider, "big-context", session));
        run.restUntil(run.minutes + (provider == "codex" ? 27 : 54));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "idle").size(), 1, 5000);
    }

    void aFailedCompactionLeavesTheSessionReady_data() { bothProviders(); }
    void aFailedCompactionLeavesTheSessionReady() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "first", session));
        const QString thread = run.stored(session).threadId;
        QVERIFY(run.compactionsWill(provider, "fail"));
        (void)run.compact(session);
        QTRY_COMPARE_WITH_TIMEOUT(run.fixture.count(session, "runtime.error"), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QCOMPARE(run.fixture.payloads(session, "runtime.error").first().value("compaction"),
                 QJsonValue("manual"));
        QVERIFY(run.turn(provider, "second", session));
        QCOMPARE(run.stored(session).threadId, thread);
    }

    void aStoppedCompactionLeavesTheSessionReady_data() { bothProviders(); }
    void aStoppedCompactionLeavesTheSessionReady() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "first", session));
        const QString thread = run.stored(session).threadId;
        QVERIFY(run.compactionsWill(provider, "hold"));
        QVERIFY(run.compact(session).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.sent(provider), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(run.stored(session).state, QString("running"), 5000);
        // One at a time, for the user and for the idle timer.
        QCOMPARE(run.refusal(session), QString("session_busy"));
        QVERIFY(run.fixture.host
                    ->handleCommand(agent_test::request("session.interrupt", {}, session, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        const auto end = run.compactions(session, "manual").first();
        QCOMPARE(end.value("status"), QJsonValue("interrupted"));
        QCOMPARE(end.value("compacted"), QJsonValue(false));
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QVERIFY(run.turn(provider, "second", session));
        QCOMPARE(run.stored(session).threadId, thread);
    }

    // After an engine restart Codex reopens the thread before the command can be written. What
    // happens to the conversation meanwhile decides whether it is still written.
    void aChangeWhileTheCompactionIsPrepared_data() {
        QTest::addColumn<QString>("change");
        QTest::newRow("stopped") << QString("stop");
        QTest::newRow("other provider asked for") << QString("provider");
        QTest::newRow("deleted") << QString("delete");
    }
    void aChangeWhileTheCompactionIsPrepared() {
        QFETCH(QString, change);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn("codex", "first", session));
        const auto before = run.stored(session);
        run.fixture.codex->stop();
        run.fixture.restart();
        run.useClock();
        QVERIFY(run.compact(session).value("ok").toBool());
        QCOMPARE(run.sent("codex"), 0);
        const auto command = [&](const QString& type, const QJsonObject& payload = {}) {
            return run.fixture.host->handleCommand(agent_test::request(type, payload, session, 1),
                                                   "desktop-test");
        };
        if (change == "provider") {
            const auto refused = command(
                "session.start_turn",
                {{"prompt", "move"},
                 {"options", QJsonObject{{"provider", "claude"}, {"permission", "read-only"}}}});
            QVERIFY2(!refused.value("ok").toBool(), qPrintable(agent_test::text(refused)));
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
            QCOMPARE(run.sent("codex"), 1);
            QCOMPARE(run.stored(session).adapter, before.adapter);
            QCOMPARE(run.stored(session).threadId, before.threadId);
            QVERIFY(!agent_test::logText(run.fixture.claudeLog).contains("turn:"));
            return;
        }
        if (change == "delete") {
            // A conversation is deleted only once its turn has ended, a compaction included.
            QCOMPARE(command("session.delete").value("error_code"), QJsonValue("session_busy"));
            QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
            QCOMPARE(run.sent("codex"), 1);
            QCOMPARE(run.stored(session).threadId, before.threadId);
            const auto deleted = command("session.delete");
            QVERIFY2(deleted.value("ok").toBool(), qPrintable(agent_test::text(deleted)));
            return;
        }
        QVERIFY(command("session.interrupt").value("ok").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QCOMPARE(run.compactions(session, "manual").size(), 1);
        QCOMPARE(run.compactions(session, "manual").first().value("status"),
                 QJsonValue("interrupted"));
        QCOMPARE(run.fixture.count(session, "runtime.error"), 0);
        QVERIFY(run.turn("codex", "second", session));
        QCOMPARE(run.sent("codex"), 0);
        QCOMPARE(run.stored(session).threadId, before.threadId);
    }

    void refusesWithAReason() {
        Run run;
        QVERIFY(run.open());
        QString claude;
        QVERIFY(run.turn("claude", "first", claude));
        QCOMPARE(run.refusal(claude, {{"provider", "codex"}}), QString("provider_changed"));
        QCOMPARE(run.refusal(claude, {{"expected_context_revision", 7}}), QString("stale_context"));

        QString cursor;
        QVERIFY(run.turn("cursor", "first", cursor));
        QCOMPARE(run.refusal(cursor), QString("compact_unsupported"));
        QVERIFY(!agent_test::logText(run.fixture.cursorLog).contains("/compact"));

        QString background;
        QVERIFY(run.turn("claude", "background", background));
        QCOMPARE(run.refusal(background), QString("background_work"));

        const QString busy = run.fixture.start("codex", "hang");
        QVERIFY(!busy.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(run.stored(busy).state, QString("running"), 5000);
        QCOMPARE(run.refusal(busy), QString("session_busy"));

        // The relay's path is not part of this change.
        QCOMPARE(run.compact(claude, {}, "cloud-control-v2").value("error_code"),
                 QJsonValue("unknown_operation"));
        QCOMPARE(run.sent("claude"), 0);
        QCOMPARE(run.sent("codex"), 0);
    }

    // Content in the request is refused, not dropped: no turn starts and nothing is sent.
    void aRequestWithContentIsRefused_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QJsonObject>("content");
        const QJsonArray input{QJsonObject{{"type", "text"}, {"text", "keep the plan"}}};
        for (const QString provider : {"codex", "claude"}) {
            const auto row = [&provider](const char* name, const QJsonObject& content) {
                QTest::newRow(qPrintable(provider + " " + name)) << provider << content;
            };
            row("prompt", {{"prompt", "keep the plan"}});
            row("input", {{"input", input}});
            row("attachments", {{"attachment_ids", QJsonArray{"file-1"}}});
            row("beside valid fields",
                {{"provider", provider}, {"expected_context_revision", 1}, {"prompt", "more"}});
        }
    }
    void aRequestWithContentIsRefused() {
        QFETCH(QString, provider);
        QFETCH(QJsonObject, content);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "first", session));
        const auto before = run.stored(session);
        QCOMPARE(run.refusal(session, content), QString("invalid_payload"));
        QTest::qWait(50);
        QCOMPARE(run.sent(provider), 0);
        QCOMPARE(run.stored(session).lastCursor, before.lastCursor);
        QVERIFY(run.ready(session));
        // The same conversation still compacts when only the command is asked for.
        QVERIFY(run.compact(session).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
    }

    void aConversationWithoutHistoryHasNothingToCompact() {
        Run run;
        QVERIFY(run.open());
        const QString session = run.fixture.start("claude", "fail-start");
        QVERIFY(!session.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(run.fixture.count(session, "runtime.error") > 0, 5000);
        QVERIFY(run.stored(session).threadId.isEmpty());
        QCOMPARE(run.refusal(session), QString("nothing_to_compact"));
        QCOMPARE(run.sent("claude"), 0);
    }

    // The question the agent left still waits for the user after the compaction.
    void aCompactionAnswersNoQuestion() {
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn("claude", "ask-approval", session));
        QVERIFY(run.awaitingReply(session));
        QVERIFY(run.compact(session).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        QVERIFY(!run.compactions(session, "manual").first().contains("awaiting_reply"));
        QVERIFY(run.awaitingReply(session));
        run.fixture.restart();
        QVERIFY(run.awaitingReply(session));

        // And one that waits for nothing does not start to.
        QVERIFY(run.turn("claude", "plain answer", session));
        QVERIFY(!run.awaitingReply(session));
        QVERIFY(run.compact(session).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 2, 5000);
        QVERIFY(!run.awaitingReply(session));
    }

    // The user asks just before the idle timer fires: the timer finds it running and leaves.
    void aManualCompactionJustBeforeTheIdleOneRunsAlone_data() { bothProviders(); }
    void aManualCompactionJustBeforeTheIdleOneRunsAlone() {
        QFETCH(QString, provider);
        Run run;
        QVERIFY(run.open());
        QString session;
        QVERIFY(run.turn(provider, "big-context", session));
        const int due = provider == "codex" ? 27 : 54;
        run.minutes = due;
        QVERIFY(run.compact(session).value("ok").toBool());
        run.restUntil(due);
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(session, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(session), 5000);
        run.restUntil(due);
        run.restUntil(due * 3);
        QTest::qWait(50);
        QCOMPARE(run.sent(provider), 1);
        QCOMPARE(run.compactions(session, "idle").size(), 0);
    }

    // A leader in a Git repository compacts once its checkout is ready, also when preparing it
    // moves the leader to the team's new repository. No post-turn compaction stands in for it.
    void aLeaderInAGitCheckoutCompacts_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("moved");
        for (const QString provider : {"codex", "claude"}) {
            QTest::newRow(qPrintable(provider)) << provider << false;
            QTest::newRow(qPrintable(provider + " while its checkout moves")) << provider << true;
        }
    }
    void aLeaderInAGitCheckoutCompacts() {
        QFETCH(QString, provider);
        QFETCH(bool, moved);
        Run run;
        QVERIFY(run.open());
        const QString leader = run.teamLeader(provider, true);
        QVERIFY(!leader.isEmpty());
        const auto before = run.stored(leader);
        QVERIFY(before.worktreePath != run.repository());
        const int sent = run.sent(provider);
        const qint64 revision = before.contextRevision;

        // The client may not name a checkout either: the preparation does not let it through.
        const auto refused = run.deferred(
            "session.compact",
            {{"expected_context_revision", revision}, {"worktree_path", before.worktreePath}},
            leader);
        QCOMPARE(refused.value("error_code"), QJsonValue("invalid_payload"));
        QCOMPARE(run.sent(provider), sent);

        if (moved) {
            const QString next = run.repository("next");
            QVERIFY(Run::seedRepository(next));
            const auto changed = run.fixture.agents(leader, "agents.team_repository_set",
                                                    {{"repository", next},
                                                     {"integration_branch", "integration"},
                                                     {"reason", "The work moved here."}});
            QVERIFY2(changed.value("ok").toBool(), qPrintable(agent_test::text(changed)));
            // The move is still being prepared: the request names the context before it.
            QCOMPARE(run.stored(leader).contextRevision, revision);
        }
        const auto result =
            run.deferred("session.compact",
                         {{"expected_context_revision", revision}, {"provider", provider}}, leader);
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        const auto end = run.compactions(leader, "manual").first();
        QCOMPARE(end.value("status"), QJsonValue("completed"));
        QCOMPARE(end.value("compacted"), QJsonValue(true));
        QTest::qWait(50);
        QCOMPARE(run.compactions(leader, "manual").size(), 1);
        QCOMPARE(run.compactions(leader, "post_turn").size(), 0);
        QCOMPARE(run.sent(provider), sent + 1);
        const auto after = run.stored(leader);
        QCOMPARE(after.threadId, before.threadId);
        QCOMPARE(after.worktreePath != before.worktreePath, moved);
        QCOMPARE(after.contextRevision, moved ? revision + 1 : revision);
    }

    // The user asks as a leader's large turn ends, where the post-turn compaction starts. The
    // user's request is the one that runs, also when both wait for the leader's checkout.
    void aManualRequestAtTheEndOfALeaderTurnCompactsOnce_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("inGit");
        for (const QString provider : {"codex", "claude"}) {
            QTest::newRow(qPrintable(provider)) << provider << false;
            QTest::newRow(qPrintable(provider + " in a git checkout")) << provider << true;
        }
    }
    void aManualRequestAtTheEndOfALeaderTurnCompactsOnce() {
        QFETCH(QString, provider);
        QFETCH(bool, inGit);
        Run run;
        QVERIFY(run.open());
        const QString leader = run.teamLeader(provider, inGit);
        QVERIFY(!leader.isEmpty());
        const int before = run.sent(provider);
        const int turns = run.fixture.count(leader, "turn.completed");
        const qint64 revision = run.stored(leader).contextRevision;
        const auto ask = [&](const QString& prompt) {
            return run.deferred("session.start_turn",
                                {{"prompt", prompt}, {"expected_context_revision", revision}},
                                leader);
        };
        bool asked = false;
        QList<QJsonObject> answers;
        connect(run.fixture.host.get(), &SessionHost::eventReady, this,
                [&](const QJsonObject& event) {
                    if (asked || event.value("session_id") != leader ||
                        event.value("event_type") != "turn.completed")
                        return;
                    asked = true;
                    run.fixture.host->handleCommandDeferred(
                        agent_test::request("session.compact",
                                            {{"expected_context_revision", revision}}, leader, 1),
                        "desktop-test",
                        [&answers](const QJsonObject& result) { answers.append(result); });
                });
        const auto started = ask("post-turn 250000 normal");
        QVERIFY2(started.value("ok").toBool(), qPrintable(agent_test::text(started)));
        QTRY_COMPARE_WITH_TIMEOUT(answers.size(), 1, 10000);
        QVERIFY2(answers.first().value("ok").toBool(),
                 qPrintable(agent_test::text(answers.first())));
        QTRY_COMPARE_WITH_TIMEOUT(run.compactions(leader, "manual").size(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(leader), 5000);
        run.restUntil(provider == "codex" ? 27 : 54);
        QTest::qWait(50);
        QCOMPARE(answers.size(), 1);
        QCOMPARE(run.compactions(leader, "manual").size(), 1);
        QCOMPARE(run.compactions(leader, "post_turn").size(), 0);
        QCOMPARE(run.compactions(leader, "idle").size(), 0);
        QCOMPARE(run.sent(provider), before + 1);
        const auto next = ask("next");
        QVERIFY2(next.value("ok").toBool(), qPrintable(agent_test::text(next)));
        QTRY_COMPARE_WITH_TIMEOUT(run.fixture.count(leader, "turn.completed"), turns + 3, 5000);
    }

    void anAdvertisedAcpCommandIsSentAsOneTextBlock_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("ownProcess");
        for (const QString provider : {"copilot", "antigravity"}) {
            QTest::newRow(qPrintable(provider)) << provider << false;
            QTest::newRow(qPrintable(provider + " own process")) << provider << true;
        }
    }
    void anAdvertisedAcpCommandIsSentAsOneTextBlock() {
        QFETCH(QString, provider);
        QFETCH(bool, ownProcess);
        AcpRun run;
        QVERIFY(run.open(provider, "commands"));
        if (ownProcess)
            run.giveEachTurnItsOwnProcess();
        QSignalSpy notices(run.host.get(), &SessionHost::noticeReady);
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(notices.cbegin(), notices.cend(),
                        [](const QVariantList& notice) {
                            return notice.at(0) == "session.compact_support" &&
                                   notice.at(1).toJsonObject().value("supported").toBool();
                        }),
            5000);
        const auto before = storedSession(*run.journal, run.session);
        const auto result = run.compact();
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        QTRY_COMPARE_WITH_TIMEOUT(run.payloads("turn.completed").size(), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(), 5000);
        // Nothing but the command, or the agent would read a prompt.
        QCOMPARE(run.prompts().last(),
                 (QJsonArray{QJsonObject{{"type", "text"}, {"text", "/compact"}}}));
        // Every turn loads the conversation's ACP session, in its own process or the shared one.
        QCOMPARE(run.reopened(), 1);
        QCOMPARE(run.adapter->ownsIsolatedSession(run.session), ownProcess);
        const auto end = run.payloads("turn.completed").last();
        QCOMPARE(end.value("status"), QJsonValue("completed"));
        QCOMPARE(end.value("compaction"), QJsonValue("manual"));
        // The command ran; no native marker says that it compacted.
        QCOMPARE(end.value("compacted"), QJsonValue(false));
        QCOMPARE(storedSession(*run.journal, run.session)->threadId, before->threadId);
        QVERIFY(run.turn("second"));
        QCOMPARE(run.compactPrompts(), 1);
    }

    void anAcpCommandThatIsNotOfferedIsRefused_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("mode");
        for (const QString provider : {"copilot", "antigravity"})
            for (const QString mode : {"", "commands-other", "commands-withdrawn"})
                QTest::newRow(qPrintable(provider + " " + mode)) << provider << mode;
    }
    void anAcpCommandThatIsNotOfferedIsRefused() {
        QFETCH(QString, provider);
        QFETCH(QString, mode);
        AcpRun run;
        QVERIFY(run.open(provider, mode));
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(!run.offered(), 5000);
        const auto result = run.compact();
        QCOMPARE(result.value("error_code"), QJsonValue("compact_unsupported"));
        QVERIFY(!result.value("error_message").toString().isEmpty());
        QTest::qWait(50);
        QCOMPARE(run.compactPrompts(), 0);
        QVERIFY(run.turn("second"));
    }

    // The conversation offered the command, and its reopened session does not.
    void aReopenedAcpSessionWithoutTheCommandIsSentNothing_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("stop");
        for (const QString provider : {"copilot", "antigravity"}) {
            QTest::newRow(qPrintable(provider + " not offered")) << provider << false;
            QTest::newRow(qPrintable(provider + " stopped while waiting")) << provider << true;
        }
    }
    void aReopenedAcpSessionWithoutTheCommandIsSentNothing() {
        QFETCH(QString, provider);
        QFETCH(bool, stop);
        AcpRun run;
        QVERIFY(run.open(provider, "commands-new-only"));
        run.giveEachTurnItsOwnProcess();
        run.adapter->setCompactCommandWait(stop ? 60000 : 300);
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered(), 5000);
        const auto result = run.compact();
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        if (stop) {
            QTRY_COMPARE_WITH_TIMEOUT(run.reopened(), 1, 5000);
            QTest::qWait(300); // the reopened session is bound and waits for its commands
            QVERIFY(!run.ready());
            QVERIFY(
                run.host
                    ->handleCommand(agent_test::request("session.interrupt", {}, run.session, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        }
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(), 5000);
        const auto ends = run.payloads(stop ? "turn.completed" : "runtime.error");
        QCOMPARE(ends.size(), stop ? 2 : 1);
        QCOMPARE(ends.last().value("compaction"), QJsonValue("manual"));
        if (stop)
            QCOMPARE(ends.last().value("status"), QJsonValue("interrupted"));
        else
            QVERIFY(ends.last().value("message").toString().contains("does not offer /compact"));
        QCOMPARE(run.compactPrompts(), 0);
        QVERIFY(run.turn("second"));
    }

    // The process that offered the command is gone, and the one after it never got the session.
    void aFailedReloadWithdrawsTheCommand_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("firstInSharedProcess");
        QTest::addColumn<bool>("compaction");
        for (const QString provider : {"copilot", "antigravity"}) {
            QTest::newRow(qPrintable(provider + " prompt")) << provider << false << false;
            QTest::newRow(qPrintable(provider + " compaction")) << provider << false << true;
            QTest::newRow(qPrintable(provider + " after the shared process"))
                << provider << true << false;
        }
    }
    void aFailedReloadWithdrawsTheCommand() {
        QFETCH(QString, provider);
        QFETCH(bool, firstInSharedProcess);
        QFETCH(bool, compaction);
        AcpRun run;
        QVERIFY(run.open(provider, "commands-load-fail"));
        if (!firstInSharedProcess)
            run.giveEachTurnItsOwnProcess();
        QSignalSpy notices(run.host.get(), &SessionHost::noticeReady);
        // What a client that only follows the notices shows.
        const auto announced = [&notices] {
            bool supported = false;
            for (const auto& notice : notices)
                if (notice.at(0) == "session.compact_support")
                    supported = notice.at(1).toJsonObject().value("supported").toBool();
            return supported;
        };
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered() && announced(), 5000);
        run.giveEachTurnItsOwnProcess();
        const auto result = compaction ? run.compact() : run.start("second");
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        QTRY_COMPARE_WITH_TIMEOUT(run.payloads("runtime.error").size(), 1, 5000);
        // Only a failed compaction leaves the conversation as if it had not run.
        QTRY_COMPARE_WITH_TIMEOUT(storedSession(*run.journal, run.session)->state,
                                  QString(compaction ? "ready" : "failed"), 5000);
        QCOMPARE(run.reopened(), 1);
        QVERIFY(!run.offered());
        QVERIFY(!announced());
        QCOMPARE(run.compact().value("error_code"), QJsonValue("compact_unsupported"));
        QCOMPARE(run.compactPrompts(), 0);
        // A turn that loads the session again brings the command back.
        QVERIFY(run.turn("third"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered() && announced(), 5000);
    }

    // What an ended process offered says nothing about the next one.
    void aStoppedAcpAgentOffersNothing() {
        AcpRun run;
        QVERIFY(run.open("copilot", "commands"));
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered(), 5000);
        run.adapter->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!run.offered(), 5000);
        QCOMPARE(run.compact().value("error_code"), QJsonValue("compact_unsupported"));
        QCOMPARE(run.compactPrompts(), 0);
    }

    void anAcpCompactionThatFailsOrStopsLeavesTheSessionReady_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("mode");
        for (const QString provider : {"copilot", "antigravity"})
            for (const QString mode : {"commands-fail", "commands-hold"})
                QTest::newRow(qPrintable(provider + " " + mode)) << provider << mode;
    }
    void anAcpCompactionThatFailsOrStopsLeavesTheSessionReady() {
        QFETCH(QString, provider);
        QFETCH(QString, mode);
        AcpRun run;
        QVERIFY(run.open(provider, mode));
        QVERIFY(run.turn("first"));
        QTRY_VERIFY_WITH_TIMEOUT(run.offered(), 5000);
        QVERIFY(run.compact().value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(run.compactPrompts(), 1, 5000);
        if (mode == "commands-hold")
            QVERIFY(
                run.host
                    ->handleCommand(agent_test::request("session.interrupt", {}, run.session, 1),
                                    "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_VERIFY_WITH_TIMEOUT(run.ready(), 5000);
        const auto ends =
            run.payloads(mode == "commands-hold" ? "turn.completed" : "runtime.error");
        QVERIFY(!ends.isEmpty());
        QCOMPARE(ends.last().value("compaction"), QJsonValue("manual"));
        QVERIFY(run.turn("second"));
    }
};

QTEST_GUILESS_MAIN(ManualCompactionTest)
#include "ManualCompactionTest.moc"
