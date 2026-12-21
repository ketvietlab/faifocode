#include "providers/compat/ProviderCapabilities.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/ManagedTaskWorktree.h"
#include "runtime/SessionHost.h"

#include <QDateTime>
#include <QJsonArray>
#include <QPointer>
#include <QUuid>

// ADR 0143 §2-§4: an agent job's context (fresh or a fork of its owner), its isolation (the
// owner's checkout or its own worktree) and how deep agent jobs nest.
namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

bool ended(const QString& state) {
    return state == "completed" || state == "failed" || state == "cancelled" ||
           state == "timed_out" || state == "interrupted";
}
} // namespace

QJsonObject ManagedTaskBridge::agentRefusal(const BackgroundTaskOwner& owner,
                                            const QJsonObject& execution, bool continuation) const {
    // A team developer does its task itself: work it could hand to another agent is a task the
    // leader splits on the board, where the team sees and reviews it. Process and github jobs
    // stay open to it.
    if (host_->teamMembership(owner.sessionId).value("role").toString() == "developer")
        return failure("team_role_refused",
                       "A team developer works on its task itself and does not start or continue "
                       "agent jobs. Do the work in this conversation, or block the task and ask "
                       "the leader to split it into tasks.");
    const auto origin = ledger_.agentOrigin(owner.sessionId, owner.generation);
    if (!origin)
        return failure("storage_error", "The conversation's origin could not be read.");
    // A fork reports back to the conversation that started it and starts no agents (§4).
    if (origin->value("context") == "fork")
        return failure("agent_depth_exceeded",
                       "A fork cannot start or continue agent jobs. Report what else is needed "
                       "to the conversation that started it.");
    if (origin->value("depth").toInt() >= 2)
        return failure("agent_depth_exceeded",
                       "Agent jobs nest two levels deep: this conversation cannot start another. "
                       "Report what else is needed to the conversation that started it.");
    if (continuation || execution.value("context") != "fork")
        return {};
    const auto current = host_->sessions_.constFind(owner.sessionId);
    if (current == host_->sessions_.cend())
        return failure("stale_owner", "The task owner generation changed.");
    if (!host_->providerSupports(current->stored.adapter, compat::capability::threadFork))
        return failure("unsupported_provider_operation",
                       "This conversation's provider cannot fork it. Start a fresh agent job.");
    if (current->stored.threadId.isEmpty())
        return failure("nothing_to_fork", "This conversation has no provider history to fork yet.");
    return {};
}

