#include "runtime/ManagedTaskSpec.h"
#include "runner/entry/RunsOnRequest.h"
#include "runtime/IdleCompaction.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <limits>

namespace faifocode::daemon {
namespace {
bool keysAllowed(const QJsonObject& object, const QSet<QString>& keys) {
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key()))
            return false;
    return true;
}
bool text(const QJsonValue& value, int maximum, bool allowEmpty = false) {
    return value.isString() && (allowEmpty || !value.toString().isEmpty()) &&
           !value.toString().contains(QChar::Null) && value.toString().toUtf8().size() <= maximum;
}
// JSON's exact integer range, leaving room for an epoch-millisecond deadline.
bool validTimeout(const QJsonValue& value) {
    const auto timeout = value.toDouble(-1);
    return value.isDouble() && std::isfinite(timeout) && timeout > 0 &&
           std::floor(timeout) == timeout && timeout <= 9007199254740991.0;
}
bool validCompletion(const QJsonObject& payload) {
    const auto policy = payload.value("on_completion");
    return !payload.contains("on_completion") || policy == "resume" || policy == "notify" ||
           policy == "resume_on_failure";
}
bool validPrompt(const QJsonValue& prompt) {
    return text(prompt, 64 * 1024) && !prompt.toString().trimmed().isEmpty();
}
int policyRank(const QString& policy) {
    return policy == "read-only" ? 0 : policy == "ask" ? 1 : policy == "full" ? 2 : -1;
}
} // namespace

