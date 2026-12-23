#include "FakeClaude.h"
#include "FakeCodex.h"
#include "FakeCopilot.h"
#include "FakeCursor.h"
#include "TaskCommands.h"
#include "agents/AgentToolLaunch.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CopilotAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/ManagedTaskRuntime.h"
#include "runtime/SessionHost.h"
#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace faifocode::daemon {
namespace {
QJsonObject request(const QString& type, const QJsonObject& payload, const QString& owner = {}) {
    QJsonObject result{{"protocol_version", protocol::currentVersion},
                       {"message_id", QUuid::createUuid().toString()},
                       {"message_type", type},
                       {"sent_at", protocol::timestamp()},
                       {"payload", payload}};
    if (!owner.isEmpty()) {
        result.insert("session_id", owner);
        result.insert("session_generation", 1);
    }
    return result;
}
class Client final {
  public:
    QLocalSocket socket;
    void send(const QJsonObject& request) {
        socket.write(protocol::encodeFrame(request));
        socket.flush();
    }
    QJsonObject call(const QJsonObject& request) {
        send(request);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 6000) {
            buffer_.append(socket.readAll());
            while (buffer_.size() >= 4) {
                const auto length = (quint32(uchar(buffer_[0])) << 24) |
                                    (quint32(uchar(buffer_[1])) << 16) |
                                    (quint32(uchar(buffer_[2])) << 8) | quint32(uchar(buffer_[3]));
                if (buffer_.size() < length + 4)
                    break;
                const auto frame = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
                buffer_.remove(0, length + 4);
                if (frame.value("correlation_id") == request.value("message_id"))
                    return frame.value("payload").toObject();
            }
            QTest::qWait(10);
        }
        qWarning("No reply to %s after %lld ms, socket state %d",
                 qPrintable(request.value("message_type").toString()), timer.elapsed(),
                 int(socket.state()));
        return {};
    }

  private:
    QByteArray buffer_;
};
} // namespace

class ManagedTaskIpcTest final : public QObject {
    Q_OBJECT
  private slots:
    // A workflow run has no event stream to wake its monitor: a run that ended must be seen
    // within seconds, not after a pull request's longer wait.
    void workflowRunsAreReadMoreOftenThanPullRequests() {
        const qint64 run = ManagedTaskRuntime::gitHubPollingMs({{"run_id", "101"}, {"attempt", 2}});
        const qint64 pullRequest =
            ManagedTaskRuntime::gitHubPollingMs({{"pull_request", 4}, {"head_commit", "a"}});
        QVERIFY(run <= 10000);
        QCOMPARE(pullRequest, 30000);
    }