QJsonObject ManagedTaskBridge::reserveAgentChild(const BackgroundTaskOwner& owner) const {
    const auto origin = ledger_.agentOrigin(owner.sessionId, owner.generation);
    return {{"reserved_child_session_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"depth", (origin ? origin->value("depth").toInt() : 0) + 1}};
}

QJsonObject ManagedTaskBridge::agentStartFacts(const QJsonObject& task) const {
    QJsonObject facts;
    const auto id = task.value("task_id").toString();
    const auto execution = task.value("execution").toObject();
    const auto ownerId = task.value("owner_session_id").toString();
    const auto generation = task.value("owner_generation").toInteger();
    const auto owner = host_->sessions_.constFind(ownerId);
    // What the fork starts with: the owner's context, read from its last usage (§2).
    if (execution.value("context") == "fork" && owner != host_->sessions_.cend() &&
        owner->stored.generation == generation && owner->contextTokens >= 0) {
        facts.insert("inherited_tokens", owner->contextTokens);
        if (owner->contextTokens >= 150'000)
            facts.insert("context_warning",
                         "This fork inherits a large context. For long work, prefer a fresh "
                         "agent or continue an existing child with the relevant context.");
    }
    // Two writers in one checkout see each other's edits (§3).
    const auto writes = [](const QJsonObject& execution) {
        return execution.value("isolation") != "worktree" &&
               execution.value("origin_execution_policy") != "read-only" &&
               !execution.value("verified_cleanup").toBool();
    };
    if (!writes(execution))
        return facts;
    for (const auto value : ledger_.nonterminal().value("tasks").toArray()) {
        const auto other = value.toObject();
        const auto otherExecution = other.value("execution").toObject();
        if (other.value("task_id") != id && other.value("kind") == "agent" &&
            other.value("owner_session_id") == ownerId &&
            other.value("owner_generation").toInteger() == generation &&
            !ended(other.value("state").toString()) && writes(otherExecution) &&
            otherExecution.value("cwd") == execution.value("cwd")) {
            facts.insert("shared_checkout", true);
            break;
        }
    }
    return facts;
}

void ManagedTaskBridge::prepareAgent(const QJsonObject& task) {
    const auto id = task.value("task_id").toString();
    const auto execution = task.value("execution").toObject();
    const auto childId = execution.value("reserved_child_session_id").toString();
    if (childId.isEmpty())
        return;
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    const auto context = execution.value("context").toString("fresh");
    // Recorded before the child exists, so a client never lists it without its owner (§6).
    if (!ledger_.recordAgentOrigin(childId, 1,
                                   {{"session_id", owner.sessionId},
                                    {"owner_generation", owner.generation},
                                    {"task_id", id},
                                    {"context", context},
                                    {"depth", execution.value("depth").toInt(1)}}))
        qWarning("managed tasks: could not record the origin of %s", qPrintable(childId));
    const bool fork = context == "fork";
    const bool isolated = execution.value("isolation") == "worktree";
    if (!fork && !isolated)
        return;
    agentPreparations_.insert(id, {});
    const auto title = task.value("title").toString();
    const auto policy = execution.value("origin_execution_policy").toString();
    const QPointer<ManagedTaskBridge> guard(this);
    // The fork is the owner as it is now: its snapshot is taken at acceptance (§2).
    auto forkStep = [guard, id, owner, childId, title, policy, fork](const QString& worktree) {
        if (!guard)
            return;
        if (!fork) {
            guard->finishAgentPreparation(id, {}, {});
            return;
        }
        guard->host_->forkConversation(owner.sessionId, owner.generation,
                                       {.forkId = childId,
                                        .title = title,
                                        .worktreePath = worktree,
                                        .executionPolicy = policy},
                                       [guard, id](const QJsonObject& result) {
                                           if (!guard)
                                               return;
                                           if (result.value("ok").toBool())
                                               guard->finishAgentPreparation(id, {}, {});
                                           else
                                               guard->finishAgentPreparation(
                                                   id, "fork_failed",
                                                   result.value("error_message").toString());
                                       });
    };
    if (!isolated) {
        forkStep({});
        return;
    }
    const auto checkout = execution.value("cwd").toString();
    host_->teamGit_.start([guard, id, checkout, title, childId, forkStep] {
        const auto created = agent_worktree::create(checkout, title, id);
        QMetaObject::invokeMethod(guard, [guard, id, childId, created, forkStep] {
            if (!guard)
                return;
            if (!created.error.isEmpty()) {
                guard->finishAgentPreparation(id, "worktree_failed", created.error);
                return;
            }
            if (!guard->ledger_.recordAgentWorktree(childId, created.worktree)) {
                (void)agent_worktree::settle(created.worktree);
                guard->finishAgentPreparation(id, "worktree_failed",
                                              "The worktree could not be recorded.");
                return;
            }
            const auto preparation = guard->agentPreparations_.constFind(id);
            if (preparation != guard->agentPreparations_.cend() && preparation->abandoned) {
                guard->finishAgentPreparation(id, "cancelled", {});
                return;
            }
            forkStep(created.worktree.value("path").toString());
        });
    });
}

void ManagedTaskBridge::finishAgentPreparation(const QString& id, const QString& errorCode,
                                               const QString& error) {
    auto it = agentPreparations_.find(id);
    if (it == agentPreparations_.end())
        return;
    it->ready = true;
    it->errorCode = errorCode;
    it->error = error;
    if (it->abandoned) {
        agentPreparations_.erase(it);
        discardUnlaunchedAgent(ledger_.runtimeTask(id));
        return;
    }
    if (auto resume = std::exchange(it->resume, {}))
        resume();
}

bool ManagedTaskBridge::agentPrepared(const QJsonObject& task, const QJsonObject& execution) {
    const auto id = task.value("task_id").toString();
    const auto recorded = task.value("execution").toObject();
    const auto childId = recorded.value("reserved_child_session_id").toString();
    auto it = agentPreparations_.find(id);
    if (it != agentPreparations_.end() && !it->ready) {
        // The job reached its slot before its fork or checkout was made: it starts then.
        it->resume = [this, id, execution] {
            const auto current = ledger_.runtimeTask(id);
            if (current.value("state") == "starting" &&
                current.value("execution_identity").toObject().isEmpty())
                createChild(current, execution);
        };
        return false;
    }
    QString code;
    QString error;
    if (it != agentPreparations_.end()) {
        code = it->errorCode;
        error = it->error;
        agentPreparations_.erase(it);
    }
    // After a restart the preparation is gone: what it made must still be there.
    if (code.isEmpty() && recorded.value("context") == "fork" &&
        !host_->sessions_.contains(childId))
        code = "fork_failed";
    if (code.isEmpty() && recorded.value("isolation") == "worktree" &&
        ledger_.agentWorktree(childId).isEmpty())
        code = "worktree_failed";
    if (code.isEmpty())
        return true;
    if (!error.isEmpty())
        qWarning("managed tasks: %s could not be prepared: %s", qPrintable(id), qPrintable(error));
    BackgroundTaskChange failed;
    failed.state = "failed";
    failed.reason = "spawn_failed";
    failed.errorCode = code;
    failed.neverLaunched = true;
    runtime_->childChanged(id, failed);
    return false;
}

QString ManagedTaskBridge::newChildPrompt(const QJsonObject& task, const QString& childId,
                                          const QJsonObject& execution) const {
    const auto recorded = task.value("execution").toObject();
    const auto ownerId = task.value("owner_session_id").toString();
    const auto child = host_->sessions_.constFind(childId);
    return managedChildPrompt({.context = recorded.value("context").toString("fresh"),
                               .ownerNumber = host_->journal_->conversationNumber(
                                   ownerId, task.value("owner_generation").toInteger()),
                               .childNumber = child == host_->sessions_.cend()
                                                  ? QString{}
                                                  : host_->journal_->conversationNumber(
                                                        childId, child->stored.generation),
                               .ownerCheckout = recorded.value("cwd").toString(),
                               .worktree = ledger_.agentWorktree(childId)},
                              execution.value("prompt").toString());
}

void ManagedTaskBridge::launchFork(const QJsonObject& task, const QJsonObject& identity,
                                   const QJsonObject& execution) {
    const auto id = task.value("task_id").toString();
    const auto childId = identity.value("child_session_id").toString();
    const auto child = host_->sessions_.constFind(childId);
    if (child == host_->sessions_.cend() ||
        child->stored.generation != identity.value("child_generation").toInteger() ||
        !childIdle(childId)) {
        BackgroundTaskChange failed;
        failed.state = "failed";
        failed.reason = "spawn_failed";
        failed.errorCode = child == host_->sessions_.cend() ? "fork_failed" : "child_busy";
        failed.neverLaunched = true;
        runtime_->childChanged(id, failed);
        return;
    }
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    launchChild(task, identity, newChildPrompt(task, childId, execution),
                {{"parent_task_id", id},
                 {"owner_session_id", owner.sessionId},
                 {"owner_generation", owner.generation},
                 {"context", "fork"}});
}

bool ManagedTaskBridge::agentWorktreeSettled(const QString& id, const QString& childId,
                                             QJsonObject* result) {
    if (const auto settled = settledWorktrees_.constFind(id); settled != settledWorktrees_.cend()) {
        *result = *settled;
        settledWorktrees_.remove(id);
        return true;
    }
    if (settlingWorktrees_.contains(id))
        return false;
    const auto worktree = ledger_.agentWorktree(childId);
    if (worktree.isEmpty())
        return true;
    settlingWorktrees_.insert(id);
    const QPointer<ManagedTaskBridge> guard(this);
    host_->teamGit_.start([guard, id, childId, worktree] {
        const auto settled = agent_worktree::settle(worktree);
        QMetaObject::invokeMethod(guard, [guard, id, childId, settled] {
            if (!guard)
                return;
            guard->settlingWorktrees_.remove(id);
            if (settled.removed)
                (void)guard->ledger_.forgetAgentWorktree(childId);
            // A kept checkout is reported with the job's result (§3).
            guard->settledWorktrees_.insert(
                id, settled.removed ? QJsonObject{} : QJsonObject{{"worktree", settled.kept}});
            guard->ensurePolling();
        });
    });
    return false;
}

void ManagedTaskBridge::discardUnlaunchedAgent(const QJsonObject& task) {
    const auto id = task.value("task_id").toString();
    const auto childId =
        task.value("execution").toObject().value("reserved_child_session_id").toString();
    if (childId.isEmpty() || !task.value("ended_at").isDouble())
        return;
    const auto identity = task.value("execution_identity").toObject();
    if (!identity.isEmpty() && host_->sessions_.contains(childId))
        return; // The child ran: its end settled its checkout.
    if (auto it = agentPreparations_.find(id); it != agentPreparations_.end()) {
        if (!it->ready) {
            it->abandoned = true; // finishAgentPreparation discards what it made
            return;
        }
        agentPreparations_.erase(it);
    }
    // A fork the job never used is not work to keep.
    if (task.value("execution").toObject().value("context") == "fork" &&
        host_->sessions_.contains(childId) && childIdle(childId))
        host_->discardMemberConversation(childId);
    const auto worktree = ledger_.agentWorktree(childId);
    if (worktree.isEmpty())
        return;
    const QPointer<ManagedTaskBridge> guard(this);
    host_->teamGit_.start([guard, childId, worktree] {
        const auto settled = agent_worktree::settle(worktree);
        QMetaObject::invokeMethod(guard, [guard, childId, settled] {
            if (guard && settled.removed)
                (void)guard->ledger_.forgetAgentWorktree(childId);
        });
    });
}
} // namespace faifocode::daemon
