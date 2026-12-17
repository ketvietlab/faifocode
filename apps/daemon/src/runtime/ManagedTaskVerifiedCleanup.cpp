#include "providers/ProviderAdapter.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QPair<QString, QString> cleanupModel(const QString& provider, const QString& configured,
                                     const QJsonArray& catalog, int attempt) {
    QStringList order;
    if (provider == "codex")
        order = {"gpt-5.6-luna", "gpt-5.6-terra"};
    else if (provider == "claude")
        order = {"haiku", "sonnet"};
    else if (provider == "cursor")
        order = {"auto"};
    else
        return {};
    if (!configured.isEmpty() && !order.contains(configured))
        order.append(configured);

    QHash<QString, QJsonObject> available;
    for (const auto item : catalog) {
        const auto entry = item.toObject();
        const auto id = entry.value("id").toString();
        if (!id.isEmpty())
            available.insert(id, entry);
    }
    order.removeIf([&available](const QString& id) { return !available.contains(id); });
    if (order.isEmpty())
        return {};
    const QString id = order.at((attempt - 1) % order.size());
    const auto entry = available.value(id);
    QString effort;
    if (id == "gpt-5.6-luna") {
        if (entry.value("default_effort") == "medium")
            effort = QStringLiteral("medium");
        for (const auto value : entry.value("efforts").toArray())
            if (value.toObject().value("id") == "medium")
                effort = QStringLiteral("medium");
    }
    return {id, effort};
}

void reportCleanupAttempt(const QJsonObject& reply,
                          const std::function<void(const QString&, const QString&)>& done) {
    if (!reply.value("ok").toBool()) {
        const auto code = reply.value("error_code").toString("admission_failed");
        if (code == "resource_exhausted") {
            done(QStringLiteral("capacity"), QStringLiteral("The managed task queue is full."));
            return;
        }
        done(QStringLiteral("retry"), code);
        return;
    }
    const auto task = reply.value("task").toObject();
    if (task.value("state") == "completed") {
        done(QStringLiteral("completed"), {});
    } else if (task.value("ended_at").isDouble()) {
        done(QStringLiteral("retry"), task.value("reason").toString("agent_failed"));
    } else {
        done(QStringLiteral("running"), {});
    }
}

} // namespace

void SessionHost::pollCleanupAgent(const QString& requestKey, const QJsonObject& intent,
                                   CleanupAgentGuard current, CleanupAgentAnswer done) {
    if (!managedTasks_) {
        done(QStringLiteral("retry"), QStringLiteral("The managed runtime is unavailable."));
        return;
    }
    managedTasks_->pollCleanupAgent(requestKey, intent, std::move(current), std::move(done));
}

