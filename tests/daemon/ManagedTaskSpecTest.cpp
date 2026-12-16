#include "runtime/ManagedTaskSpec.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <tuple>
#include <utility>

using namespace faifocode::daemon;

namespace {
ManagedTaskContext context(const QString& cwd) {
    return {{"authenticated-owner", 7, "turn"},
            cwd,
            "fake-provider",
            "model-a",
            "normal",
            [cwd](const QString& path) { return path == cwd || path.startsWith(cwd + '/'); },
            [](const QString& provider, const QString& model, const QString& effort) {
                return provider == "fake-provider" && (model == "model-a" || model == "model-b") &&
                       effort == "normal";
            }};
}
QJsonObject payload(const QString& cwd) {
    return {{"client_request_id", "request"},
            {"kind", "process"},
            {"title", "Fixture"},
            {"timeout_ms", 1000},
            {"execution_spec", QJsonObject{{"argv", QJsonArray{"/bin/echo", "hello"}},
                                           {"cwd", cwd},
                                           {"env_delta", QJsonObject{}}}}};
}
} // namespace

class ManagedTaskSpecTest final : public QObject {
    Q_OBJECT
  private slots:
    void retryFingerprintKeepsAcceptedCwdAfterSymlinkRetarget() {
#if defined(Q_OS_WIN)
        QSKIP("Needs POSIX symbolic links; QFile::link makes a .lnk shortcut on Windows.");
#endif
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(QDir(cwd).mkdir("first"));
        QVERIFY(QDir(cwd).mkdir("second"));
        QVERIFY(QFile::link(cwd + "/first", cwd + "/alias"));
        auto input = payload(cwd);
        auto spec = input.value("execution_spec").toObject();
        spec.insert("cwd", cwd + "/alias");
        input.insert("execution_spec", spec);
        const auto accepted = validateManagedTask(input, context(cwd));
        QVERIFY(accepted.error.isEmpty());
        QVERIFY(QFile::remove(cwd + "/alias"));
        QVERIFY(QFile::link(cwd + "/second", cwd + "/alias"));
        QCOMPARE(backgroundTaskFingerprint(
                     input, accepted.intent.executionMetadata.value("request_defaults").toObject()),
                 accepted.intent.specFingerprint);
        const auto fresh = validateManagedTask(input, context(cwd));
        QVERIFY(fresh.error.isEmpty());
        QVERIFY(fresh.intent.specFingerprint != accepted.intent.specFingerprint);
        QVERIFY(QFile::remove(cwd + "/alias"));
        QCOMPARE(backgroundTaskFingerprint(
                     input, accepted.intent.executionMetadata.value("request_defaults").toObject()),
                 accepted.intent.specFingerprint);
    }