ManagedTaskAdmission validateManagedTask(const QJsonObject& payload,
                                         const ManagedTaskContext& context) {
    ManagedTaskAdmission result;
    const auto fail = [&](const QString& code, const QString& error) {
        result.errorCode = code;
        result.error = error;
        return result;
    };
    if (!keysAllowed(runner::entry::withoutRunsOn(payload),
                     {"client_request_id", "kind", "title", "execution_spec", "timeout_ms",
                      "on_completion"}) ||
        !text(payload.value("client_request_id"), 128) || !text(payload.value("title"), 256) ||
        !payload.value("execution_spec").isObject() || context.owner.sessionId.isEmpty() ||
        context.owner.generation <= 0)
        return fail("invalid_request", "A typed task spec, title and request key are required.");
    const auto kind = payload.value("kind").toString();
    if (kind != "process" && kind != "agent" && kind != "github")
        return fail("invalid_request", "The task kind must be process, agent or github.");
    if (!validCompletion(payload))
        return fail("invalid_request",
                    "on_completion must be resume, notify or resume_on_failure.");
    const auto runsOn = runner::entry::readRunsOn(payload);
    if (!runsOn.ok())
        return fail(runsOn.errorCode, runsOn.error);
    if (!validTimeout(payload.value("timeout_ms")))
        return fail("invalid_request",
                    "The timeout must be a positive, exact integer number of milliseconds.");
    const auto timeout = payload.value("timeout_ms").toDouble();
    auto execution = payload.value("execution_spec").toObject();
    const auto requestedCwd =
        execution.contains("cwd") ? execution.value("cwd") : QJsonValue(context.cwd);
    if (!text(requestedCwd, 4096))
        return fail("invalid_execution", "An existing working directory is required.");
    const auto cwd =
        QFileInfo(QDir(context.cwd).absoluteFilePath(requestedCwd.toString())).canonicalFilePath();
    if (cwd.isEmpty() || !QFileInfo(cwd).isDir() || !context.authorizeCwd ||
        !context.authorizeCwd(cwd))
        return fail("cwd_forbidden",
                    "The task directory is outside the owner's authorized workspace.");
    execution.insert("cwd", cwd);
    QJsonObject metadata{{"cwd", cwd}};
    if (kind == "process") {
        if (!keysAllowed(execution, {"argv", "explicit_shell_command", "cwd", "env_delta"}) ||
            execution.contains("argv") == execution.contains("explicit_shell_command") ||
            !execution.contains("env_delta") || !execution.value("env_delta").isObject() ||
            !payload.value("execution_spec").toObject().contains("cwd"))
            return fail("invalid_execution",
                        "A process needs argv or an explicit shell command, cwd and env_delta.");
        if (execution.contains("argv")) {
            const auto argv = execution.value("argv").toArray();
            if (!execution.value("argv").isArray() || argv.isEmpty() || argv.size() > 256)
                return fail("invalid_execution", "Process argv must contain 1 to 256 strings.");
            for (qsizetype i = 0; i < argv.size(); ++i)
                if (!text(argv[i], 64 * 1024, i != 0))
                    return fail("invalid_execution",
                                "Process arguments must be bounded strings without NUL bytes.");
        } else {
            if (!text(execution.value("explicit_shell_command"), 64 * 1024))
                return fail("invalid_execution",
                            "An explicit shell command must be a nonempty bounded string.");
            execution.insert("shell_command", execution.take("explicit_shell_command"));
        }
        static const QRegularExpression environmentKey("^[A-Za-z_][A-Za-z0-9_]{0,255}$");
        const auto delta = execution.value("env_delta").toObject();
        if (delta.size() > 128)
            return fail("invalid_execution", "The environment delta is too large.");
        for (auto it = delta.begin(); it != delta.end(); ++it)
            if (!environmentKey.match(it.key()).hasMatch() ||
                (!it.value().isNull() && !text(it.value(), 64 * 1024, true)))
                return fail("invalid_execution",
                            "The environment delta has an invalid key or value.");
        // Credential values stay in memory only. Persist an immutable fingerprint,
        // not a raw argv/shell/env copy that could expose tokens in the journal/UI.
        metadata.insert(
            "execution_digest",
            QString::fromLatin1(
                QCryptographicHash::hash(QJsonDocument(execution).toJson(QJsonDocument::Compact),
                                         QCryptographicHash::Sha256)
                    .toHex()));
    } else if (kind == "github") {
        const bool run = execution.contains("run_id");
        const auto attempt = execution.value("attempt");
        const auto pull = execution.value("pull_request");
        static const QRegularExpression runId(QStringLiteral(R"(\A[1-9][0-9]{0,17}\z)"));
        static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-fA-F]{40}\z)"));
        if (runsOn.runsOn || timeout > 24 * 60 * 60 * 1000 ||
            (run && (!keysAllowed(execution, {"cwd", "run_id", "attempt"}) ||
                     !runId.match(execution.value("run_id").toString()).hasMatch() ||
                     (!attempt.isUndefined() && attempt.toInt(0) <= 0))) ||
            (!run && (!keysAllowed(execution, {"cwd", "pull_request", "head_commit"}) ||
                      pull.toInt(0) <= 0 ||
                      !sha.match(execution.value("head_commit").toString()).hasMatch())))
            return fail("invalid_execution",
                        "A GitHub job needs a run ID with optional attempt, or a PR and its "
                        "full head SHA, and a timeout of at most 24 hours.");
        const auto pin =
            context.pinGitHubRepository ? context.pinGitHubRepository(cwd) : QJsonObject{};
        if (pin.isEmpty())
            return fail("repository_unavailable", "The workspace has no usable Git origin.");
        for (auto it = pin.begin(); it != pin.end(); ++it)
            execution.insert(it.key(), it.value());
        if (!run)
            execution.insert("head_commit", execution.value("head_commit").toString().toLower());
        metadata = execution;
    } else {
        if (!keysAllowed(execution, {"provider", "model", "effort", "prompt", "cwd", "context",
                                     "isolation"}) ||
            !validPrompt(execution.value("prompt")))
            return fail(
                "invalid_execution",
                "A managed agent needs a bounded prompt and supported configuration fields.");
        // ADR 0143 §2-§3: a fresh child or a fork of the owner, in its checkout or its own.
        const auto contextValue = execution.value("context").toString("fresh");
        const auto isolation = execution.value("isolation").toString("none");
        if ((execution.contains("context") && !execution.value("context").isString()) ||
            (execution.contains("isolation") && !execution.value("isolation").isString()) ||
            (contextValue != "fresh" && contextValue != "fork") ||
            (isolation != "none" && isolation != "worktree"))
            return fail("invalid_request",
                        "context must be fresh or fork, and isolation none or worktree.");
        // A fork continues the owner's own thread, so it keeps the owner's configuration.
        if (contextValue == "fork" && (execution.contains("provider") ||
                                       execution.contains("model") || execution.contains("effort")))
            return fail("invalid_request",
                        "A fork runs with the owner's provider, model and effort.");
        if (runsOn.runsOn && (contextValue == "fork" || isolation == "worktree"))
            return fail("invalid_request",
                        "A job on a runner cannot fork this conversation or use a worktree.");
        execution.insert("context", contextValue);
        execution.insert("isolation", isolation);
        for (const auto& key :
             {QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("effort")}) {
            if (execution.contains(key) && !text(execution.value(key), 256, true))
                return fail("invalid_execution", "Agent configuration values must be strings.");
        }
        const auto provider = execution.value("provider").toString(context.provider);
        const auto model = execution.value("model").toString(context.model);
        const auto effort = execution.value("effort").toString(context.effort);
        if (!context.authorizeAgent || !context.authorizeAgent(provider, model, effort))
            return fail("invalid_configuration",
                        "The agent provider, model or effort is unavailable.");
        execution.insert("provider", provider);
        execution.insert("model", model);
        execution.insert("effort", effort);
        metadata = execution; // Resolved child configuration must survive owner default changes.
    }
    if (QJsonDocument(execution).toJson(QJsonDocument::Compact).size() > 96 * 1024)
        return fail("invalid_execution", "The execution specification is too large.");
    const QJsonObject defaults{
        {"cwd", context.cwd},
        {"requested_cwd",
         payload.value("execution_spec").toObject().value("cwd").toString(context.cwd)},
        {"resolved_cwd", cwd},
        {"provider", context.provider},
        {"model", context.model},
        {"effort", context.effort}};
    metadata.insert("request_defaults", defaults);
    metadata.insert("origin_execution_policy", context.executionPolicy);
    const auto fingerprint = backgroundTaskFingerprint(payload, defaults);
    result.intent = {context.owner, payload.value("client_request_id").toString(),
                     kind,          payload.value("title").toString(),
                     fingerprint,   qint64(timeout),
                     metadata,      payload};
    result.intent.runsOn = runsOn.runsOn;
    result.execution = execution;
    return result;
}