void ManagedTaskBridge::pollCleanupAgent(const QString& requestKey, const QJsonObject& request,
                                         std::function<bool()> current,
                                         std::function<void(const QString&, const QString&)> done) {
    if (!runtime_ || !error_.isEmpty()) {
        done(QStringLiteral("retry"), QStringLiteral("The managed runtime is unavailable."));
        return;
    }
    BackgroundTaskIntent intent;
    intent.owner = {request.value("owner").toString(), request.value("generation").toInteger(), {}};
    intent.clientRequestId = requestKey;
    intent.kind = QStringLiteral("agent");
    intent.title = QStringLiteral("Verified merge worktree cleanup");
    intent.timeoutMs = 60000;
    intent.requestPayload = {{"on_completion", "notify"}, {"request_key", requestKey}};
    intent.specFingerprint = backgroundTaskFingerprint(intent.requestPayload, {});

    // Look up the same admission before consulting a potentially changed catalog or owner.
    // The runtime recovers interrupted children. Their attempts still count after restart.
    const auto prior = ledger_.retry(intent);
    if (!prior.value("ok").toBool() || !prior.value("task").isNull()) {
        reportCleanupAttempt(prior, done);
        return;
    }
    const auto provider = request.value("provider").toString();
    const auto owner = host_->sessions_.constFind(intent.owner.sessionId);
    if (owner == host_->sessions_.cend() || owner->stored.generation != intent.owner.generation) {
        done(QStringLiteral("unavailable"),
             QStringLiteral("The task's provider context is unavailable."));
        return;
    }
    // Copilot inherits AcpAdapter's empty permission-mode mapping. Its catalog can
    // advertise models, but cannot establish a read-only mode for a cleanup child.
    if (provider == "copilot") {
        done(QStringLiteral("unavailable"),
             QStringLiteral("GitHub Copilot cannot enforce a read-only cleanup turn."));
        return;
    }
    // Antigravity's plan mode does not forbid edits, so it has no read-only mode either.
    if (provider == "antigravity") {
        done(QStringLiteral("unavailable"),
             QStringLiteral("Google Antigravity cannot enforce a read-only cleanup turn."));
        return;
    }
    if (provider != "codex" && provider != "claude" && provider != "cursor") {
        done(QStringLiteral("unavailable"),
             QStringLiteral("The task's provider context is unavailable."));
        return;
    }
    auto* target = host_->availableProvider(provider);
    if (!target) {
        done(QStringLiteral("unavailable"), QStringLiteral("The task's provider is unavailable."));
        return;
    }
    if (const auto blocker = host_->providerNotReady(provider); !blocker.isEmpty()) {
        done(QStringLiteral("unavailable"), blocker.value("error_message").toString());
        return;
    }

    host_->catalogCache_.get(
        provider, [target](auto callback) { target->configurationCatalog(std::move(callback)); },
        [self = QPointer<ManagedTaskBridge>(this), intent, provider, request,
         current = std::move(current),
         done = std::move(done)](const QJsonObject& result, const QString& error) mutable {
            if (!self)
                return;
            if (!current()) {
                done(QStringLiteral("unavailable"), QStringLiteral("The cleanup intent changed."));
                return;
            }
            const auto owner = self->host_->sessions_.constFind(intent.owner.sessionId);
            if (owner == self->host_->sessions_.cend() ||
                owner->stored.generation != intent.owner.generation) {
                done(QStringLiteral("unavailable"),
                     QStringLiteral("The task's provider context changed."));
                return;
            }
            if (!error.isEmpty()) {
                done(QStringLiteral("retry"),
                     QStringLiteral("The provider catalog is unavailable."));
                return;
            }
            const auto [model, effort] =
                cleanupModel(provider, request.value("model").toString(),
                             result.value("catalog").toArray(), request.value("attempt").toInt());
            if (model.isEmpty()) {
                done(QStringLiteral("retry"),
                     QStringLiteral("No configured cleanup model is available."));
                return;
            }
            // Give the child an empty, separate directory and no repository or worktree
            // details. Git owns the actual removal and all evidence that it happened.
            auto directory = std::make_shared<QTemporaryDir>(
                QDir::tempPath() + QStringLiteral("/faifocode-cleanup-XXXXXX"));
            const QString cwd = QFileInfo(directory->path()).canonicalFilePath();
            if (!directory->isValid() || cwd.isEmpty()) {
                done(QStringLiteral("retry"),
                     QStringLiteral("The cleanup agent directory is unavailable."));
                return;
            }
            intent.executionMetadata = {
                {"verified_cleanup", true}, {"origin_execution_policy", "read-only"},
                {"provider", provider},     {"model", model},
                {"effort", effort},         {"cwd", cwd}};
            auto execution = intent.executionMetadata;
            execution.insert(
                "prompt",
                QStringLiteral(
                    "The daemon verified a pull request merge and owns worktree cleanup. "
                    "Acknowledge the cleanup request with one sentence. Do not use tools, "
                    "request input, inspect files or run commands."));
            self->runtime_->start(
                intent, execution, [self, directory, done](const QJsonObject& reply) {
                    if (self && reply.value("ok").toBool() && !reply.value("reused").toBool()) {
                        const QString id =
                            reply.value("task").toObject().value("task_id").toString();
                        if (!id.isEmpty())
                            self->cleanupDirectories_.insert(id, directory);
                    }
                    reportCleanupAttempt(reply, done);
                });
        });
}

} // namespace faifocode::daemon