    void authenticatedOwnerAndCredentialFreeMetadata() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        auto input = payload(cwd);
        auto spec = input.value("execution_spec").toObject();
        spec.insert("env_delta", QJsonObject{{"TEST_TOKEN", "fixture-secret-value"}});
        spec.insert("argv", QJsonArray{"/bin/echo", "fixture-secret-argument"});
        input.insert("execution_spec", spec);
        const auto admitted = validateManagedTask(input, context(cwd));
        QVERIFY2(admitted.error.isEmpty(), qPrintable(admitted.error));
        QCOMPARE(admitted.intent.owner.sessionId, "authenticated-owner");
        QCOMPARE(admitted.intent.owner.generation, 7);
        QCOMPARE(admitted.execution.value("env_delta").toObject().value("TEST_TOKEN"),
                 "fixture-secret-value");
        const auto metadata = QJsonDocument(admitted.intent.executionMetadata).toJson();
        QVERIFY(!metadata.contains("fixture-secret"));
        QCOMPARE(admitted.intent.specFingerprint.size(), 32);
        input.insert("owner_session_id", "victim");
        QCOMPARE(validateManagedTask(input, context(cwd)).errorCode, "invalid_request");
    }

    void typedProcessSpecAndCanonicalWorkspaceFence() {
        QTemporaryDir directory;
        QTemporaryDir outside;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        auto input = payload(cwd);
        auto spec = input.value("execution_spec").toObject();
        spec.insert("explicit_shell_command", "echo hello");
        input.insert("execution_spec", spec);
        QCOMPARE(validateManagedTask(input, context(cwd)).errorCode, "invalid_execution");
        spec.remove("argv");
        input.insert("execution_spec", spec);
        const auto shell = validateManagedTask(input, context(cwd));
        QVERIFY(shell.error.isEmpty());
        QCOMPARE(shell.execution.value("shell_command"), "echo hello");
        QVERIFY(!shell.execution.contains("explicit_shell_command"));
        QVERIFY(QFile::link(outside.path(), cwd + "/escape"));
        spec.insert("cwd", cwd + "/escape");
        input.insert("execution_spec", spec);
        QCOMPARE(validateManagedTask(input, context(cwd)).errorCode, "cwd_forbidden");
        input = payload(cwd);
        input.insert("timeout_ms", 0.5);
        QCOMPARE(validateManagedTask(input, context(cwd)).errorCode, "invalid_request");
    }

    void childDefaultsSnapshotWithoutCallerPrivilegeOverrides() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        auto input = payload(cwd);
        input.insert("kind", "agent");
        input.insert("execution_spec", QJsonObject{{"prompt", "Perform fixture work"}});
        auto owner = context(cwd);
        const auto original = validateManagedTask(input, owner);
        QVERIFY(original.error.isEmpty());
        QCOMPARE(original.execution.value("provider"), "fake-provider");
        QCOMPARE(original.intent.executionMetadata.value("model"), "model-a");
        owner.model = "model-b";
        const auto changedDefaults = validateManagedTask(input, owner);
        QVERIFY(changedDefaults.intent.specFingerprint != original.intent.specFingerprint);
        QCOMPARE(backgroundTaskFingerprint(
                     input, original.intent.executionMetadata.value("request_defaults").toObject()),
                 original.intent.specFingerprint);
        QCOMPARE(changedDefaults.intent.executionMetadata.value("model"), "model-b");
        // Retry canonicalization uses accepted defaults before a current catalog
        // or owner configuration can change the immutable request identity.
        for (const auto& forbidden :
             {"session_id", "token", "env", "permissionMode", "system_prompt_override"}) {
            auto spec = input.value("execution_spec").toObject();
            spec.insert(QLatin1String(forbidden), "untrusted-override");
            input.insert("execution_spec", spec);
            QCOMPARE(validateManagedTask(input, owner).errorCode, "invalid_execution");
            spec.remove(QLatin1String(forbidden));
            input.insert("execution_spec", spec);
        }
    }

    // ADR 0143 §1: a continue takes only a key, the earlier job, a prompt and its delivery, and
    // runs under the child's own configuration.
    void continueRequestsAreStrictAndKeepTheirOwnFingerprint() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const ManagedContinueTarget target{
            .previous = {{"task_id", "earlier"}, {"title", "Review"}},
            .sessionId = "child",
            .generation = 2,
            .cwd = cwd,
            .provider = "fake-provider",
            .model = "model-b",
            .effort = "normal",
            .executionPolicy = "ask"};
        const QJsonObject input{{"client_request_id", "fix"},
                                {"task_id", "earlier"},
                                {"prompt", "Fix what you found"},
                                {"timeout_ms", 1000}};
        const auto admitted = admitManagedContinue(input, context(cwd), target);
        QVERIFY2(admitted.error.isEmpty(), qPrintable(admitted.error));
        QCOMPARE(admitted.intent.kind, "agent");
        QCOMPARE(admitted.intent.title, "Review");
        QCOMPARE(admitted.intent.timeoutMs, 1000);
        QCOMPARE(admitted.execution.value("prompt"), "Fix what you found");
        QCOMPARE(admitted.execution.value("model"), "model-b");
        QCOMPARE(admitted.execution.value("cwd"), cwd);
        QCOMPARE(admitted.execution.value("continues_task_id"), "earlier");
        QCOMPARE(admitted.execution.value("continued_child_session_id"), "child");
        QCOMPARE(admitted.execution.value("continued_child_generation"), 2);
        QCOMPARE(admitted.intent.executionMetadata.value("origin_execution_policy"), "ask");
        QCOMPARE(admitted.intent.requestPayload.value("operation"), "continue");
        QCOMPARE(backgroundTaskFingerprint(managedContinueRequest(input), {}),
                 admitted.intent.specFingerprint);
        auto changed = input;
        changed.insert("prompt", "Fix something else");
        QVERIFY(admitManagedContinue(changed, context(cwd), target).intent.specFingerprint !=
                admitted.intent.specFingerprint);
        // A continue never changes the child's configuration or names another conversation.
        for (const auto& [key, value] :
             {std::pair<QString, QJsonValue>{"execution_spec", QJsonObject{}},
              {"provider", "fake-provider"},
              {"model", "model-a"},
              {"session_id", "other"},
              {"title", "Renamed"}}) {
            auto extra = input;
            extra.insert(key, value);
            QCOMPARE(admitManagedContinue(extra, context(cwd), target).errorCode,
                     "invalid_request");
        }
        for (const auto& [key, value] : {std::pair<QString, QJsonValue>{"prompt", "   "},
                                         {"prompt", 7},
                                         {"timeout_ms", 0},
                                         {"task_id", ""},
                                         {"on_completion", "later"}}) {
            auto bad = input;
            bad.insert(key, value);
            QVERIFY(!managedContinueRequestError(bad).isEmpty());
        }
        auto notify = input;
        notify.insert("on_completion", "notify");
        QVERIFY(managedContinueRequestError(notify).isEmpty());
    }

    void continueRefusesAChildWithBroaderPermissions() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        const QJsonObject input{{"client_request_id", "fix"},
                                {"task_id", "earlier"},
                                {"prompt", "Fix it"},
                                {"timeout_ms", 1000}};
        for (const auto& [owner, child, allowed] :
             {std::tuple<QString, QString, bool>{"ask", "full", false},
              {"read-only", "ask", false},
              {"full", "read-only", true},
              {"ask", "ask", true},
              {"", "ask", false}}) {
            auto granted = context(cwd);
            granted.executionPolicy = owner;
            const ManagedContinueTarget target{.previous = {{"task_id", "earlier"}},
                                               .sessionId = "child",
                                               .generation = 1,
                                               .cwd = cwd,
                                               .executionPolicy = child};
            const auto admitted = admitManagedContinue(input, granted, target);
            QCOMPARE(admitted.errorCode.isEmpty(), allowed);
            if (!allowed)
                QCOMPARE(admitted.errorCode, "permission_denied");
        }
    }

    // ADR 0143 §2-§3: an agent job's context and isolation.
    void agentContextAndIsolationAreChecked() {
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        auto input = payload(cwd);
        input.insert("kind", "agent");
        const auto admit = [&](const QJsonObject& spec) {
            input.insert("execution_spec", spec);
            return validateManagedTask(input, context(cwd));
        };
        const auto plain = admit({{"prompt", "Work"}});
        QVERIFY(plain.error.isEmpty());
        QCOMPARE(plain.execution.value("context"), "fresh");
        QCOMPARE(plain.execution.value("isolation"), "none");
        const auto fork =
            admit({{"prompt", "Work"}, {"context", "fork"}, {"isolation", "worktree"}});
        QVERIFY(fork.error.isEmpty());
        QCOMPARE(fork.execution.value("context"), "fork");
        QCOMPARE(fork.execution.value("isolation"), "worktree");
        // The defaults spelled out hash as before the fields existed: retries keep their key.
        QCOMPARE(admit({{"prompt", "Work"}, {"context", "fresh"}, {"isolation", "none"}})
                     .intent.specFingerprint,
                 plain.intent.specFingerprint);
        QVERIFY(fork.intent.specFingerprint != plain.intent.specFingerprint);
        for (const auto& wrong :
             {QJsonObject{{"prompt", "Work"}, {"context", "clone"}},
              QJsonObject{{"prompt", "Work"}, {"isolation", "container"}},
              QJsonObject{{"prompt", "Work"}, {"context", 1}},
              // A fork is its owner: it keeps the owner's provider, model and effort.
              QJsonObject{{"prompt", "Work"}, {"context", "fork"}, {"model", "model-b"}},
              QJsonObject{{"prompt", "Work"}, {"context", "fork"}, {"provider", "fake-provider"}},
              QJsonObject{{"prompt", "Work"}, {"context", "fork"}, {"effort", "normal"}}})
            QVERIFY2(!admit(wrong).errorCode.isEmpty(),
                     QJsonDocument(wrong).toJson(QJsonDocument::Compact).constData());
    }

    void aChildsFirstTurnSaysWhatItIs() {
        QCOMPARE(managedChildPrompt({.context = "fresh"}, "Do it"), "Do it");
        const QJsonObject worktree{{"path", "/work/repo-agent-fix-1234"},
                                   {"branch", "agent/fix-1234"}};
        const auto isolated = managedChildPrompt(
            {.context = "fresh", .ownerCheckout = "/work/repo", .worktree = worktree}, "Do it");
        QVERIFY(isolated.startsWith("[FaifoCode worktree]\n"));
        QVERIFY(isolated.contains("/work/repo-agent-fix-1234 on branch agent/fix-1234"));
        QVERIFY(isolated.endsWith("[/FaifoCode worktree]\n\nDo it"));
        const auto fork = managedChildPrompt(
            {.context = "fork", .ownerNumber = "12", .childNumber = "40"}, "Do it");
        QVERIFY(fork.startsWith("[FaifoCode fork]\nYou are a fork of #12."));
        QVERIFY(fork.contains("Do not start agent jobs."));
        QVERIFY(fork.contains("This conversation is #40 (@agent/40)."));
        QVERIFY(!fork.contains("own checkout"));
        QVERIFY(fork.endsWith("[/FaifoCode fork]\n\nDo it"));
        const auto isolatedFork = managedChildPrompt(
            {.context = "fork", .ownerCheckout = "/work/repo", .worktree = worktree}, "Do it");
        QVERIFY(isolatedFork.contains("fork of the conversation that started you"));
        QVERIFY(isolatedFork.contains("use the same paths under /work/repo-agent-fix-1234"));
    }

    void theOwnersCacheLifetimeFollowsItsProvider() {
        QCOMPARE(ownerCacheLifetimeMs("claude", {}), 5LL * 60 * 1000);
        QCOMPARE(ownerCacheLifetimeMs("claude", "1h"), 60LL * 60 * 1000);
        QCOMPARE(ownerCacheLifetimeMs("codex", {}), 30LL * 60 * 1000);
    }
};
QTEST_GUILESS_MAIN(ManagedTaskSpecTest)
#include "ManagedTaskSpecTest.moc"
