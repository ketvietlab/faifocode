#include "runtime/AwaitingReply.h"
#include "agents/AgentBroker.h"
#include "agents/AgentMcpServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include "AgentTestFixture.h"
#include "LocalOwnerRequest.h"

#include <QJsonArray>
#include <QProcess>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode::daemon;
using namespace agent_test;

namespace {

bool awaiting(Fixture& fixture, const QString& id) {
    const QJsonObject listed = fixture.host->handleCommand(request("session.list"), "desktop-test");
    for (const QJsonValue& value : listed.value("sessions").toArray())
        if (value.toObject().value("session_id").toString() == id)
            return value.toObject().value("awaiting_reply").toBool();
    return false;
}

// session.open_question/1: what the list says this conversation asks.
QJsonObject openQuestion(Fixture& fixture, const QString& id) {
    const QJsonObject listed = fixture.host->handleCommand(request("session.list"), "desktop-test");
    for (const QJsonValue& value : listed.value("sessions").toArray())
        if (value.toObject().value("session_id").toString() == id)
            return value.toObject().value("open_question").toObject();
    return {};
}

// The keys the contract fixture gives a row of this kind.
QStringList fixtureKeys(const QString& row) {
    QFile file(QFINDTESTDATA("../fixtures/attention-open-question-v1.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (const QJsonValue& value :
         QJsonDocument::fromJson(file.readAll()).object().value("sessions").toArray())
        if (value.toObject().value("session_id").toString() == row)
            return value.toObject().value("open_question").toObject().keys();
    return {};
}

bool sql(Fixture& fixture, const QString& statement) {
    const QString name = QStringLiteral("decision-test-mutation");
    bool success = false;
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        database.setDatabaseName(fixture.directory.filePath("journal.sqlite3"));
        success = database.open() && QSqlQuery(database).exec(statement);
    }
    QSqlDatabase::removeDatabase(name);
    return success;
}

} // namespace