QString managedContinueRequestError(const QJsonObject& payload) {
    if (!keysAllowed(payload,
                     {"client_request_id", "task_id", "prompt", "timeout_ms", "on_completion"}) ||
        !text(payload.value("client_request_id"), 128) || !text(payload.value("task_id"), 128))
        return "A continue needs a request key, the earlier job's task_id and a prompt.";
    if (!validPrompt(payload.value("prompt")))
        return "The prompt must be a nonempty string of at most 64 KiB.";
    if (!validTimeout(payload.value("timeout_ms")))
        return "The timeout must be a positive, exact integer number of milliseconds.";
    if (!validCompletion(payload))
        return "on_completion must be resume, notify or resume_on_failure.";
    return {};
}

QJsonObject managedContinueRequest(QJsonObject payload) {
    payload.insert("operation", "continue");
    return payload;
}

ManagedTaskAdmission admitManagedContinue(const QJsonObject& payload,
                                          const ManagedTaskContext& context,
                                          const ManagedContinueTarget& target) {
    ManagedTaskAdmission result;
    const auto fail = [&](const QString& code, const QString& error) {
        result.errorCode = code;
        result.error = error;
        return result;
    };
    if (const auto error = managedContinueRequestError(payload); !error.isEmpty())
        return fail("invalid_request", error);
    if (context.owner.sessionId.isEmpty() || context.owner.generation <= 0 ||
        target.sessionId.isEmpty() || target.generation <= 0 || target.cwd.isEmpty())
        return fail("child_unavailable", "The earlier job's child conversation is gone.");
    // The child runs under its own policy, so it may not be broader than the one granting this
    // job. The user can have widened the child's policy since the earlier job.
    const int granted = policyRank(context.executionPolicy);
    const int child = policyRank(target.executionPolicy);
    if (granted < 0 || child < 0 || child > granted)
        return fail("permission_denied",
                    "The child conversation's permissions are broader than this owner's.");
    QJsonObject execution{{"prompt", payload.value("prompt")},
                          {"provider", target.provider},
                          {"model", target.model},
                          {"effort", target.effort},
                          {"cwd", target.cwd},
                          {"continues_task_id", target.previous.value("task_id")},
                          {"continued_child_session_id", target.sessionId},
                          {"continued_child_generation", target.generation}};
    auto metadata = execution;
    metadata.insert("origin_execution_policy", context.executionPolicy);
    const auto request = managedContinueRequest(payload);
    result.intent = {context.owner,
                     payload.value("client_request_id").toString(),
                     "agent",
                     target.previous.value("title").toString(),
                     backgroundTaskFingerprint(request, {}),
                     qint64(payload.value("timeout_ms").toDouble()),
                     metadata,
                     request};
    result.execution = execution;
    return result;
}
bool startsWithManagedChildBrief(const QString& text) {
    const auto trimmed = text.trimmed();
    return trimmed.startsWith(QStringLiteral("[FaifoCode fork]")) ||
           trimmed.startsWith(QStringLiteral("[FaifoCode worktree]"));
}

