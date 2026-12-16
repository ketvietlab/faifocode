#include "runtime/ApprovalBroker.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QFileInfo>
#include <QJsonArray>

// ADR 0143 §1: background_task_continue gives an ended agent job's child more work. The new job
// is an ordinary agent job whose child already exists; the ledger links it to that child.
namespace faifocode::daemon {
// Whether the child has no turn, approval or journal write in progress.
bool ManagedTaskBridge::childIdle(const QString& id) const {
    const auto found = host_->sessions_.constFind(id);
    if (found == host_->sessions_.cend())
        return false;
    const auto& child = *found;
    const auto& state = child.stored.state;
    return !child.startingTurn && !child.stopRequested && !child.interruptPending &&
           state != "starting" && state != "running" && state != "waiting_for_input" &&
           state != "stopping" && child.deferredJournal.isEmpty() &&
           child.pendingDeltaType.isEmpty() &&
           host_->approvals_->pendingPage(child.stored.id, child.stored.generation)
               .value("pending_approvals")
               .toArray()
               .isEmpty();
}

ManagedTaskAdmission ManagedTaskBridge::admitContinuation(const QJsonObject& payload,
                                                          const ManagedTaskContext& context) {
    ManagedTaskAdmission refused;
    const auto fail = [&](const QString& code, const QString& error) {
        refused.errorCode = code;
        refused.error = error;
        return refused;
    };
    if (const auto error = managedContinueRequestError(payload); !error.isEmpty())
        return fail("invalid_request", error);
    const auto found = ledger_.get(payload.value("task_id").toString(), context.owner, false);
    if (!found.value("ok").toBool())
        return fail(found.value("error_code").toString(), found.value("error_message").toString());
    const auto previous = found.value("task").toObject();
    if (previous.value("kind") != "agent" ||
        previous.value("execution").toObject().value("verified_cleanup").toBool())
        return fail("invalid_request", "Only a delegated agent job can be continued.");
    if (!previous.value("ended_at").isDouble())
        return fail("invalid_state", "The earlier job has not ended yet.");
    const auto identity = previous.value("execution_identity").toObject();
    const auto childId = identity.value("child_session_id").toString();
    const auto generation = identity.value("child_generation").toInteger();
    const auto child = host_->sessions_.constFind(childId);
    if (childId.isEmpty() || child == host_->sessions_.cend() ||
        child->stored.generation != generation)
        return fail("child_unavailable", "The earlier job's child conversation is gone.");
    if (!child->stored.archivedAt.isEmpty() || child->verifiedCleanupChild)
        return fail("child_unavailable", "The earlier job's child conversation is archived.");
    if (!childIdle(childId))
        return fail("child_busy", "The child conversation is busy. Try again when it is idle.");
    // A clean worktree is removed when its job ends (ADR 0143 §3).
    if (!QFileInfo(child->stored.worktreePath).isDir())
        return fail("child_unavailable", "The earlier job's worktree was removed.");
    return admitManagedContinue(
        payload, context,
        {.previous = previous,
         .sessionId = childId,
         .generation = generation,
         .cwd = QFileInfo(host_->executionDirectory(*child)).canonicalFilePath(),
         .provider = child->stored.adapter,
         .model = child->stored.model,
         .effort = child->stored.effort,
         .executionPolicy = child->stored.executionPolicy});
}

void ManagedTaskBridge::continueChild(const QJsonObject& task, const QJsonObject& execution) {
    const auto id = task.value("task_id").toString();
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    const auto parent = host_->sessions_.constFind(owner.sessionId);
    if (parent == host_->sessions_.cend() || parent->stored.generation != owner.generation) {
        runtime_->cancelOwner(owner, "owner_invalid");
        return;
    }
    const auto policy =
        task.value("execution").toObject().value("origin_execution_policy").toString();
    if (policy != "ask" && policy != "full" && policy != "read-only") {
        (void)runtime_->stop(id, owner);
        return;
    }
    const auto neverLaunched = [this, &id](const QString& code) {
        BackgroundTaskChange failed;
        failed.state = "failed";
        failed.reason = "spawn_failed";
        failed.errorCode = code;
        failed.neverLaunched = true;
        runtime_->childChanged(id, failed);
    };
    const auto reserved = runtime_->reserveChild(id);
    if (!reserved.value("ok").toBool()) {
        const auto code = reserved.value("error_code").toString();
        if (code == "child_busy" || code == "child_unavailable")
            neverLaunched(code);
        return;
    }
    const auto identity = reserved.value("task").toObject().value("execution_identity").toObject();
    const auto child = host_->sessions_.constFind(identity.value("child_session_id").toString());
    // The user may have spoken in the child, or archived it, while the job waited for approval.
    if (child == host_->sessions_.cend() ||
        child->stored.generation != identity.value("child_generation").toInteger() ||
        !child->stored.archivedAt.isEmpty()) {
        neverLaunched("child_unavailable");
        return;
    }
    if (!childIdle(child.key())) {
        neverLaunched("child_busy");
        return;
    }
    launchChild(
        task, identity, execution.value("prompt").toString(),
        {{"parent_task_id", id},
         {"owner_session_id", owner.sessionId},
         {"owner_generation", owner.generation},
         {"continues_task_id", task.value("execution").toObject().value("continues_task_id")}});
}
} // namespace faifocode::daemon
