#include "cloud/CloudEventProjection.h"
#include "runtime/ApprovalBroker.h"
#include "runtime/BackgroundTaskSummary.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>

namespace faifocode::daemon {
void ManagedTaskBridge::requestPermission(const QJsonObject& task, const QJsonObject& execution) {
    const auto id = task.value("task_id").toString();
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    const auto current = host_->sessions_.constFind(owner.sessionId);
    if (current == host_->sessions_.cend() || current->stored.generation != owner.generation) {
        runtime_->cancelOwner(owner, "owner_invalid");
        return;
    }
    const auto recorded = task.value("execution").toObject();
    const auto policy = recorded.value("origin_execution_policy").toString();
    const bool github = task.value("kind") == "github";
    // The daemon admitted this read-only cleanup under the task's recorded provider.
    // The conversation can switch providers without changing the verified job.
    const bool verifiedCleanup = task.value("kind") == "agent" &&
                                 recorded.value("verified_cleanup") == true &&
                                 execution.value("origin_execution_policy") == policy &&
                                 execution.value("verified_cleanup") == true &&
                                 recorded.value("provider") == execution.value("provider");
    if (policy == "read-only" && (github || verifiedCleanup)) {
        runtime_->permissionResolved(id, true);
        return;
    }
    // A setup exists only because a stored approval names its commands, which is checked again
    // when it leaves the queue. Its owner is asked only when that check found that the worktree
    // changed (admitSetup).
    const bool setup = recorded.value("worktree_setup").isObject();
    const bool setupQuestion = setup && setupQuestions_.contains(id);
    if (setup && !setupQuestion) {
        runtime_->permissionResolved(id, true);
        return;
    }
    if (!setup && policy != "ask" && policy != "full") {
        // Missing snapshots (including pre-migration pending intents) cannot
        // borrow broader current-owner policy or be upgraded by manual approval.
        runtime_->permissionResolved(id, false);
        return;
    }
    if (!setup && policy == "full") {
        // The existing owner policy authorizes execution; this is not a grant
        // inherited from some earlier individual approval dialog.
        runtime_->permissionResolved(id, true);
        return;
    }
    const auto route =
        "managed-task-permission:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    permissions_.insert(route, {id, {}});
    auto preview = execution.value("shell_command").toString();
    if (github)
        preview =
            QStringLiteral("Read GitHub status for %1/%2.")
                .arg(execution.value("host").toString(), execution.value("repository").toString());
    if (preview.isEmpty())
        preview = QString::fromUtf8(
            QJsonDocument(execution.value("argv").toArray()).toJson(QJsonDocument::Compact));
    const auto environment = execution.value("env_delta").toObject();
    for (auto it = environment.begin(); it != environment.end(); ++it) {
        const auto value = it.value().toString();
        if (value.size() >= 4)
            preview.replace(value, "[redacted]");
    }
    QJsonObject details{{"task_id", id},
                        {"title", task.value("title")},
                        {"cwd", execution.value("cwd")},
                        {"command", sanitizeCloudText(preview).left(4096)},
                        {"background_task", true}};
    if (setupQuestion) {
        // The commands, not the script around them.
        details.insert("command",
                       sanitizeCloudText(
                           recorded.value("worktree_setup").toObject().value("commands").toString())
                           .left(4096));
        details.insert("reason", "This worktree changed before its approved setup could start. "
                                 "Allow the setup to run on the changed files?");
    }
    const auto approval = host_->approvals_->request(owner.sessionId, owner.generation, route,
                                                     "approval", details, 0, true);
    if (permissions_.contains(route))
        permissions_[route].second = approval;
}

bool ManagedTaskBridge::permission(const QJsonValue& requestId, const QJsonObject& result) {
    const auto found = permissions_.find(requestId.toString());
    if (found == permissions_.end())
        return false;
    const auto id = found->first;
    permissions_.erase(found);
    const auto task = ledger_.runtimeTask(id);
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    const auto current = host_->sessions_.constFind(owner.sessionId);
    if (current == host_->sessions_.cend() || current->stored.generation != owner.generation)
        runtime_->cancelOwner(owner, "owner_invalid");
    else
        runtime_->permissionResolved(id, result.value("decision") == "accept" ||
                                             result.value("accepted").toBool() ||
                                             result.value("allow").toBool());
    return true;
}

void ManagedTaskBridge::hold(const BackgroundTaskOwner& owner, const QString& reason) {
    QString error;
    if (!ledger_.holdOwner(owner, reason, &error))
        qWarning("Unable to fence managed task wakes: %s", qUtf8Printable(error));
    releaseStartReplies(owner);
}

void ManagedTaskBridge::releaseStartReplies(const BackgroundTaskOwner& owner) {
    const auto waiters = startReplies_.keys();
    for (const auto& id : waiters) {
        const auto waiter = startReplies_.constFind(id);
        if (waiter != startReplies_.cend() && waiter->owner.sessionId == owner.sessionId &&
            waiter->owner.generation == owner.generation)
            finishStartReply(id);
    }
}

void ManagedTaskBridge::resume(const BackgroundTaskOwner& owner) {
    ensurePolling();
    QString error;
    if (!ledger_.holdOwner(owner, {}, &error))
        qWarning("Unable to resume managed task wakes: %s", qUtf8Printable(error));
}

bool ManagedTaskBridge::hasExecutions() const {
    const auto page = ledger_.nonterminal();
    if (!page.value("ok").toBool())
        return true;
    return !page.value("tasks").toArray().isEmpty();
}

QString
ManagedTaskBridge::removalBlocker(const QSet<QString>& sessions,
                                  const std::function<bool(const QString&)>& inRepository) const {
    const auto page = ledger_.nonterminal(/*includeRemoteExecutions=*/true);
    if (!page.value("ok").toBool())
        return QStringLiteral("Managed jobs could not be checked. Try again.");
    for (const auto value : page.value("tasks").toArray()) {
        const auto task = value.toObject();
        if (sessions.contains(task.value("owner_session_id").toString()) ||
            sessions.contains(task.value("root_owner_session_id").toString()) ||
            inRepository(task.value("execution").toObject().value("cwd").toString()))
            return QStringLiteral("Stop managed job “%1” (%2) before removing this repository.")
                .arg(task.value("title").toString(), task.value("task_id").toString());
    }
    return {};
}

QString ManagedTaskBridge::jobRunningIn(const std::function<bool(const QString&)>& within) const {
    const auto page = ledger_.nonterminal(/*includeRemoteExecutions=*/true);
    if (!page.value("ok").toBool())
        return QStringLiteral("Managed jobs could not be checked. Try again.");
    for (const auto value : page.value("tasks").toArray()) {
        const auto task = value.toObject();
        const auto execution = task.value("execution").toObject();
        if (!execution.contains("worktree_setup") && within(execution.value("cwd").toString()))
            return QStringLiteral("The managed job “%1” (%2) runs in the worktree. Remove it once "
                                  "the job has ended.")
                .arg(task.value("title").toString(), task.value("task_id").toString());
    }
    return {};
}

QJsonObject ManagedTaskBridge::snapshot(const BackgroundTaskOwner& owner) {
    auto page = ledger_.list(owner, {}, 16);
    if (!page.value("ok").toBool())
        return {};
    QJsonArray projected;
    QList<QJsonObject> active;
    const auto registry = ledger_.nonterminal();
    if (!registry.value("ok").toBool())
        return {};
    for (const auto value : registry.value("tasks").toArray()) {
        const auto task = value.toObject();
        if (task.value("owner_session_id") == owner.sessionId &&
            task.value("owner_generation").toInteger() == owner.generation)
            active.append(task);
    }
    std::stable_sort(active.begin(), active.end(), [](const auto& a, const auto& b) {
        return a.value("slot_held").toBool() && !b.value("slot_held").toBool();
    });
    for (auto task : active) {
        if (projected.size() == 16)
            break;
        task.insert("status", task.value("state"));
        projected.append(task);
    }
    const auto current = host_->sessions_.constFind(owner.sessionId);
    const bool owned =
        current != host_->sessions_.cend() && current->stored.generation == owner.generation;
    if (owned) {
        for (const auto value : current->backgroundTasks)
            if (projected.size() < 16)
                projected.append(value);
    }
    // The projection is bounded; the summary covers every job the owner's turn waits on.
    auto summary = backgroundTaskSummary(active, owned ? current->backgroundTasks : QJsonArray{});
    // The owner's agent children that have not ended, for its sidebar row (ADR 0143 §6).
    const auto liveChildren = std::count_if(active.cbegin(), active.cend(), [](const auto& task) {
        return task.value("kind") == "agent" &&
               !task.value("execution").toObject().value("verified_cleanup").toBool();
    });
    if (liveChildren > 0)
        summary.insert("live_children", qint64(liveChildren));
    page.insert("summary", summary);
    for (const auto value : page.value("tasks").toArray()) {
        auto task = value.toObject();
        if (projected.size() == 16)
            break;
        if (!task.value("ended_at").isDouble())
            continue;
        task.insert("status", task.value("state"));
        projected.append(task);
    }
    page.insert("tasks", projected);
    return page;
}

void ManagedTaskBridge::changed(const QJsonObject& task) {
    ensurePolling();
    const auto id = task.value("task_id").toString();
    if (task.value("ended_at").isDouble()) {
        streamedItems_.remove(id);
        cleanupDirectories_.remove(id);
        finishStartReply(id);
        (void)archiveCleanupChild(ledger_.runtimeTask(id));
        discardUnlaunchedAgent(task);
    }
    if (task.value("execution").toObject().contains("worktree_setup"))
        setupChanged(task);
    if (task.value("state") != "queued") {
        const auto routes = permissions_.keys();
        for (const auto& route : routes) {
            if (permissions_.value(route).first == id) {
                const auto approval = permissions_.value(route).second;
                host_->approvals_->cancelRequest(approval);
                permissions_.remove(route);
            }
        }
    }
    const auto owner = task.value("owner_session_id").toString();
    const auto generation = task.value("owner_generation").toInteger();
    auto current = host_->sessions_.find(owner);
    if (current == host_->sessions_.end() || current->stored.generation != generation)
        return;
    const auto page = snapshot({owner, generation, {}});
    host_->appendEvent(*current, "tasks.changed",
                       {{"tasks", page.value("tasks")},
                        {"summary", page.value("summary")},
                        {"revision", page.value("revision")},
                        {"active_count", page.value("active_count")}});
}
} // namespace faifocode::daemon