    void verifiedCleanupUsesAnIsolatedReadOnlyChild_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<int>("attempt");
        QTest::addColumn<QString>("model");
        QTest::newRow("codex") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("codex-fallback") << "codex" << 2 << "gpt-5.6-terra";
        QTest::newRow("codex-browser-launched") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("claude") << "claude" << 1 << "haiku";
        QTest::newRow("claude-fallback") << "claude" << 2 << "sonnet";
        QTest::newRow("cursor") << "cursor" << 1 << "auto";
        QTest::newRow("cursor-reject-mode") << "cursor" << 1 << "auto";
        QTest::newRow("capacity") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("owner-switched") << "codex" << 1 << "gpt-5.6-luna";
        QTest::newRow("copilot-no-read-only") << "copilot" << 1 << "";
        QTest::newRow("copilot-stale-owner") << "copilot" << 1 << "";
    }

    void verifiedCleanupUsesAnIsolatedReadOnlyChild() {
        QFETCH(QString, provider);
        QFETCH(int, attempt);
        QFETCH(QString, model);
        const auto scenario = QByteArray(QTest::currentDataTag());
        const bool rejectMode = scenario == "cursor-reject-mode";
        if (rejectMode)
            qputenv("FAIFOCODE_FAKE_CURSOR_REJECT_ASK", "1");
        qputenv("FAIFOCODE_FAKE_CODEX_CLEANUP_CATALOG", "1");
        qputenv("FAIFOCODE_FAKE_CLAUDE_CLEANUP_CATALOG", "1");
        const auto clearCatalog = qScopeGuard([] {
            qunsetenv("FAIFOCODE_FAKE_CODEX_CLEANUP_CATALOG");
            qunsetenv("FAIFOCODE_FAKE_CLAUDE_CLEANUP_CATALOG");
            qunsetenv("FAIFOCODE_FAKE_CURSOR_REJECT_ASK");
        });
        QTemporaryDir directory(QDir::tempPath() + "/kp-cleanup-XXXXXX");
        QVERIFY(directory.isValid());
        const QString executable = directory.filePath(fixtureName("fake-codex"));
        const QString logPath = directory.filePath("provider.log");
        const QString claudePath = directory.filePath(fixtureName("fake-claude"));
        const QString cursorPath = directory.filePath(fixtureName("fake-cursor"));
        QVERIFY(writeFakeCodex(executable, logPath));
        QVERIFY(writeFakeClaude(claudePath, logPath));
        QVERIFY(writeFakeCursor(cursorPath, logPath));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        StoredSession owner;
        owner.id = "owner";
        owner.generation = 1;
        owner.worktreePath = directory.path();
        owner.adapter = scenario == "owner-switched" ? QStringLiteral("claude") : provider;
        owner.state = "ready";
        owner.executionPolicy = "full";
        QVERIFY(journal.upsertSession(owner));
        if (scenario == "capacity") {
            auto filler = owner;
            filler.id = "filler";
            QVERIFY(journal.upsertSession(filler));
        }
        CodexAdapter adapter(executable);
        // Browser tools come from the launch arguments; only such a server can be disabled.
        const bool browserLaunched = scenario == "codex-browser-launched";
        adapter.setBrowserArgumentsProvider([browserLaunched] {
            return browserLaunched
                       ? QStringList{"-c", "mcp_servers.faifocode_browser.command=\"node\""}
                       : QStringList{};
        });
        ClaudeAdapter claude(claudePath);
        CursorAdapter cursor(cursorPath);
        const QString copilotPath = directory.filePath(fixtureName("fake-copilot"));
        const QString copilotLog = directory.filePath("copilot.log");
        QVERIFY(writeFakeCopilot(copilotPath, copilotLog));
        CopilotAdapter copilot(copilotPath);
        SessionHost host(&journal, &adapter, QList<ProviderAdapter*>{&claude, &cursor, &copilot});
        const auto cleanup = qScopeGuard([&] {
            adapter.stop();
            claude.stop();
            cursor.stop();
            copilot.stop();
        });
        auto ledger = journal.backgroundTasks();
        const bool staleOwner = scenario == "copilot-stale-owner";
        const QJsonObject context{
            {"owner", owner.id},    {"generation", owner.generation + (staleOwner ? 1 : 0)},
            {"provider", provider}, {"model", "unknown-model"},
            {"attempt", attempt},   {"path", "private-task-checkout"}};
        const QString key = QStringLiteral("verified-cleanup/1/T-1/test/1");
        QString result;
        QString detail;
        const auto observe = [&](const QString& state, const QString& reason) {
            result = state;
            detail = reason;
        };
        const auto jobs = [&] { return ledger.list({owner.id, 1, {}}).value("tasks").toArray(); };
        if (provider == "copilot") {
            host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
            QCOMPARE(result, QStringLiteral("unavailable"));
            QCOMPARE(detail, staleOwner
                                 ? QStringLiteral("The task's provider context is unavailable.")
                                 : QStringLiteral(
                                       "GitHub Copilot cannot enforce a read-only cleanup turn."));
            QVERIFY(jobs().isEmpty());
            QVERIFY(!QFile::exists(copilotLog));
            return;
        }
        if (scenario == "capacity") {
            // Fill the actual ledger queue with jobs that are independent of the cleanup owner.
            QString last;
            for (int index = 0; index < 100; ++index) {
                BackgroundTaskIntent filler{{"filler", 1, {}},
                                            QString::number(index),
                                            "process",
                                            "Queue fixture",
                                            QByteArray::number(index),
                                            60000,
                                            {}};
                const auto job = ledger.create(filler);
                QVERIFY(job.value("ok").toBool());
                last = job.value("task").toObject().value("task_id").toString();
            }
            for (int poll = 0; poll < 4; ++poll) {
                result.clear();
                host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
                QTRY_COMPARE(result, QStringLiteral("capacity"));
            }
            BackgroundTaskChange released;
            released.state = "failed";
            released.reason = "permission_denied";
            released.neverLaunched = true;
            QVERIFY(ledger.change(last, 1, released).value("ok").toBool());
        }
        host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
        QTRY_COMPARE(result, QStringLiteral("running"));
        QCOMPARE(jobs().size(), 1);
        const auto job = jobs().first().toObject();
        const auto execution = job.value("execution").toObject();
        QCOMPARE(execution.value("model").toString(), model);
        if (model == "gpt-5.6-luna")
            QCOMPARE(execution.value("effort"), QJsonValue("medium"));
        QCOMPARE(execution.value("origin_execution_policy"), QJsonValue("read-only"));
        const auto id = job.value("task_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(ledger.runtimeTask(id).value("ended_at").isDouble(), 8000);
        const auto terminal = ledger.runtimeTask(id);
        const auto child = terminal.value("execution_identity").toObject();
        const auto events = journal.eventsAfter(child.value("child_session_id").toString(),
                                                child.value("child_generation").toInteger(), 0, 30);
        QStringList errors;
        for (const auto& value : events) {
            const auto event = value.toObject();
            const auto body = event.value("payload").toObject();
            for (const auto key : {"message", "error"})
                if (body.value(key).isString())
                    errors.append(body.value(key).toString());
        }
        QVERIFY2(terminal.value("state") == (rejectMode ? "failed" : "completed"),
                 qPrintable(terminal.value("reason").toString() + ": " + errors.join(", ")));
        // The ended child's conversation leaves every list, failed or completed.
        const auto childId = child.value("child_session_id").toString();
        const auto archivedChild = [&] {
            for (const auto& stored : journal.sessions())
                if (stored.id == childId)
                    return !stored.archivedAt.isEmpty();
            return false;
        };
        QTRY_VERIFY(archivedChild());
        QVERIFY(!host.sessions_.value(childId).stored.archivedAt.isEmpty());
        // A child that ended before this version is archived when the daemon starts.
        QVERIFY(
            journal.setSessionArchived(childId, child.value("child_generation").toInteger(), {}));
        host.sessions_[childId].stored.archivedAt.clear();
        QCOMPARE(host.managedTasks_->archiveEndedCleanupChildren(), 1);
        QVERIFY(archivedChild());
        QCOMPARE(host.managedTasks_->archiveEndedCleanupChildren(), 0);
        for (const auto& stored : journal.sessions())
            if (stored.id == owner.id)
                QVERIFY(stored.archivedAt.isEmpty());
        host.managedTasks_->pollCleanupAgent(key, context, [] { return true; }, observe);
        QCOMPARE(result, rejectMode ? QStringLiteral("retry") : QStringLiteral("completed"));
        QCOMPARE(jobs().size(), 1);
        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto calls = log.readAll();
        if (rejectMode) {
            QVERIFY(calls.contains("set_mode:ask"));
            QVERIFY(!calls.contains("prompt:"));
        }
        if (provider == "codex") {
            QVERIFY(calls.contains("readOnly"));
            // Codex refuses `enabled` alone for a server nothing defined ("invalid transport").
            QVERIFY(!calls.contains("mcp_servers.faifocode_agents"));
            QVERIFY(!calls.contains("mcp_servers.faifocode_computer"));
            QCOMPARE(calls.contains("\"mcp_servers.faifocode_browser.enabled\": false"),
                     browserLaunched);
        }
        QVERIFY(!calls.contains("private-task-checkout"));
    }

    void mcpStartElectsOneDeliveryRoute_data() {
        QTest::addColumn<QString>("scenario");
        QTest::addColumn<QString>("policy");
        QTest::newRow("agent-success") << "success" << "resume";
        QTest::newRow("agent-failure") << "failure" << "resume";
        QTest::newRow("queued-resume") << "queued" << "resume";
        QTest::newRow("queued-notify") << "queued" << "notify";
        QTest::newRow("queued-resume-on-failure") << "queued" << "resume_on_failure";
        QTest::newRow("disconnect-and-retry") << "disconnect" << "resume";
        QTest::newRow("stop-fence") << "stop" << "resume";
        QTest::newRow("leader-interrupt-preserves-wake") << "leader-stop" << "resume";
// The fake gh of these rows is a /bin/sh script, which Windows cannot run.
#ifndef Q_OS_WIN
        QTest::newRow("github-rerun-inline") << "github-rerun" << "resume";
        QTest::newRow("github-pr-checks-inline") << "github-pr" << "resume";
        QTest::newRow("github-required-check-resume") << "github-resume" << "resume";
        QTest::newRow("github-required-check-notify") << "github-notify" << "notify";
        QTest::newRow("github-required-workflow") << "github-required-workflow" << "notify";
        QTest::newRow("github-required-workflow-pr") << "github-required-workflow-pr" << "notify";
        QTest::newRow("github-required-app-status") << "github-required-app-status" << "notify";
        QTest::newRow("github-required-app-latest-failure") << "github-app-failure" << "notify";
        QTest::newRow("github-required-same-name") << "github-required-same-name" << "notify";
        QTest::newRow("github-required-status-context-case") << "github-status-context-case"
                                                             << "notify";
        QTest::newRow("github-timeout") << "github-timeout" << "notify";
        QTest::newRow("github-stop") << "github-stop" << "notify";
        QTest::newRow("github-stop-between-reads") << "github-stop-between" << "notify";
        QTest::newRow("github-timeout-between-reads") << "github-timeout-between" << "notify";
        QTest::newRow("github-stream-unavailable") << "github-offline" << "resume_on_failure";
#endif
// Linux process jobs need a delegated cgroup, which the shared CI machines do not give.
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        QTest::newRow("process-success") << "process" << "resume";
        QTest::newRow("process-failure") << "process-failure" << "resume";
        QTest::newRow("process-outlives-grace") << "process-running" << "resume";
        QTest::newRow("claude-sidecar-exit-preserves-wake") << "process-claude-exit" << "resume";
#endif
    }

    void mcpStartElectsOneDeliveryRoute() {
        QFETCH(QString, scenario);
        QFETCH(QString, policy);
        QTemporaryDir directory(QDir::tempPath() + "/kp-grace-XXXXXX");
        QVERIFY(directory.isValid());
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const bool github = scenario.startsWith("github-");
        const bool requireWorkflowAssociation = scenario == "github-required-workflow-pr";
        const bool sameName = scenario == "github-required-same-name";
        const bool mixedStatusContext = scenario == "github-status-context-case";
        const bool appFailure = scenario == "github-app-failure";
        const bool requiredWorkflow =
            scenario == "github-required-workflow" || requireWorkflowAssociation;
        const bool requiredAppStatus = scenario == "github-required-app-status" || sameName ||
                                       appFailure || mixedStatusContext;
        const bool deliverGithub = scenario == "github-resume" || scenario == "github-notify" ||
                                   requiredWorkflow || requiredAppStatus;
        const bool githubStop = scenario.startsWith("github-stop");
        const bool githubTimeout = scenario.startsWith("github-timeout");
        const bool betweenReads = scenario.endsWith("-between");
        const QByteArray previousPath = qgetenv("PATH");
        const auto restorePath = qScopeGuard([&] { qputenv("PATH", previousPath); });
        if (github) {
            QProcess git;
            git.setWorkingDirectory(cwd);
            git.start("git", {"init", "--quiet"});
            QVERIFY(git.waitForFinished() && git.exitCode() == 0);
            git.start("git", {"remote", "add", "origin", "https://github.com/octo/widgets.git"});
            QVERIFY(git.waitForFinished() && git.exitCode() == 0);
            QFile cli(directory.filePath("gh"));
            QVERIFY(cli.open(QIODevice::WriteOnly));
            cli.write(
                "#!/bin/sh\n"
                "cd \"$(dirname \"$0\")\" || exit 1\n"
                "case \"$1\" in\n"
                "event)\n"
                "  if ! test -f hold-check; then echo 'unknown command event' >&2; exit 1; fi\n"
                "  while ! test -f release-check; do sleep .05; done\n"
                "  echo '{\"id\":\"check\",\"type\":"
                "\"com.github.pull_request.check_suite.status.changed.v1\"}'\n"
                "  exec sleep 30 ;;\n"
                "pr)\n"
                "  required=''\n"
                "  if test -f app-status; then\n"
                "    required=',{\"context\":\"required-ci\",\"state\":\"SUCCESS\"}'\n"
                "    if test -f mixed-status-context && test -f release-check; then\n"
                "      required=',{\"context\":\"REQUIRED-CI\",\"state\":\"SUCCESS\"}'\n"
                "    fi\n"
                "    if test -f same-name; then\n"
                "      required=\"$required\",'{\"name\":\"required-ci\","
                "\"status\":\"COMPLETED\",\"conclusion\":\"SUCCESS\"}'\n"
                "    fi\n"
                "  elif test -f release-check && ! test -f workflow-rule; then\n"
                "    "
                "required=',{\"name\":\"required-ci\",\"status\":\"COMPLETED\",\"conclusion\":"
                "\"SUCCESS\"}'\n"
                "  fi\n"
                "  printf "
                "'{\"state\":\"OPEN\",\"mergeStateStatus\":\"DRAFT\",\"baseRefName\":"
                "\"integration\","
                "\"headRefOid\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
                "\"url\":\"https://github.com/octo/widgets/pull/4\","
                "\"statusCheckRollup\":[{\"name\":\"build\",\"status\":\"COMPLETED\","
                "\"conclusion\":\"SUCCESS\"},"
                "{\"context\":\"lint\",\"state\":\"SUCCESS\"}%s]}\\n' \"$required\" ;;\n"
                "api) case \"$4\" in\n"
                "  repos/octo/widgets/branches/integration)\n"
                "    echo '{\"name\":\"integration\",\"protected\":true,\"protection\":"
                "{\"required_status_checks\":{\"contexts\":[\"lint\"]}}}' ;;\n"
                "  repos/octo/widgets/rules/branches/integration*)\n"
                "    if test -f workflow-rule; then\n"
                "      echo '[{\"type\":\"workflows\",\"parameters\":{\"workflows\":["
                "{\"repository_id\":900,\"path\":\".github/workflows/required.yml\","
                "\"ref\":\"refs/heads/main\"}]}}]'\n"
                "    elif test -f hold-check; then\n"
                "      echo '[{\"type\":\"required_status_checks\",\"parameters\":"
                "{\"required_status_checks\":[{\"context\":\"required-ci\",\"integration_id\":42}]}"
                "}]'\n"
                "    else echo '[]'; fi ;;\n"
                "  repositories/900) echo '{\"id\":900,\"full_name\":\"octo/shared-ci\"}' ;;\n"
                "  repos/octo/widgets/actions/runs\\?head_sha=*)\n"
                "    workflow='octo/other/.github/workflows/required.yml@main'\n"
                "    pulls='[{\"number\":4}]'\n"
                "    if test -f no-workflow-pr && ! test -f release-check; then pulls='[]'; fi\n"
                "    if test -f no-workflow-pr || test -f release-check; then "
                "workflow='octo/shared-ci/.github/workflows/required.yml@main'; fi\n"
                "    printf '{\"workflow_runs\":[{\"path\":\"%s\",\"id\":888,\"run_attempt\":1,"
                "\"created_at\":\"2026-01-01T00:00:00Z\",\"event\":\"pull_request\","
                "\"head_sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
                "\"repository\":{\"id\":1,\"full_name\":\"octo/widgets\"},"
                "\"pull_requests\":%s,\"status\":\"completed\","
                "\"conclusion\":\"success\"}]}\\n' \"$workflow\" \"$pulls\" ;;\n"
                "  repos/octo/widgets/commits/*/statuses*)\n"
                "    status() {\n"
                "      printf '{\"context\":\"%s\",\"state\":\"%s\","
                "\"creator\":{\"type\":\"%s\",\"login\":\"%s\"}}' \"${4:-required-ci}\" \"$1\" "
                "\"$2\" \"$3\"\n"
                "    }\n"
                "    printf '['\n"
                "    if test -f release-check && ! test -f app-failure; then\n"
                "      status success Bot 'ci-app[bot]'; printf ','\n"
                "    fi\n"
                "    if test -f mixed-status-context; then\n"
                "      status success User somebody REQUIRED-CI\n"
                "    else\n"
                "      status success User somebody\n"
                "      printf ','; status success Bot 'other-app[bot]'\n"
                "    fi\n"
                "    if test -f release-check && test -f app-failure; then\n"
                "      printf ','; status failure Bot 'ci-app[bot]'\n"
                "    fi\n"
                "    if test -f same-name || test -f app-failure || test -f mixed-status-context; "
                "then\n"
                "      printf ','; status success Bot 'ci-app[bot]'\n"
                "    fi\n"
                "    printf ']\\n' ;;\n"
                "  apps/ci-app) echo '{\"slug\":\"ci-app\",\"id\":42}' ;;\n"
                "  apps/other-app) echo '{\"slug\":\"other-app\",\"id\":43}' ;;\n"
                "  repos/octo/widgets/commits/*/check-runs*)\n"
                "    if test -f app-status && ! test -f same-name; then "
                "echo '{\"check_runs\":[]}'; exit 0; fi\n"
                "    echo '{\"check_runs\":[{\"name\":\"required-ci\",\"head_sha\":"
                "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"app\":{\"id\":42},"
                "\"status\":\"completed\",\"conclusion\":\"success\"}]}' ;;\n"
                "  repos/octo/widgets/actions/runs/101/attempts/2) echo "
                "'{\"id\":101,\"run_attempt\":2,\"head_sha\":"
                "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"status\":\"completed\","
                "\"conclusion\":\"success\",\"updated_at\":\"2026-01-01T00:00:00Z\",\"repository\":"
                "{\"full_name\":\"octo/widgets\"}}' ;;\n"
                "  repos/octo/widgets/actions/runs/102) exec sleep 30 ;;\n"
                "  repos/octo/widgets/actions/runs/103/attempts/2) echo "
                "'{\"id\":103,\"run_attempt\":2,\"head_sha\":"
                "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"status\":\"in_progress\","
                "\"updated_at\":\"2026-01-01T00:00:00Z\",\"repository\":"
                "{\"full_name\":\"octo/widgets\"}}' ;;\n"
                "  *) exit 1 ;;\n"
                "esac ;;\n"
                "esac\n");
            cli.close();
            QVERIFY(cli.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            if (deliverGithub) {
                QFile hold(directory.filePath("hold-check"));
                QVERIFY(hold.open(QIODevice::WriteOnly));
            }
            if (requiredWorkflow || requiredAppStatus) {
                QFile rule(directory.filePath(requiredWorkflow ? "workflow-rule" : "app-status"));
                QVERIFY(rule.open(QIODevice::WriteOnly));
            }
            if (requireWorkflowAssociation || sameName) {
                QFile regression(directory.filePath(sameName ? "same-name" : "no-workflow-pr"));
                QVERIFY(regression.open(QIODevice::WriteOnly));
            }
            if (appFailure) {
                QFile regression(directory.filePath("app-failure"));
                QVERIFY(regression.open(QIODevice::WriteOnly));
            }
            if (mixedStatusContext) {
                QFile regression(directory.filePath("mixed-status-context"));
                QVERIFY(regression.open(QIODevice::WriteOnly));
            }
            qputenv("PATH", QFile::encodeName(cwd) + ':' + previousPath);
        }
        const auto executable = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(executable, directory.filePath("provider.log")));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        StoredSession stored;
        stored.id = "owner";
        stored.worktreePath = cwd;
        const bool claudeExit = scenario == "process-claude-exit";
        stored.adapter = claudeExit ? "claude" : "codex";
        stored.state = "ready";
        const bool queued = scenario == "queued" || scenario == "disconnect" ||
                            scenario == "stop" || scenario == "leader-stop";
        stored.executionPolicy = queued ? "ask" : "full";
        QVERIFY(journal.upsertSession(stored));
        CodexAdapter adapter(executable);
        const auto sidecar = directory.filePath(fixtureName("fake-claude"));
        QVERIFY(!claudeExit || writeFakeClaude(sidecar, directory.filePath("claude.log")));
        ClaudeAdapter claude(sidecar);
        SessionHost host(&journal, &adapter, claudeExit ? &claude : nullptr);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        if (claudeExit) {
            claude.call("model/list", {}, [](const QJsonObject&, const QString&) {});
            QTRY_VERIFY(claude.isReady());
        }
        QVERIFY(host.managedTasks_);
        QCOMPARE(host.managedTasks_->startReplyGraceMs_, 10000);
        const bool running = scenario == "process-running" || claudeExit;
        if (scenario == "queued")
            host.managedTasks_->startReplyGraceMs_ = 500;
        if (scenario == "process-running")
            host.managedTasks_->startReplyGraceMs_ = 3500;
        auto& owner = host.sessions_["owner"];
        owner.stored.currentTurnSequence = 1;
        owner.stored.turnId = "mcp-fixture-turn";
        owner.stored.state = "running";
        const auto bootstrap =
            owner.mutationOrigin.prepare("owner", 1, 1, stored.executionPolicy, false);
        QVERIFY(owner.mutationOrigin.activate(bootstrap.transportEpoch));
        LocalIpcServer server(&host, directory.filePath("ipc.sock"), "user-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        const auto token = host.agentToken("owner");

        Client inspector;
        inspector.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(inspector.socket.state(), QLocalSocket::ConnectedState);
        const auto hello = inspector.call(request("daemon.hello", {{"agent_token", token}}));
        QCOMPARE(hello.value("managed_start_reply"), "grace_v1");
        // ADR 0143: a continue, forks, and children in a worktree of their own.
        const auto agent = hello.value("managed_agent").toObject();
        QCOMPARE(agent.value("contexts").toArray(), (QJsonArray{"fresh", "fork"}));
        QCOMPARE(agent.value("isolation").toArray(), (QJsonArray{"none", "worktree"}));
        QVERIFY(agent.value("continue").toBool());

        const auto startMcp = [&](QProcess& mcp) {
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(agent_tools::socketVariable, server.fullServerName());
            env.insert(agent_tools::tokenVariable, token);
            env.insert(agent_tools::mutationVariable, bootstrap.credential);
            mcp.setProcessEnvironment(env);
            mcp.start(FAIFOENGINE_TEST_EXECUTABLE, {"--mcp-agents"});
            return mcp.waitForStarted();
        };
        const bool process = scenario.startsWith("process");
        const bool fails = scenario.endsWith("failure");
        QJsonObject spec{{"client_request_id", "stable-key"},
                         {"kind", github    ? "github"
                                  : process ? "process"
                                            : "agent"},
                         {"title", "Grace fixture"},
                         {"timeout_ms", 30000},
                         {"on_completion", policy}};
        if (github) {
            QJsonObject target{{"run_id", "102"}};
            if (githubTimeout)
                spec.insert("timeout_ms", betweenReads ? 2500 : 1200);
            if (githubStop || scenario == "github-offline" || deliverGithub)
                host.managedTasks_->startReplyGraceMs_ = 500;
            if (betweenReads)
                target = {{"run_id", "103"}, {"attempt", 2}};
            if (scenario == "github-rerun")
                target = {{"run_id", "101"}, {"attempt", 2}};
            if (scenario == "github-pr" || deliverGithub)
                target = {{"pull_request", 4}, {"head_commit", QString(40, u'a')}};
            if (scenario == "github-offline")
                target = {{"run_id", "999"}};
            spec.insert("execution_spec", target);
        } else if (process) {
            const auto command =
                running
                    ? task_commands::script("while [ ! -f continue-fixture ]; do sleep .05; done",
                                            {"wait-for", "continue-fixture"})
                : fails ? task_commands::script("exit 7", {"exit", "7"})
                        : task_commands::script("printf ok", {"print", "ok"});
            spec.insert("execution_spec",
                        QJsonObject{{"argv", command}, {"env_delta", QJsonObject{}}, {"cwd", cwd}});
        } else {
            spec.insert("execution_spec",
                        QJsonObject{{"prompt", fails ? "fail-start" : "fixture"}});
        }
        const auto callStart = [&](QProcess& mcp, int callId) {
            const QJsonObject call{
                {"jsonrpc", "2.0"},
                {"id", callId},
                {"method", "tools/call"},
                {"params", QJsonObject{{"name", "background_task_start"}, {"arguments", spec}}}};
            return mcp.write(QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n') > 0;
        };
        const auto receive = [](QProcess& mcp) {
            return QJsonDocument::fromJson(mcp.readLine()).object().value("result").toObject();
        };
        const auto parse = [](const QJsonObject& result) {
            if (result.value("content").toArray().isEmpty())
                return QJsonObject{};
            return QJsonDocument::fromJson(result.value("content")
                                               .toArray()
                                               .first()
                                               .toObject()
                                               .value("text")
                                               .toString()
                                               .toUtf8())
                .object();
        };
        auto ledger = journal.backgroundTasks();
        const BackgroundTaskOwner taskOwner{"owner", 1, {}};
        const auto tasks = [&] { return ledger.list(taskOwner).value("tasks").toArray(); };
        QProcess mcp;
        const auto stopMcp = qScopeGuard([&] {
            if (mcp.state() != QProcess::NotRunning) {
                mcp.kill();
                mcp.waitForFinished();
            }
        });
        QVERIFY(startMcp(mcp));
        QVERIFY(callStart(mcp, 1));
        QTRY_COMPARE_WITH_TIMEOUT(tasks().size(), 1, 6000);
        const auto id = tasks().first().toObject().value("task_id").toString();
        QVERIFY(!id.isEmpty());
        if (queued) {
            QCOMPARE(inspector.call(request("session.task.get", {{"task_id", id}}))
                         .value("task")
                         .toObject()
                         .value("state"),
                     "queued");
            if (scenario != "queued") {
                QVERIFY(!mcp.canReadLine()); // Another IPC call answered during the grace window.
                auto retrySpec = spec;
                retrySpec.insert("_faifocode_start_reply", "grace_v1");
                retrySpec.insert(mutationOriginField, bootstrap.credential);
                QCOMPARE(
                    inspector.call(request("session.task.start", retrySpec)).value("error_code"),
                    "start_in_progress");
            }
        }
        if (github) {
            QTRY_VERIFY_WITH_TIMEOUT(mcp.canReadLine(), 12000);
            const auto wireResult = receive(mcp);
            const auto reply = parse(wireResult);
            QVERIFY(!wireResult.value("isError").toBool());
            QVERIFY(reply.value("accepted").toBool());
            const auto initial = reply.value("task").toObject();
            QCOMPARE(initial.value("task_id"), id);
            if (githubStop) {
                QCOMPARE(reply.value("delivery"), "background");
                const QJsonObject call{
                    {"jsonrpc", "2.0"},
                    {"id", 2},
                    {"method", "tools/call"},
                    {"params", QJsonObject{{"name", "background_task_stop"},
                                           {"arguments", QJsonObject{{"task_id", id}}}}}};
                QVERIFY(mcp.write(QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n') > 0);
                QTRY_VERIFY(mcp.canReadLine());
                QVERIFY(!receive(mcp).value("isError").toBool());
                QTRY_COMPARE(ledger.runtimeTask(id).value("state"), "cancelled");
            } else if (githubTimeout) {
                QCOMPARE(reply.value("delivery"), "inline");
                QCOMPARE(initial.value("state"), "timed_out");
            } else if (scenario == "github-offline") {
                QCOMPARE(reply.value("delivery"), "background");
                QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"), "failed", 20000);
                QCOMPARE(ledger.runtimeTask(id).value("completion").toObject().value("status"),
                         "pending");
            } else if (deliverGithub) {
                QCOMPARE(reply.value("delivery"), "background");
                QCOMPARE(initial.value("state"), "running");
                QFile release(directory.filePath("release-check"));
                QVERIFY(release.open(QIODevice::WriteOnly));
                QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"),
                                          appFailure ? "failed" : "completed", 12000);
            } else {
                QCOMPARE(reply.value("delivery"), "inline");
                QCOMPARE(initial.value("state"), "completed");
                if (scenario == "github-rerun")
                    QCOMPARE(initial.value("result").toObject().value("attempt"), 2);
                else
                    QCOMPARE(initial.value("result").toObject().value("checks").toObject().value(
                                 "succeeded"),
                             2);
            }
            const auto terminal = ledger.runtimeTask(id);
            const auto details = terminal.value("result").toObject();
            QVERIFY(details.value("outcome").isString());
            QCOMPARE(details.value("repository"), "octo/widgets");
            if (githubStop || githubTimeout) {
                QCOMPARE(details.value("run_id"), betweenReads ? "103" : "102");
                if (betweenReads)
                    QCOMPARE(details.value("attempt"), 2);
            }
            const auto output = inspector.call(request("session.task.output", {{"task_id", id}}));
            QCOMPARE(output.value("result"), QJsonValue(details));
            QVERIFY(callStart(mcp, 3));
            QTRY_VERIFY(mcp.canReadLine());
            const auto replay = parse(receive(mcp));
            QVERIFY(replay.value("reused").toBool());
            QCOMPARE(replay.value("task").toObject().value("completion_event_id"),
                     terminal.value("completion_event_id"));
            QCOMPARE(tasks().size(), 1);
            if (deliverGithub) {
                QCOMPARE(details.value("outcome"), appFailure ? "failure" : "success");
                host.sessions_["owner"].stored.state = "ready";
                const auto eventId = terminal.value("completion_event_id");
                if (policy == "resume") {
                    QTRY_COMPARE_WITH_TIMEOUT(
                        ledger.runtimeTask(id).value("completion").toObject().value("status"),
                        "delivered", 12000);
                } else {
                    QCOMPARE(terminal.value("completion").toObject().value("reason"),
                             "notify_only");
                }
                const auto providerTurns = [&] {
                    QFile log(directory.filePath("provider.log"));
                    int turns = 0;
                    if (log.open(QIODevice::ReadOnly)) {
                        for (const auto& line : log.readAll().split('\n'))
                            turns += line.startsWith("turn:");
                    }
                    return turns;
                };
                if (policy == "resume") {
                    // The outbox is delivered before the accepted wake starts the provider.
                    QTRY_COMPARE_WITH_TIMEOUT(providerTurns(), 1, 12000);
                    QTRY_COMPARE(host.sessions_.value("owner").stored.state, "ready");
                }
                QCOMPARE(providerTurns(), policy == "resume" ? 1 : 0);
                int notifications = 0;
                for (const auto& value : journal.eventsAfter("owner", 1, 0)) {
                    const auto payload = value.toObject().value("payload").toObject();
                    for (const auto& changed : payload.value("tasks").toArray())
                        notifications += changed.toObject().value("completion_event_id") == eventId;
                }
                if (policy == "notify")
                    QCOMPARE(notifications, 1);
            }
            return;
        }
        const auto resolve = [&] {
            if (host.managedTasks_->permissions_.size() != 1)
                return false;
            return host.managedTasks_->permission(*host.managedTasks_->permissions_.keyBegin(),
                                                  {{"decision", "accept"}});
        };
        if (scenario == "disconnect") {
            mcp.kill();
            QVERIFY(mcp.waitForFinished());
            QTRY_COMPARE(host.managedTasks_->permissions_.size(), 1);
            QVERIFY(resolve());
            QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"), "completed", 7000);
            QVERIFY(startMcp(mcp));
            QVERIFY(callStart(mcp, 2));
        }
        if (scenario == "stop")
            host.managedTasks_->hold(taskOwner, "user_stopped");
        if (scenario == "leader-stop") {
            host.sessions_["owner"].stored.threadId = "fixture-thread";
            const auto reply = host.interrupt(
                {{"session_id", "owner"}, {"session_generation", 1}, {"stopped_by", "leader"}});
            QVERIFY(reply.value("ok").toBool());
        }
        if (claudeExit) {
            QTRY_COMPARE(ledger.runtimeTask(id).value("state"), "running");
            QVERIFY(host.managedTasks_->startReplies_.contains(id));
            auto* process = claude.findChild<QProcess*>();
            QVERIFY(process);
            process->kill();
            QTRY_COMPARE(host.sessions_.value("owner").stored.state, "offline");
            // Check before opening the gate, so grace expiry cannot mask a stale reservation.
            QVERIFY(!host.managedTasks_->startReplies_.contains(id));
        }
        QTRY_VERIFY_WITH_TIMEOUT(mcp.canReadLine(), 12000);
        const auto result = receive(mcp);
        QVERIFY(!result.value("isError").toBool());
        const auto reply = parse(result);
        QVERIFY(reply.value("accepted").toBool());
        const auto record = reply.value("task").toObject();
        QCOMPARE(record.value("task_id"), id);
        const bool background =
            scenario == "queued" || scenario == "stop" || scenario == "leader-stop" || running;
        QCOMPARE(reply.value("delivery"), background ? "background" : "inline");
        QCOMPARE(record.value("state"), running      ? "running"
                                        : background ? "queued"
                                        : fails      ? "failed"
                                                     : "completed");
        if (background) {
            if (running) {
                QFile gate(directory.filePath("continue-fixture"));
                QVERIFY(gate.open(QIODevice::WriteOnly));
            } else {
                QTRY_COMPARE(host.managedTasks_->permissions_.size(), 1);
                QVERIFY(resolve());
            }
            QTRY_COMPARE_WITH_TIMEOUT(ledger.runtimeTask(id).value("state"), "completed", 7000);
            const auto completion = ledger.runtimeTask(id).value("completion").toObject();
            QVERIFY(completion.value("reason") != "inline_start_reply");
            if (scenario == "leader-stop") {
                QCOMPARE(completion.value("status"), "pending");
                QVERIFY(completion.value("reason") != "user_stopped");
            }
            if (policy != "resume")
                QCOMPARE(completion.value("reason"), "notify_only");
            if (claudeExit) {
                const auto eventId = ledger.runtimeTask(id).value("completion_event_id");
                QVERIFY(eventId.isString());
                QTRY_COMPARE_WITH_TIMEOUT(
                    ledger.runtimeTask(id).value("completion").toObject().value("status"),
                    "delivered", 12000);
                int wakes = 0;
                for (const auto& event : journal.eventsAfter("owner", 1, 0)) {
                    if (event.toObject().value("payload").toObject().value(
                            "background_task_event_id") == eventId)
                        ++wakes;
                }
                QCOMPARE(wakes, 1);
                QCOMPARE(tasks().size(), 1);
                return;
            }
        } else {
            QCOMPARE(reply.value("output_reference"), id);
            QCOMPARE(record.value("completion").toObject().value("reason"), "inline_start_reply");
            QCOMPARE(record.value("completion").toObject().value("status"), "suppressed");
        }
        // Once the leader has fenced the origin, a new authenticated turn would
        // be needed to retry. This case only exercises the interrupted waiter.
        if (scenario == "leader-stop") {
            QCOMPARE(tasks().size(), 1);
            return;
        }
        QVERIFY(callStart(mcp, 3));
        QTRY_VERIFY(mcp.canReadLine());
        const auto replay = parse(receive(mcp));
        QVERIFY(replay.value("reused").toBool());
        QCOMPARE(replay.value("delivery"), reply.value("delivery"));
        QCOMPARE(replay.value("task").toObject().value("task_id"), id);
        QCOMPARE(tasks().size(), 1);
        QCOMPARE(host.sessions_.value("owner").stored.turnId, "mcp-fixture-turn");
    }

    void engineRestartPreservesChosenDelivery_data() {
        QTest::addColumn<QString>("routeBeforeRestart");
        QTest::newRow("before-election") << "waiting";
        QTest::newRow("after-background-reply") << "background";
        QTest::newRow("after-inline-commit") << "inline";
    }

    void engineRestartPreservesChosenDelivery() {
        QFETCH(QString, routeBeforeRestart);
        const bool inlined = routeBeforeRestart == "inline";
        QTemporaryDir directory(QDir::tempPath() + "/kp-grst-XXXXXX");
        QVERIFY(directory.isValid());
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const auto db = directory.filePath("journal.sqlite");
        const auto codex = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(codex, directory.filePath("provider.log")));
        const QJsonObject spec{{"client_request_id", "restart-stable-key"},
                               {"kind", "agent"},
                               {"title", "Restart fixture"},
                               {"timeout_ms", 30000},
                               {"on_completion", "resume"},
                               {"_faifocode_start_reply", "grace_v1"},
                               {"execution_spec", QJsonObject{{"prompt", "fixture"}}}};
        const auto connectClient = [](Client& client, const LocalIpcServer& server) {
            client.socket.connectToServer(server.fullServerName());
            QTRY_COMPARE(client.socket.state(), QLocalSocket::ConnectedState);
            QVERIFY(client.call(request("daemon.hello", {{"token", "user-token"}}))
                        .value("ok")
                        .toBool());
        };
        QString id;
        {
            LocalJournal journal(db);
            StoredSession owner;
            owner.id = "owner";
            owner.worktreePath = cwd;
            owner.adapter = "codex";
            owner.state = "ready";
            owner.executionPolicy = inlined ? "full" : "ask";
            QVERIFY(journal.upsertSession(owner));
            CodexAdapter adapter(codex);
            SessionHost engine(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            QVERIFY(engine.managedTasks_);
            if (routeBeforeRestart == "background")
                engine.managedTasks_->startReplyGraceMs_ = 600;
            LocalIpcServer server(&engine, directory.filePath("first.sock"), "user-token");
            QVERIFY2(server.listen(), qPrintable(server.errorString()));
            Client client;
            connectClient(client, server);
            if (routeBeforeRestart == "waiting") {
                client.send(request("session.task.start", spec, "owner"));
                Client inspector;
                connectClient(inspector, server);
                const auto list = [&] {
                    return inspector.call(request("session.task.list", {}, "owner"))
                        .value("tasks")
                        .toArray();
                };
                QTRY_COMPARE(list().size(), 1);
                id = list().first().toObject().value("task_id").toString();
                QCOMPARE(inspector.call(request("session.task.start", spec, "owner"))
                             .value("error_code"),
                         "start_in_progress");
            } else {
                // The short grace also covers starting the provider and reading its models, which
                // takes longer on a busy machine: a client then retries the same key.
                QJsonObject accepted;
                QElapsedTimer admission;
                admission.start();
                do
                    accepted = client.call(request("session.task.start", spec, "owner"));
                while (accepted.value("error_code") == "admission_timeout" &&
                       admission.elapsed() < 30000);
                QVERIFY2(accepted.value("ok").toBool(),
                         QJsonDocument(accepted).toJson().constData());
                QCOMPARE(accepted.value("delivery"), routeBeforeRestart);
                id = accepted.value("task").toObject().value("task_id").toString();
            }
            QVERIFY(!id.isEmpty());
        }
        // New DB connection, SessionHost, provider adapter and authenticated IPC
        // endpoint. Reopen twice to verify no second wake for the same receipt.
        for (const auto* endpoint : {"second.sock", "third.sock"}) {
            LocalJournal journal(db);
            CodexAdapter adapter(codex);
            SessionHost engine(&journal, &adapter);
            const auto stop = qScopeGuard([&] { adapter.stop(); });
            LocalIpcServer server(&engine, directory.filePath(endpoint), "user-token");
            QVERIFY2(server.listen(), qPrintable(server.errorString()));
            Client client;
            connectClient(client, server);
            const auto retained = [&] {
                return client.call(request("session.task.get", {{"task_id", id}}, "owner"))
                    .value("task")
                    .toObject();
            };
            QTRY_COMPARE(retained().value("state"), inlined ? "completed" : "interrupted");
            const auto retry = client.call(request("session.task.start", spec, "owner"));
            QVERIFY(retry.value("reused").toBool());
            QCOMPARE(retry.value("delivery"), inlined ? "inline" : "background");
            QCOMPARE(retry.value("task").toObject().value("task_id"), id);
            const auto list = client.call(request("session.task.list", {}, "owner"));
            QCOMPARE(list.value("tasks").toArray().size(), 1);
            const auto event = retained().value("completion_event_id");
            QVERIFY(event.isString());
            const auto wakeCount = [&] {
                int matching = 0;
                for (const auto& value : journal.eventsAfter("owner", 1, 0))
                    matching += value.toObject().value("payload").toObject().value(
                                    "background_task_event_id") == event;
                return matching;
            };
            if (inlined) {
                QCOMPARE(retained().value("completion").toObject().value("reason"),
                         "inline_start_reply");
            } else {
                QTRY_COMPARE_WITH_TIMEOUT(retained().value("completion").toObject().value("status"),
                                          "delivered", 12000);
            }
            QCOMPARE(wakeCount(), inlined ? 0 : 1);
        }
    }

    void authenticatedAgentUsesBoundOwnerAndCompleteRegistry() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")),
                               directory.filePath("provider.log")));
        LocalJournal journal(directory.filePath("journal.sqlite"));
        for (const auto& id : {"owner", "other"}) {
            StoredSession session;
            session.id = id;
            session.worktreePath = cwd;
            session.adapter = "codex";
            session.state = "ready";
            session.executionPolicy = "full";
            QVERIFY(journal.upsertSession(session));
        }
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        LocalIpcServer server(&host, directory.filePath("ipc.sock"), "user-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        Client unauthenticated;
        unauthenticated.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(unauthenticated.socket.state(), QLocalSocket::ConnectedState);
        const auto denied = unauthenticated.call(request("session.task.list", {}, "owner"));
        QCOMPARE(denied.value("error_code"), "authentication_required");
        // The server closes a connection after an unauthenticated request.
        Client unauthenticatedStart;
        unauthenticatedStart.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(unauthenticatedStart.socket.state(), QLocalSocket::ConnectedState);
        QCOMPARE(unauthenticatedStart.call(request("session.task.start", {}, "owner"))
                     .value("error_code"),
                 "authentication_required");

        Client agent;
        agent.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(agent.socket.state(), QLocalSocket::ConnectedState);
        QVERIFY(agent.call(request("daemon.hello", {{"agent_token", host.agentToken("owner")}}))
                    .value("ok")
                    .toBool());
        auto ledger = journal.backgroundTasks();
        QCOMPARE(agent.call(request("session.task.start", {}, "other")).value("error_code"),
                 "stale_origin");
        QVERIFY(ledger.list({"owner", 1, {}}).value("tasks").toArray().isEmpty());
        QString last;
        for (int index = 0; index < 20; ++index) {
            BackgroundTaskIntent intent{{"owner", 1, "turn"},
                                        QString::number(index),
                                        "process",
                                        "Fixture",
                                        QByteArray::number(index),
                                        60000,
                                        {}};
            const auto created = ledger.create(intent);
            QVERIFY(created.value("ok").toBool());
            last = created.value("task").toObject().value("task_id").toString();
            BackgroundTaskChange failed;
            failed.state = "failed";
            failed.reason = "permission_denied";
            failed.neverLaunched = true;
            QVERIFY(ledger.change(last, 1, failed).value("ok").toBool());
        }
        // A forged envelope cannot select the other conversation; the server
        // derives the owner from the conversation credential instead.
        const auto page = agent.call(request("session.task.list", {{"limit", 17}}, "other"));
        QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("tasks").toArray().size(), 17);
        QVERIFY(!page.value("next_cursor").toString().isEmpty());
        const auto tail = agent.call(request(
            "session.task.list", {{"cursor", page.value("next_cursor")}, {"limit", 17}}, "other"));
        QCOMPARE(tail.value("tasks").toArray().size(), 3);
        QCOMPARE(agent.call(request("session.task.get", {{"task_id", last}}, "other"))
                     .value("task")
                     .toObject()
                     .value("owner_session_id"),
                 "owner");
        QCOMPARE(agent.call(request("session.task.stop", {{"task_id", last}}, "other"))
                     .value("error_code"),
                 "stale_origin");
        QVERIFY(agent.call(request("session.task.output", {{"task_id", last}}, "other"))
                    .value("ok")
                    .toBool());
        QCOMPARE(agent
                     .call(request("session.task.resolve_cleanup",
                                   {{"task_id", last}, {"revision", 2}}, "owner"))
                     .value("error_code"),
                 "forbidden");
        QCOMPARE(agent.call(request("storage.settings", {}, "owner")).value("error_code"),
                 "forbidden");
        Client user;
        user.socket.connectToServer(server.fullServerName());
        QTRY_COMPARE(user.socket.state(), QLocalSocket::ConnectedState);
        QVERIFY(user.call(request("daemon.hello", {{"token", "user-token"}, {"client_id", "test"}}))
                    .value("ok")
                    .toBool());
        QVERIFY(user.call(request("session.task.get", {{"task_id", last}}, "other"))
                    .value("ok")
                    .toBool() == false);
        StoredSession replacement;
        for (const auto& stored : journal.sessions())
            if (stored.id == "owner")
                replacement = stored;
        replacement.generation = 2;
        QVERIFY(journal.upsertSession(replacement));
        // Local administration retains access to the old generation; agent
        // credentials have no such grant.
        QVERIFY(user.call(request("session.task.get", {{"task_id", last}}, "owner"))
                    .value("ok")
                    .toBool());
        QVERIFY(!agent.call(request("session.task.get", {{"task_id", last}}, "owner"))
                     .value("ok")
                     .toBool());
    }
};
} // namespace faifocode::daemon
QTEST_GUILESS_MAIN(faifocode::daemon::ManagedTaskIpcTest)
#include "ManagedTaskIpcTest.moc"