// #125 "Waiting for you": fake providers only, no provider quota.
class AwaitingReplyTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void theHeuristicReadsOnlyTheLastParagraph_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("asks");
        QTest::newRow("question") << "Done.\n\nShould I push and open the PR?" << true;
        QTest::newRow("bold question") << "Done.\n\n**Which option do you want?**" << true;
        QTest::newRow("full-width") << "完了。\n\nどちらにしますか？" << true;
        QTest::newRow("summary") << "Merged #483. All tests pass." << false;
        QTest::newRow("earlier question")
            << "Why did it fail? A stale cache.\n\nFixed it." << false;
        QTest::newRow("table last") << "Shall I?\n\n| Task | Status |\n|---|---|" << false;
        QTest::newRow("code last") << "Run this:\n\n```\nfoo?\n```" << false;
        QTest::newRow("empty") << "" << false;
    }
    void theHeuristicReadsOnlyTheLastParagraph() {
        QFETCH(QString, answer);
        QFETCH(bool, asks);
        QCOMPARE(answerAsksTheUser(answer), asks);
    }

    void aQuestionEndsAsWaitingUntilTheUserActs() {
        Fixture fixture;
        QVERIFY(fixture.open());
        // A plain summary asks nothing.
        const QString id = fixture.start("claude", "hello");
        QVERIFY(!id.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        QVERIFY(!fixture.payloads(id, "turn.completed").first().contains("awaiting_reply"));
        QVERIFY(!awaiting(fixture, id));

        // The heuristic: the answer's last paragraph asks the user.
        QVERIFY(!fixture.start("claude", "ask-approval", id).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
        QVERIFY(fixture.payloads(id, "turn.completed").last().value("awaiting_reply").toBool());
        QVERIFY(awaiting(fixture, id));
        QCOMPARE(openQuestion(fixture, id).keys(), fixtureKeys("question-only-in-the-answer"));
        // Persisted across a restart.
        fixture.restart();
        QVERIFY(awaiting(fixture, id));
        QCOMPARE(openQuestion(fixture, id).keys(), fixtureKeys("question-only-in-the-answer"));

        // Mark as done clears it, and it stays cleared.
        const QJsonObject done =
            fixture.host->handleCommand(request("session.mark_done", {}, id, 1), "desktop-test");
        QVERIFY2(done.value("ok").toBool(), qPrintable(text(done)));
        QVERIFY(!awaiting(fixture, id));
        QVERIFY(openQuestion(fixture, id).isEmpty());
        // Other clients hear of a question without a request too.
        QCOMPARE(fixture.count(id, "decision.dismissed"), 1);
        fixture.restart();
        QVERIFY(!awaiting(fixture, id));

        // Writing again clears it as soon as the message is accepted.
        QVERIFY(!fixture.start("claude", "ask-approval", id).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 3, 5000);
        QVERIFY(awaiting(fixture, id));
        QVERIFY(!fixture.start("claude", "hang", id).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!awaiting(fixture, id), 5000);
    }

    void theExplicitSignalMarksAPlainAnswer() {
        Fixture fixture;
        QVERIFY(fixture.open());
        // The turn waits on a permission, so the agent can call the tool before it ends.
        const QString id = fixture.start("claude", "needs-approval");
        QVERIFY(!id.isEmpty());
        const auto pending = [&] {
            return fixture.host
                ->handleCommand(request("session.pending_approvals", {}, id, 1), "desktop-test")
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        QVERIFY(!fixture.agents(id, "agents.request_user_decision", {}).value("ok").toBool());
        const QJsonObject asked =
            fixture.agents(id, "agents.request_user_decision", {{"summary", "Approve the logo"}});
        QVERIFY2(asked.value("ok").toBool(), qPrintable(text(asked)));
        const QJsonObject resolved = fixture.host->handleCommand(
            request("approval.resolve",
                    {{"approval_id", pending().first().toObject().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", "accept"}}}},
                    id, 1),
            "desktop-test");
        QVERIFY2(resolved.value("ok").toBool(), qPrintable(text(resolved)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        // "finished" asks nothing; the signal alone makes the turn wait.
        QVERIFY(fixture.payloads(id, "turn.completed").first().value("awaiting_reply").toBool());
        QVERIFY(awaiting(fixture, id));
        QCOMPARE(fixture.payloads(id, "turn.completed").first().value("question_summary"),
                 QJsonValue("Approve the logo"));
        QCOMPARE(openQuestion(fixture, id).value("summary"), QJsonValue("Approve the logo"));
        QCOMPARE(openQuestion(fixture, id).keys(), fixtureKeys("summary-only"));
        // The signal belongs to that turn only.
        QVERIFY(!fixture.start("claude", "hello", id).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
        QVERIFY(!awaiting(fixture, id));
        QVERIFY(openQuestion(fixture, id).isEmpty());
        // Outside a turn there is nothing to mark.
        QVERIFY(!fixture.agents(id, "agents.request_user_decision", {{"summary", "Pick"}})
                     .value("ok")
                     .toBool());
    }

    void theToolIsListedAndRouted() {
        QStringList operations;
        const agent_mcp::DaemonCall daemon = [&](const QString& operation, const QJsonObject&) {
            operations.append(operation);
            return QJsonObject{{"ok", true}};
        };
        const QJsonArray tools =
            agent_mcp::handleMessage({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
                                     daemon)
                .value("result")
                .toObject()
                .value("tools")
                .toArray();
        bool listed = false;
        for (const QJsonValue& value : tools)
            listed = listed || value.toObject().value("name") == "request_user_decision";
        QVERIFY(listed);
        const QJsonObject answer = agent_mcp::handleMessage(
            {{"jsonrpc", "2.0"},
             {"id", 2},
             {"method", "tools/call"},
             {"params", QJsonObject{{"name", "request_user_decision"},
                                    {"arguments", QJsonObject{{"summary", "Approve"}}}}}},
            daemon);
        QVERIFY(!answer.value("result").toObject().value("isError").toBool());
        // Listing reads the Engine handshake (ADR 0143) and asks who the agent is, for the team
        // tools (ADR 0112); the call is routed.
        QCOMPARE(operations,
                 (QStringList{"daemon.hello", "agents.whoami", "agents.request_user_decision"}));
        QVERIFY(AgentBroker::isOperation("agents.request_user_decision"));
    }

    void stoppedProviderPreparationDoesNotConsumeTheNextMessage_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<bool>("isolated");
        QTest::newRow("codex-isolated") << "codex" << true;
        QTest::newRow("codex-shared") << "codex" << false;
        QTest::newRow("acp-isolated") << "cursor" << true;
        QTest::newRow("acp-shared") << "cursor" << false;
    }

    void stoppedProviderPreparationDoesNotConsumeTheNextMessage() {
        QFETCH(QString, provider);
        QFETCH(bool, isolated);
        Fixture fixture;
        QVERIFY(fixture.open(isolated));
        const bool codex = provider == "codex";
        const auto log = codex ? fixture.codexLog : fixture.cursorLog;
        const auto executable =
            fixture.directory.filePath(fixtureName(codex ? "fake-codex" : "fake-cursor"));
        QFile script(scriptSourcePath(executable));
        QVERIFY(script.open(QIODevice::ReadOnly));
        auto source = script.readAll();
        script.close();
        const QByteArray setup =
            codex ? "    elif method == 'thread/resume':" : "    elif method == 'session/load':";
        QVERIFY(source.contains(setup));
        source.replace(setup, setup +
                                  "\n"
                                  "        if os.path.exists(log_path + '.hold') and not "
                                  "os.path.exists(log_path + '.held'):\n"
                                  "            open(log_path + '.held', 'w').close()\n"
                                  "            log('setup-held')\n"
                                  "            while not os.path.exists(log_path + '.release'):\n"
                                  "                threading.Event().wait(0.02)");
        const QByteArray promptLine = codex ? "        text = message['params']['input'][0]['text']"
                                            : "        prompt = '\\n'.join(parts)";
        QVERIFY(source.contains(promptLine));
        source.replace(promptLine, promptLine + "\n        log('fixture-prompt:' + " +
                                       QByteArray(codex ? "text" : "prompt") + ".split('\\n')[0])");
        if (!codex) {
            // The isolated provider receives the host's initial conversation context
            // as another text block. Only the fixture prompt selects this permission case.
            const QByteArray condition = "elif prompt in ('needs-approval'";
            QVERIFY(source.contains(condition));
            source.replace(condition, "elif prompt.split('\\n')[0] in ('needs-approval'");
        }
        QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(script.write(source), source.size());
        script.close();
        const QString id = fixture.start(provider, codex ? "approve" : "needs-approval");
        QVERIFY(!id.isEmpty());
        const auto pending = [&] {
            return fixture.host
                ->handleCommand(request("session.pending_approvals", {}, id, 1), "desktop-test")
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 10000);
        const QString stoppedReply = "This stopped choice must not reach the provider.";
        const auto receipt = fixture.agents(
            id, "agents.request_user_decision",
            {{"summary", "Proceed with the fixture?"},
             {"choices",
              QJsonArray{
                  QJsonObject{{"id", "yes"}, {"label", "Proceed"}, {"reply", stoppedReply}},
                  QJsonObject{{"id", "no"}, {"label", "Decline"}, {"reply", "Do not proceed."}}}}});
        QVERIFY2(receipt.value("accepted").toBool(), qPrintable(text(receipt)));
        const auto resolved = fixture.host->handleCommand(
            request("approval.resolve",
                    {{"approval_id", pending().first().toObject().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", "accept"}}}},
                    id, 1),
            "desktop-test");
        QVERIFY2(resolved.value("ok").toBool(), qPrintable(text(resolved)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        if (codex && !isolated)
            fixture.restart(); // Make the shared adapter go through thread/resume.
        const auto mark = [&](const QString& suffix) {
            QFile file(log + suffix);
            return file.open(QIODevice::WriteOnly);
        };
        QVERIFY(mark(".hold"));
        const auto choice = request("session.decision.answer",
                                    {{"request_id", receipt.value("request_id")},
                                     {"revision", receipt.value("revision")},
                                     {"turn_sequence", 1},
                                     {"expected_context_revision", 1},
                                     {"choice_id", "yes"}},
                                    id, 1);
        QVERIFY(localOwnerRequest(fixture.host.get(), choice).value("accepted").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(logText(log).contains("setup-held"), 10000);
        const auto stopped =
            localOwnerRequest(fixture.host.get(), request("session.interrupt", {}, id, 1));
        QVERIFY(stopped.value("accepted").toBool());
        QCOMPARE(fixture.count(id, "turn.completed"), 2);
        QCOMPARE(fixture.count(id, "user.message"), 2);
        const QString replacement = "A fresh replacement after Stop.";
        const auto followUp = request("session.start_turn", {{"prompt", replacement}}, id, 1);
        const auto send = [&] { return fixture.host->handleCommand(followUp, "desktop-test"); };
        const auto next = send();
        if (!codex && !isolated) {
            QCOMPARE(next.value("error_code").toString(), "provider_preparation_pending");
            QCOMPARE(fixture.count(id, "user.message"), 2);
        } else {
            QVERIFY2(next.value("accepted").toBool(), qPrintable(text(next)));
        }
        // A shared provider delivers the old setup reply only now. A dedicated
        // provider was retired and its replacement doesn't inherit the hold.
        QVERIFY(mark(".release"));
        if (!codex && !isolated)
            QTRY_VERIFY_WITH_TIMEOUT(send().value("accepted").toBool(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 3, 10000);
        QCOMPARE(fixture.count(id, "user.message"), 3);
        QCOMPARE(fixture.count(id, "runtime.error"), 0);
        QCOMPARE(logText(log).count(("fixture-prompt:" + replacement).toUtf8()), 1);
        QVERIFY(!logText(log).contains(("fixture-prompt:" + stoppedReply).toUtf8()));
        QVERIFY(localOwnerRequest(fixture.host.get(), choice).value("duplicate").toBool());
    }

    void structuredChoicesAreValidatedAndScopedToTheCompletedTurn_data() {
        QTest::addColumn<QString>("flow");
        QTest::newRow("approval-with-retry") << "allow";
        QTest::newRow("decline") << "decline";
        QTest::newRow("composer") << "custom";
        QTest::newRow("mark-done") << "dismiss";
        QTest::newRow("summary-only-supersedes") << "summary";
        QTest::newRow("no-checkout-fallback") << "missing";
        QTest::newRow("no-repository-fallback") << "replaced";
        QTest::newRow("restart-before-dispatch") << "recover";
        QTest::newRow("restart-with-replaced-checkout-before-dispatch") << "recover-replaced";
        QTest::newRow("restart-during-claude-initialize") << "queued";
        QTest::newRow("stop-during-claude-initialize-then-restart") << "stop-queued";
        QTest::newRow("stop-during-claude-initialize-without-restart") << "stop-live";
        QTest::newRow("restart-after-dispatch") << "claimed";
    }

    void structuredChoicesAreValidatedAndScopedToTheCompletedTurn() {
        QFETCH(QString, flow);
        Fixture fixture;
        QVERIFY(fixture.open());
        QVERIFY(QDir(fixture.directory.path()).mkdir("checkout"));
        const QString path = fixture.directory.filePath("checkout");
        const QString id = fixture.start("claude", "needs-approval", {}, path);
        QVERIFY(!id.isEmpty());
        const auto pending = [&] {
            return fixture.host
                ->handleCommand(request("session.pending_approvals", {}, id, 1), "desktop-test")
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const auto record = [&](const QJsonObject& payload) {
            return fixture.agents(id, "agents.request_user_decision", payload);
        };
        constexpr auto summary = "Merge #41 and #42 into integration?";
        const QJsonObject allow{{"id", "allow"},
                                {"label", "Allow both merges"},
                                {"reply", flow == "claimed"
                                              ? "please hang after this fixture"
                                              : "Merge #41 and #42 into integration."},
                                {"recommended", true}};
        const QJsonObject decline{
            {"id", "decline"}, {"label", "Decline"}, {"reply", "Do not merge #41 or #42."}};
        // One choice may be recommended, as a boolean; the card shows it as the main button.
        auto alsoRecommended = decline;
        alsoRecommended.insert("recommended", true);
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonArray{allow, alsoRecommended}}})
                     .value("ok")
                     .toBool());
        auto notBoolean = decline;
        notBoolean.insert("recommended", "yes");
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonArray{allow, notBoolean}}})
                     .value("ok")
                     .toBool());
        QVERIFY(!record({{"summary", 42}}).value("ok").toBool());
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonObject{}}}).value("ok").toBool());
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonArray{allow, allow}}})
                     .value("ok")
                     .toBool());
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonArray{allow, 5}}})
                     .value("ok")
                     .toBool());
        auto bad = decline;
        bad.insert("label", QString(81, 'x'));
        QVERIFY(!record({{"summary", summary}, {"choices", QJsonArray{allow, bad}}})
                     .value("ok")
                     .toBool());
        QVERIFY(!record({{"summary", summary}, {"session_id", "other"}}).value("ok").toBool());
        const QJsonArray choices{allow, decline};
        const QJsonObject submitted{{"summary", summary}, {"choices", choices}};
        const QJsonObject receipt = record(submitted);
        QVERIFY2(receipt.value("ok").toBool(), qPrintable(text(receipt)));
        QVERIFY(!receipt.value("request_id").toString().isEmpty());
        QCOMPARE(record(submitted), receipt); // Lost MCP response can be retried.
        if (flow == "summary")
            QVERIFY(record({{"summary", "Different question without choices?"}})["ok"].toBool());
        const QJsonObject resolved = fixture.host->handleCommand(
            request("approval.resolve",
                    {{"approval_id", pending().first().toObject().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", "accept"}}}},
                    id, 1),
            "desktop-test");
        QVERIFY2(resolved.value("ok").toBool(), qPrintable(text(resolved)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        const auto decision =
            fixture.payloads(id, "turn.completed").first().value("decision_request").toObject();
        if (flow == "summary") {
            QVERIFY(awaiting(fixture, id));
            QVERIFY(decision.isEmpty());
            QCOMPARE(openQuestion(fixture, id).value("summary"),
                     QJsonValue("Different question without choices?"));
            QVERIFY(!openQuestion(fixture, id).contains("choices"));
            QVERIFY(!openQuestion(fixture, id).contains("request_id"));
            const auto staleChoice = localOwnerRequest(
                fixture.host.get(), request("session.decision.answer",
                                            {{"request_id", receipt.value("request_id")},
                                             {"revision", receipt.value("revision")},
                                             {"turn_sequence", 1},
                                             {"expected_context_revision", 1},
                                             {"choice_id", "allow"}},
                                            id, 1));
            QCOMPARE(staleChoice.value("error_code").toString(), "stale_decision");
            QCOMPARE(fixture.count(id, "user.message"), 1);
            return;
        }
        QCOMPARE(decision.value("session_id").toString(), id);
        QCOMPARE(decision.value("session_generation").toInteger(), 1);
        QCOMPARE(decision.value("turn_sequence").toInteger(), 1);
        QCOMPARE(decision.value("request_id"), receipt.value("request_id"));
        QCOMPARE(decision.value("choices").toArray(), choices);

        fixture.restart();
        const QJsonObject listed = openQuestion(fixture, id);
        QCOMPARE(listed.keys(), fixtureKeys("with-choices"));
        QCOMPARE(listed.value("summary"), QJsonValue(summary));
        QCOMPARE(listed.value("choices").toArray(), choices);
        QCOMPARE(listed.value("request_id"), decision.value("request_id"));
        QCOMPARE(listed.value("revision"), decision.value("revision"));
        QCOMPARE(listed.value("turn_sequence"), decision.value("turn_sequence"));
        QCOMPARE(listed.value("expected_context_revision"), decision.value("context_revision"));
        // A question asked for another checkout keeps its words to itself.
        const auto context = [&](const char* change) {
            return sql(fixture, QStringLiteral("UPDATE sessions SET context_revision = "
                                               "context_revision %1 WHERE id = '%2'")
                                    .arg(change, id));
        };
        QVERIFY(context("+ 1"));
        fixture.restart();
        QVERIFY(!openQuestion(fixture, id).contains("summary"));
        QVERIFY(!openQuestion(fixture, id).contains("request_id"));
        // An ordinary card's reply would run in that other checkout: it is not taken.
        QCOMPARE(localOwnerRequest(
                     fixture.host.get(),
                     request("session.decision.answer",
                             {{"request_id", decision.value("request_id")},
                              {"revision", decision.value("revision")},
                              {"turn_sequence", 1},
                              {"expected_context_revision", decision.value("context_revision")},
                              {"choice_id", "allow"}},
                             id, 1))
                     .value("error_code")
                     .toString(),
                 QStringLiteral("stale_decision"));
        QVERIFY(context("- 1"));
        fixture.restart();
        const QString operation = "session.decision.answer";
        const QJsonObject identity{
            {"request_id", decision.value("request_id")},
            {"revision", decision.value("revision")},
            {"turn_sequence", decision.value("turn_sequence")},
            {"expected_context_revision", decision.value("context_revision")},
            {"choice_id", flow == "decline" ? "decline" : "allow"}};
        const auto answer = [&](const QString& client) {
            return fixture.host->handleCommand(request(operation, identity, id, 1), client);
        };
        const auto answerIpc = [&] {
            return localOwnerRequest(fixture.host.get(), request(operation, identity, id, 1));
        };
        const auto window = [&] {
            return fixture.host->handleCommand(request("session.transcript_window", {}, id, 1),
                                               "desktop-test");
        };
        QCOMPARE(window().value("active_decision_request_id"), receipt.value("request_id"));
        QCOMPARE(answer("cloud-control-v2").value("error_code").toString(), "forbidden");
        QVERIFY(!fixture.agents(id, operation, identity).value("ok").toBool());
        QCOMPARE(fixture.host->handleCommand(request(operation, identity, id, 2), "desktop-test")
                     .value("error_code")
                     .toString(),
                 "stale_generation");
        auto stale = identity;
        stale.insert("revision", 2);
        QCOMPARE(fixture.host->handleCommand(request(operation, stale, id, 1), "desktop-test")
                     .value("error_code")
                     .toString(),
                 "stale_decision");
        QCOMPARE(fixture.count(id, "user.message"), 1);

        if (flow == "missing" || flow == "replaced") {
            if (flow == "missing")
                QVERIFY(QDir().rmdir(path));
            else {
                const auto original = fixture.directory.filePath("original-repository");
                QCOMPARE(QProcess::execute("git", {"init", "-q", original}), 0);
                QVERIFY(fixture.journal->rememberWorktreeRepository(
                    QFileInfo(path).canonicalFilePath(), QFileInfo(original).canonicalFilePath()));
                QCOMPARE(QProcess::execute("git", {"init", "-q", path}), 0);
            }
            QCOMPARE(answerIpc().value("error_code").toString(), "stale_decision");
            QCOMPARE(fixture.count(id, "user.message"), 1);
            return;
        }
        if (flow == "recover" || flow == "recover-replaced") {
            connect(fixture.host.get(), &SessionHost::eventReady, this,
                    [&](const QJsonObject& event) {
                        if (event.value("event_type") == "user.message" &&
                            event.value("payload").toObject().contains("decision_reply"))
                            fixture.host
                                .reset(); // Acceptance committed, provider dispatch has not run.
                    });
            // Not over IPC: a server must not outlive the host it serves.
            (void)answer("desktop-test");
            QVERIFY(!fixture.host);
            const auto first = QStringLiteral("turn:") + id + ':' + allow.value("reply").toString();
            QVERIFY(!logText(fixture.claudeLog).contains(first.toUtf8()));
            QTRY_COMPARE(fixture.count(id, "user.message"), 2);
            const auto stored = fixture.journal->sessions().first();
            const auto launch = fixture.journal->pendingDecisionLaunch(stored);
            const auto sourceCursor = launch.value("source_turn_cursor").toInteger();
            QVERIFY(sourceCursor > 0);
            if (flow == "recover-replaced") {
                // Windows does not move a folder that is still in use, which the checkout can
                // be for a moment after the daemon is dropped.
                const auto parked = fixture.directory.filePath("parked");
                QTRY_VERIFY(QFileInfo::exists(parked) || QDir().rename(path, parked));
                QVERIFY(QDir().mkpath(path));
            }
            fixture.restart();
            QVERIFY(answerIpc().value("duplicate").toBool());
            if (flow == "recover-replaced") {
                QTRY_VERIFY(fixture.count(id, "runtime.error") > 0);
                QCOMPARE(logText(fixture.claudeLog).count(first.toUtf8()), 0);
                return;
            }
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
            QCOMPARE(
                fixture.payloads(id, "turn.started").last().value("source_turn_cursor").toInteger(),
                sourceCursor);
            QCOMPARE(logText(fixture.claudeLog).count(first.toUtf8()), 1);
            QCOMPARE(fixture.count(id, "user.message"), 2);
            return;
        }
        if (flow == "queued" || flow == "stop-queued" || flow == "stop-live") {
            fixture.claude->stop(); // The next turn must wait for a fresh initialization.
            const auto executable = fixture.directory.filePath(fixtureName("fake-claude"));
            QFile script(scriptSourcePath(executable));
            QVERIFY(script.open(QIODevice::ReadOnly));
            const auto original = script.readAll();
            script.close();
            auto delayed = original;
            delayed.replace("    if method == 'initialize':",
                            "    if method == 'initialize':\n"
                            "        import os\n"
                            "        log('initialize-held')\n"
                            "        while not os.path.exists(log_path + '.release'):\n"
                            "            threading.Event().wait(0.02)");
            const auto write = [&](const QByteArray& text) {
                if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    return false;
                const bool ok = script.write(text) == text.size();
                script.close();
                return ok;
            };
            QVERIFY(write(delayed));
            QVERIFY(answerIpc().value("ok").toBool());
            QTRY_VERIFY(logText(fixture.claudeLog).contains("initialize-held"));
            const auto reply = QStringLiteral("turn:") + id + ':' + allow.value("reply").toString();
            QVERIFY(!logText(fixture.claudeLog).contains(reply.toUtf8()));
            const auto stored = fixture.journal->sessions().first();
            QVERIFY(!fixture.journal->pendingDecisionLaunch(stored).isEmpty());
            if (flow == "stop-queued" || flow == "stop-live") {
                const auto stop = [&] {
                    return localOwnerRequest(fixture.host.get(),
                                             request("session.interrupt", {}, id, 1));
                };
                QVERIFY(sql(fixture,
                            "CREATE TRIGGER reject_stop BEFORE DELETE ON decision_launches "
                            "BEGIN SELECT RAISE(ABORT, 'test fault'); END"));
                QCOMPARE(stop().value("error_code").toString(), "journal_error");
                QVERIFY(!fixture.journal->pendingDecisionLaunch(stored).isEmpty());
                QVERIFY(sql(fixture, "DROP TRIGGER reject_stop"));
                QVERIFY(stop().value("accepted").toBool());
                QCOMPARE(stop().value("error_code").toString(), "turn_not_running");
                QVERIFY(fixture.journal->pendingDecisionLaunch(stored).isEmpty());
                QCOMPARE(fixture.count(id, "turn.completed"), 2);
                const auto end = fixture.payloads(id, "turn.completed").last();
                QCOMPARE(end.value("status").toString(), "interrupted");
                QCOMPARE(end.value("reason").toString(), "user");
            }
            if (flow == "stop-live") {
                QVERIFY(answerIpc().value("duplicate").toBool());
                const QString followUp = "An unrelated follow-up.";
                const auto errors = fixture.count(id, "runtime.error");
                QCOMPARE(fixture.start("claude", followUp, id, path), id);
                QCOMPARE(fixture.count(id, "user.message"), 3);
                QCOMPARE(fixture.count(id, "turn.completed"), 2);
                QFile release(fixture.claudeLog + ".release");
                QVERIFY(release.open(QIODevice::WriteOnly));
                release.close();
                QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 3, 5000);
                QCOMPARE(fixture.count(id, "runtime.error"), errors);
                QCOMPARE(logText(fixture.claudeLog).count(reply.toUtf8()), 0);
                const auto sent = QStringLiteral("turn:") + id + ':' + followUp;
                QCOMPARE(logText(fixture.claudeLog).count(sent.toUtf8()), 1);
                return;
            }
            fixture.host.reset();
            fixture.claude.reset(); // Drop the in-memory queue without invoking callbacks.
            QVERIFY(write(original));
            fixture.claude = std::make_unique<ClaudeAdapter>(executable);
            fixture.restart();
            QVERIFY(answerIpc().value("duplicate").toBool());
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
            QCOMPARE(fixture.count(id, "user.message"), 2);
            if (flow == "stop-queued") {
                QCOMPARE(fixture.payloads(id, "turn.completed").last().value("status").toString(),
                         "interrupted");
                QCOMPARE(fixture.start("claude", "An unrelated follow-up.", id, path), id);
                QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 3, 5000);
                QCOMPARE(logText(fixture.claudeLog).count(reply.toUtf8()), 0);
            } else {
                QCOMPARE(logText(fixture.claudeLog).count(reply.toUtf8()), 1);
            }
            return;
        }
        if (flow == "claimed") {
            QVERIFY(answerIpc().value("ok").toBool());
            const auto first = QStringLiteral("turn:") + id + ':' + allow.value("reply").toString();
            QTRY_VERIFY(logText(fixture.claudeLog).contains(first.toUtf8()));
            fixture.claude->stop();
            fixture.restart();
            QVERIFY(answerIpc().value("duplicate").toBool());
            QCOMPARE(logText(fixture.claudeLog).count(first.toUtf8()), 1);
            QCOMPARE(fixture.count(id, "user.message"), 2);
            return;
        }
        if (flow == "dismiss") {
            QVERIFY(
                fixture.host->handleCommand(request("session.mark_done", {}, id, 1), "desktop-test")
                    .value("ok")
                    .toBool());
            fixture.restart();
            QVERIFY(!window().contains("active_decision_request_id"));
            QCOMPARE(answer("desktop-test").value("error_code").toString(), "stale_decision");
            QCOMPARE(fixture.count(id, "user.message"), 1);
            QCOMPARE(fixture.count(id, "decision.dismissed"), 1);
            QVERIFY(openQuestion(fixture, id).isEmpty());
            return;
        }
        if (flow == "custom") {
            const auto message = QStringLiteral("Merge #41 only. Keep #42 open.");
            QVERIFY(!fixture.start("claude", message, id, path).isEmpty());
            QCOMPARE(answer("second-window").value("error_code").toString(), "stale_decision");
            QVERIFY(openQuestion(fixture, id).value("request_id") != decision.value("request_id"));
            QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
            QCOMPARE(fixture.count(id, "user.message"), 2);
            const auto prompt = fixture.payloads(id, "user.message").last();
            QCOMPARE(prompt.value("text").toString(), message);
            QVERIFY(!prompt.contains("decision_reply"));
            return;
        }
        if (flow == "allow") {
            QVERIFY(sql(fixture, "CREATE TRIGGER reject_decision BEFORE INSERT ON events WHEN "
                                 "NEW.event_type = 'user.message' BEGIN "
                                 "SELECT RAISE(ABORT, 'test fault'); END"));
            QCOMPARE(answer("desktop-test").value("error_code").toString(), "journal_error");
            QCOMPARE(fixture.count(id, "user.message"), 1);
            QCOMPARE(window().value("active_decision_request_id"), receipt.value("request_id"));
            QVERIFY(sql(fixture, "DROP TRIGGER reject_decision"));
        }
        const auto submittedReply = answerIpc();
        QVERIFY2(submittedReply.value("ok").toBool(), qPrintable(text(submittedReply)));
        QVERIFY(answer("second-window").value("duplicate").toBool());
        auto other = identity;
        other.insert("choice_id", flow == "allow" ? "decline" : "allow");
        QCOMPARE(fixture.host->handleCommand(request(operation, other, id, 1), "second-window")
                     .value("error_code")
                     .toString(),
                 "decision_already_answered");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
        fixture.restart();
        QVERIFY(answer("desktop-test").value("duplicate").toBool());
        QCOMPARE(fixture.count(id, "user.message"), 2);
        const auto prompt = fixture.payloads(id, "user.message").last();
        QCOMPARE(prompt.value("text"), (flow == "allow" ? allow : decline).value("reply"));
        QCOMPARE(prompt.value("decision_reply").toObject().value("source").toString(), "owner");
        QVERIFY(!window().contains("active_decision_request_id"));
    }

    void cloudClientWithVerifiedDeviceAnswersDecisionAndStaysScoped() {
        Fixture fixture;
        QVERIFY(fixture.open());
        QVERIFY(QDir(fixture.directory.path()).mkdir("checkout"));
        const QString path = fixture.directory.filePath("checkout");
        const QString id = fixture.start("claude", "needs-approval", {}, path);
        QVERIFY(!id.isEmpty());
        const auto pending = [&] {
            return fixture.host
                ->handleCommand(request("session.pending_approvals", {}, id, 1), "desktop-test")
                .value("pending_approvals")
                .toArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const QJsonObject allow{{"id", "allow"},
                                {"label", "Allow merge"},
                                {"reply", "Merge #41 into integration."},
                                {"recommended", true}};
        const QJsonObject decline{
            {"id", "decline"}, {"label", "Decline"}, {"reply", "Do not merge #41."}};
        const QJsonObject receipt = fixture.agents(
            id, "agents.request_user_decision",
            {{"summary", "Merge #41 into integration?"}, {"choices", QJsonArray{allow, decline}}});
        QVERIFY2(receipt.value("ok").toBool(), qPrintable(text(receipt)));
        QVERIFY(fixture.host
                    ->handleCommand(
                        request("approval.resolve",
                                {{"approval_id", pending().first().toObject().value("approval_id")},
                                 {"resolution", QJsonObject{{"decision", "accept"}}}},
                                id, 1),
                        "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 1, 5000);
        const auto decision =
            fixture.payloads(id, "turn.completed").first().value("decision_request").toObject();
        QCOMPARE(decision.value("request_id"), receipt.value("request_id"));

        const QString operation = QStringLiteral("session.decision.answer");
        const QJsonObject identity{
            {"request_id", decision.value("request_id")},
            {"revision", decision.value("revision")},
            {"turn_sequence", decision.value("turn_sequence")},
            {"expected_context_revision", decision.value("context_revision")},
            {"choice_id", "allow"}};
        const auto verifiedCloud = [&](const QJsonObject& payload, const QString& sessionId,
                                       const qint64 generation) -> QJsonObject {
            auto req = request(operation, payload, sessionId, generation);
            req.insert(QStringLiteral("_verified_sender_device_id"), QStringLiteral("phone-1"));
            QJsonObject reply;
            fixture.host->handleCommandDeferred(req, QStringLiteral("cloud-control-v2"),
                                                [&reply](const QJsonObject& r) { reply = r; });
            if (!QTest::qWaitFor([&reply] { return !reply.isEmpty(); }, 5000))
                return {};
            return reply;
        };

        // Direct cloud-control-v2 without verified sender remains forbidden.
        QCOMPARE(
            fixture.host->handleCommand(request(operation, identity, id, 1), "cloud-control-v2")
                .value("error_code")
                .toString(),
            QStringLiteral("forbidden"));

        // Wrong session, wrong generation, wrong request_id, bad payload, and unknown choice fail.
        QCOMPARE(verifiedCloud(identity, QStringLiteral("missing-session"), 1)
                     .value("error_code")
                     .toString(),
                 QStringLiteral("session_not_found"));
        QCOMPARE(verifiedCloud(identity, id, 2).value("error_code").toString(),
                 QStringLiteral("stale_generation"));
        auto wrongRequest = identity;
        wrongRequest.insert("request_id", QUuid::createUuid().toString(QUuid::WithoutBraces));
        QCOMPARE(verifiedCloud(wrongRequest, id, 1).value("error_code").toString(),
                 QStringLiteral("stale_decision"));
        auto badPayload = identity;
        badPayload.remove("choice_id");
        QCOMPARE(verifiedCloud(badPayload, id, 1).value("error_code").toString(),
                 QStringLiteral("invalid_payload"));
        auto badChoice = identity;
        badChoice.insert("choice_id", QStringLiteral("unknown"));
        QCOMPARE(verifiedCloud(badChoice, id, 1).value("error_code").toString(),
                 QStringLiteral("invalid_choice"));

        // Verified cloud client answers the decision and starts the valid turn idempotently.
        const QJsonObject accepted = verifiedCloud(identity, id, 1);
        QVERIFY2(accepted.value("ok").toBool(), qPrintable(text(accepted)));
        QVERIFY(accepted.value("accepted").toBool());
        QVERIFY(verifiedCloud(identity, id, 1).value("duplicate").toBool());
        auto conflicting = identity;
        conflicting.insert("choice_id", QStringLiteral("decline"));
        QCOMPARE(verifiedCloud(conflicting, id, 1).value("error_code").toString(),
                 QStringLiteral("decision_already_answered"));

        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 2, 5000);
        const auto prompt = fixture.payloads(id, "user.message").last();
        QCOMPARE(prompt.value("text"), allow.value("reply"));
        QCOMPARE(prompt.value("decision_reply").toObject().value("source").toString(), "owner");
        QVERIFY(verifiedCloud(identity, id, 1).value("duplicate").toBool());
        const auto window = fixture.host->handleCommand(
            request("session.transcript_window", {}, id, 1), "desktop-test");
        QVERIFY(!window.contains("active_decision_request_id"));

        // A dismissed decision cannot be answered by the cloud client afterwards.
        QVERIFY(!fixture.start("claude", "needs-approval", id, path).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(pending().size(), qsizetype(1), 5000);
        const QJsonObject secondReceipt = fixture.agents(
            id, "agents.request_user_decision",
            {{"summary", "Second question?"}, {"choices", QJsonArray{allow, decline}}});
        QVERIFY2(secondReceipt.value("ok").toBool(), qPrintable(text(secondReceipt)));
        QVERIFY(fixture.host
                    ->handleCommand(
                        request("approval.resolve",
                                {{"approval_id", pending().first().toObject().value("approval_id")},
                                 {"resolution", QJsonObject{{"decision", "accept"}}}},
                                id, 1),
                        "desktop-test")
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(id, "turn.completed"), 3, 5000);
        const auto secondDecision =
            fixture.payloads(id, "turn.completed").last().value("decision_request").toObject();
        QVERIFY(fixture.host->handleCommand(request("session.mark_done", {}, id, 1), "desktop-test")
                    .value("ok")
                    .toBool());
        QCOMPARE(fixture.count(id, "decision.dismissed"), 1);
        const QJsonObject secondIdentity{
            {"request_id", secondDecision.value("request_id")},
            {"revision", secondDecision.value("revision")},
            {"turn_sequence", secondDecision.value("turn_sequence")},
            {"expected_context_revision", secondDecision.value("context_revision")},
            {"choice_id", "allow"}};
        QCOMPARE(verifiedCloud(secondIdentity, id, 1).value("error_code").toString(),
                 QStringLiteral("stale_decision"));
    }
};

QTEST_GUILESS_MAIN(AwaitingReplyTest)
#include "AwaitingReplyTest.moc"