QString managedChildPrompt(const ManagedChildBrief& brief, const QString& prompt) {
    const auto owner = brief.ownerNumber.isEmpty()
                           ? QStringLiteral("the conversation that started you")
                           : QStringLiteral("#") + brief.ownerNumber;
    const auto path = brief.worktree.value("path").toString();
    const auto branch = brief.worktree.value("branch").toString();
    QStringList lines;
    if (brief.context == "fork") {
        lines << QStringLiteral("[FaifoCode fork]")
              << QStringLiteral("You are a fork of %1. The history above is %1's, up to the moment "
                                "it started you.")
                     .arg(owner)
              << QStringLiteral("You do not see the call that started you, or any other fork it "
                                "started.")
              << QStringLiteral("Do only the directive below. If something outside it needs "
                                "doing, say so in one sentence and leave it.")
              << QStringLiteral("Do not start agent jobs.")
              << QStringLiteral("Report once, when you are done: restate the task in your first "
                                "line, then list your commits and the paths you changed.");
        if (!path.isEmpty())
            lines << QStringLiteral("You work in your own checkout %1 on branch %2, made from the "
                                    "HEAD of %3; uncommitted changes there are not in it. Paths in "
                                    "the history above are in %3: use the same paths under %1, "
                                    "and reread a file before you edit it.")
                         .arg(path, branch, brief.ownerCheckout);
        if (!brief.childNumber.isEmpty())
            lines << QStringLiteral("This conversation is #%1 (@agent/%1).").arg(brief.childNumber);
        lines << QStringLiteral("[/FaifoCode fork]");
    } else if (!path.isEmpty()) {
        lines << QStringLiteral("[FaifoCode worktree]")
              << QStringLiteral("You work in your own checkout %1 on branch %2, made from the "
                                "HEAD of %3; uncommitted changes there are not in it.")
                     .arg(path, branch, brief.ownerCheckout)
              << QStringLiteral("[/FaifoCode worktree]");
    } else {
        return prompt;
    }
    return lines.join(QLatin1Char('\n')) + QStringLiteral("\n\n") + prompt;
}

qint64 ownerCacheLifetimeMs(const QString& adapter, const QString& cacheTtl) {
    if (adapter == "codex")
        return idle_compaction::codexAssumedLifetimeMs;
    return cacheTtl == "1h" ? idle_compaction::claudeOneHourMs : 5LL * 60 * 1000;
}
} // namespace faifocode::daemon
