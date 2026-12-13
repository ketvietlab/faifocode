#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {
constexpr int maxAttempts = 3;
constexpr int maxJournalRetries = 3;
constexpr int pollMs = 2000;
} // namespace

void TeamCoordinator::noteCleanupExecutionContext(const QString& sessionId,
                                                  const QString& worktree) {
    const Team* board = teamOf(sessionId);
    const auto owner = board ? host_->teamConversation(sessionId) : std::nullopt;
    if (!owner || owner->provider.isEmpty() || worktree.isEmpty() || owner->worktree != worktree)
        return;
    Team* team = mutableTeam(board->id);
    for (auto& task : team->tasks) {
        if (task.state != state::inProgress || task.owner != sessionId ||
            task.worktree != owner->worktree)
            continue;
        const QJsonObject context{{"owner", sessionId},
                                  {"generation", owner->generation},
                                  {"provider", owner->provider},
                                  {"model", owner->model},
                                  {"worktree", task.worktree}};
        if (task.cleanupExecutionContext != context) {
            const Team before = *team;
            task.cleanupExecutionContext = context;
            (void)commit(*team, before, QStringLiteral("daemon"), {});
        }
        return;
    }
}

QJsonObject TeamCoordinator::verifiedWorktreeIntent(const Team& team, const Task& task,
                                                    const QJsonObject& evidence,
                                                    const QString& before) const {
    auto intent = evidence;
    intent.insert("path", task.worktree);
    intent.insert("repository", taskScope(team, task).repository);
    intent.insert("identity", host_->cleanupWorktreeIdentity(task.worktree));
    auto context = task.cleanupExecutionContext;
    if (context.value("owner") != task.owner || context.value("worktree") != task.worktree) {
        context = {};
        if (const auto owner = host_->teamConversation(task.owner)) {
            const auto cutoff = before.isEmpty()
                                    ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
                                    : before;
            const auto provider = journal_->turnProviderInCheckout(
                owner->sessionId, owner->generation, task.worktree, cutoff, owner->provider);
            if (!provider.isEmpty())
                context = {{"owner", owner->sessionId},
                           {"generation", owner->generation},
                           {"provider", provider}};
        }
    }
    for (const auto key : {"owner", "generation", "provider", "model"})
        if (context.contains(key))
            intent.insert(key, context.value(key));
    intent.insert("state", "queued");
    return intent;
}

void TeamCoordinator::recoverVerifiedWorktreeCleanup(qint64 teamId) {
    const Team* board = team(teamId);
    if (!board)
        return;
    const auto snapshot = *board;
    for (const Task& task : snapshot.tasks) {
        if (task.state != state::done || task.worktree.isEmpty())
            continue;
        if (!task.mergedWorktreeCleanup.isEmpty()) {
            queueMergedRemoval(teamId, task.id);
            continue;
        }
        const QString key = QString::number(teamId) + '/' + task.id;
        if (cleanupJournalWaiting_.contains(key) ||
            cleanupJournalFailures_.value(key) > maxJournalRetries)
            continue;
        const auto scope = taskScope(snapshot, task);
        for (auto entry = task.history.crbegin(); entry != task.history.crend(); ++entry) {
            if (entry->kind == "user_completion_override" || entry->kind == "closed" ||
                (entry->kind == "state" && entry->data.value("to") == state::done))
                break;
            if (entry->kind != "merged")
                continue;
            const auto evidence = entry->data;
            const auto merge = evidence.value("merge_commit").toString();
            const auto repository = evidence.value("repository_id").toString();
            if (entry->actor != "daemon" || !risk::evidenceId(repository) ||
                !recordsPullRequest(task) || evidence.value("pull_request") != task.pullRequest ||
                merge.size() != 40 ||
                !std::ranges::all_of(
                    merge,
                    [](QChar value) {
                        return (value >= QLatin1Char('0') && value <= QLatin1Char('9')) ||
                               (value >= QLatin1Char('a') && value <= QLatin1Char('f'));
                    }) ||
                evidence.value("accepted_head") != task.headCommit ||
                evidence.value("accepted_branch") != task.branch ||
                evidence.value("integration_branch") != scope.integrationBranch ||
                evidence.value("acceptance_source").toString().isEmpty() ||
                host_->completionRepository(snapshot, task) != repository ||
                host_->taskCommit(scope, task) != task.headCommit)
                break;
            const auto intent = verifiedWorktreeIntent(snapshot, task, evidence, entry->at);
            const auto identity = intent.value("identity").toString();
            bool dated = false;
            const auto born = identity.section(QLatin1Char('|'), -1).toLongLong(&dated);
            const auto mergedAt = QDateTime::fromString(entry->at, Qt::ISODateWithMs);
            // Legacy records lack a registration identity. A checkout created after the
            // merge cannot be the one the task worked in, even at the same branch and head.
            if (dated && mergedAt.isValid() && born <= mergedAt.toMSecsSinceEpoch() &&
                updateVerifiedWorktreeCleanup(teamId, task.id, {}, intent))
                queueMergedRemoval(teamId, task.id);
            break;
        }
    }
}

bool TeamCoordinator::updateVerifiedWorktreeCleanup(qint64 teamId, const QString& taskId,
                                                    const QJsonObject& previous,
                                                    const QJsonObject& next, bool retryWrite) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return false;
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task || task->state != state::done || task->mergedWorktreeCleanup != previous)
        return false;
    if (previous == next)
        return true;
    task->mergedWorktreeCleanup = next;
    if (!commit(*team, before, QStringLiteral("daemon"), {}))
        return true;
    retryVerifiedCleanupJournal(teamId, taskId, [this, teamId, taskId, previous, next, retryWrite] {
        if (previous.isEmpty()) {
            recoverVerifiedWorktreeCleanup(teamId);
        } else if (!retryWrite ||
                   updateVerifiedWorktreeCleanup(teamId, taskId, previous, next, true)) {
            pollVerifiedWorktreeCleanup(teamId, taskId);
        }
    });
    return false;
}

bool TeamCoordinator::retryVerifiedCleanupJournal(qint64 teamId, const QString& taskId,
                                                  std::function<void()> retry) {
    const QString key = QString::number(teamId) + '/' + taskId;
    auto& failures = cleanupJournalFailures_[key];
    if (failures >= maxJournalRetries) {
        failures = maxJournalRetries + 1;
        return false;
    }
    const int delay = 250 << failures++;
    cleanupJournalWaiting_.insert(key);
    QTimer::singleShot(delay, this, [this, key, retry = std::move(retry)] {
        cleanupJournalWaiting_.remove(key);
        retry();
    });
    return true;
}

void TeamCoordinator::finishVerifiedWorktreeCleanup(qint64 teamId, const QString& taskId,
                                                    const QString& status, const QString& reason) {
    const Team* team = this->team(teamId);
    const Task* task = team ? team->task(taskId) : nullptr;
    if (!task || task->mergedWorktreeCleanup.isEmpty())
        return;
    const QJsonObject previous = task->mergedWorktreeCleanup;
    auto next = previous;
    next.insert("state", status);
    next.insert("reason", reason);
    (void)updateVerifiedWorktreeCleanup(teamId, taskId, previous, next, true);
}

void TeamCoordinator::verifiedWorktreeRemovalFailed(qint64 teamId, const QString& taskId,
                                                    const TeamError& error) {
    const Team* board = team(teamId);
    const Task* task = board ? board->task(taskId) : nullptr;
    if (!task || task->mergedWorktreeCleanup.isEmpty())
        return;
    const auto previous = task->mergedWorktreeCleanup;
    const int attempt = previous.value("git_attempt").toInt();
    // The receipt handler owns the kept transition for its exact dispatch. The journal
    // failure paths own their retries, so neither result should start another Git attempt.
    if (error.code == "journal_error" || error.code == "worktree_path_reused")
        return;
    const bool transient = error.message.contains("timed out", Qt::CaseInsensitive) ||
                           error.message.contains("did not answer in time") ||
                           error.message.contains("is busy before Git removal") ||
                           error.message.contains("using this worktree as its working directory");
    const QFileInfo checkout(task->worktree);
    const bool reconcile = !checkout.exists() && !checkout.isSymLink() &&
                           !previous.value("reconcile_only").toBool() && attempt > 0;
    if (!reconcile && (!transient || attempt >= maxAttempts)) {
        finishVerifiedWorktreeCleanup(teamId, taskId, QStringLiteral("kept"), error.message);
        return;
    }
    auto next = previous;
    // After Git may have succeeded, recovery must reconcile the same dispatch.
    next.insert("state", "ready");
    if (reconcile)
        next.insert("reconcile_only", true);
    next.insert("reason", error.message);
    next.insert("retry_at", QDateTime::currentMSecsSinceEpoch() +
                                (5000LL << std::clamp(attempt - 1, 0, maxAttempts - 1)));
    if (updateVerifiedWorktreeCleanup(teamId, taskId, previous, next, true))
        queueMergedRemoval(teamId, taskId);
}

void TeamCoordinator::pollVerifiedWorktreeCleanup(qint64 teamId, const QString& taskId) {
    const Team* team = this->team(teamId);
    const Task* task = team ? team->task(taskId) : nullptr;
    if (!task || task->state != state::done)
        return;
    QJsonObject intent = task->mergedWorktreeCleanup;
    const auto status = intent.value("state").toString();
    if (status != "queued" && status != "agent" && status != "ready" && status != "removing")
        return;
    const auto scope = taskScope(*team, *task);
    const QString path = task->worktree;
    const QString key = QString::number(teamId) + '/' + taskId;
    if (cleanupJournalWaiting_.contains(key) ||
        cleanupJournalFailures_.value(key) > maxJournalRetries)
        return;
    const auto later = [this, teamId, taskId] {
        auto& waiting = mergedRemovals_[teamId];
        if (!waiting.contains(taskId))
            waiting.append(taskId);
        if (cleanupPolls_.contains(teamId))
            return;
        cleanupPolls_.insert(teamId);
        QTimer::singleShot(pollMs, this, [this, teamId] {
            cleanupPolls_.remove(teamId);
            removeMergedWorktrees(teamId);
        });
    };
    if (worktreeRemovals_.contains(path)) {
        later();
        return;
    }
    if (intent.value("path") != path || intent.value("repository") != scope.repository ||
        intent.value("integration_branch") != scope.integrationBranch ||
        intent.value("pull_request") != task->pullRequest ||
        intent.value("accepted_head") != task->headCommit ||
        intent.value("accepted_branch") != task->branch ||
        intent.value("identity").toString().isEmpty()) {
        finishVerifiedWorktreeCleanup(
            teamId, taskId, QStringLiteral("kept"),
            QStringLiteral("The verified worktree is no longer available."));
        return;
    }
    const bool moving = std::ranges::any_of(
        team->relocations, [&path](const Relocation& move) { return move.from == path; });
    const QString busy = host_->conversationRunningIn(path);
    if (moving || !busy.isEmpty()) {
        auto waiting = intent;
        waiting.insert("reason", moving ? QStringLiteral("A conversation move is pending.") : busy);
        if (waiting != intent)
            (void)updateVerifiedWorktreeCleanup(teamId, taskId, intent, waiting);
        later();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (intent.value("retry_at").toInteger() > now) {
        later();
        return;
    }
    const QFileInfo checkout(path);
    if (!checkout.exists() && !checkout.isSymLink() && !intent.value("reconcile_only").toBool()) {
        auto next = intent;
        next.insert("state", "ready");
        next.insert("reconcile_only", true);
        if (!updateVerifiedWorktreeCleanup(teamId, taskId, intent, next)) {
            later();
            return;
        }
        intent = next;
    }
    if (intent.value("state") == "ready" || intent.value("state") == "removing") {
        if (const auto refusal = removalRefusal(teamId, taskId, QStringLiteral("daemon"))) {
            finishVerifiedWorktreeCleanup(teamId, taskId, QStringLiteral("kept"), refusal->message);
            return;
        }
        cleanupWorktrees(teamId, {taskId}, QStringLiteral("daemon"),
                         [](const std::optional<TeamError>&, const QJsonObject&) {});
        return;
    }
    if (cleanupAgents_.contains(key))
        return;
    if (status == "queued") {
        if (host_->cleanupWorktreeIdentity(path) != intent.value("identity").toString()) {
            finishVerifiedWorktreeCleanup(
                teamId, taskId, QStringLiteral("kept"),
                QStringLiteral("The verified checkout registration changed."));
            return;
        }
        const auto previous = intent;
        intent.insert("state", "agent");
        intent.insert("attempt", previous.value("attempt").toInt() + 1);
        if (!updateVerifiedWorktreeCleanup(teamId, taskId, previous, intent)) {
            later();
            return;
        }
    }
    cleanupAgents_.insert(key);
    const QString registration =
        QString::fromLatin1(QCryptographicHash::hash(intent.value("identity").toString().toUtf8(),
                                                     QCryptographicHash::Sha256)
                                .toHex());
    const QString requestKey = QStringLiteral("verified-cleanup/%1/%2/%3/%4")
                                   .arg(key, intent.value("merge_commit").toString(), registration,
                                        QString::number(intent.value("attempt").toInt()));
    host_->pollCleanupAgent(
        requestKey, intent,
        [self = QPointer<TeamCoordinator>(this), teamId, taskId, intent] {
            const Team* board = self ? self->team(teamId) : nullptr;
            const Task* task = board ? board->task(taskId) : nullptr;
            return task && task->state == state::done && task->mergedWorktreeCleanup == intent;
        },
        [self = QPointer<TeamCoordinator>(this), teamId, taskId, key, intent,
         later](const QString& result, const QString& detail) {
            if (!self)
                return;
            self->cleanupAgents_.remove(key);
            auto next = intent;
            if (result == "running") {
                later();
                return;
            }
            if (result == "completed") {
                next.insert("state", "ready");
                next.remove("reason");
                next.remove("retry_at");
            } else if (result == "capacity") {
                // Admission did not create a job. Preserve its request key and model slot.
                next.insert("reason", detail);
                next.insert("retry_at", QDateTime::currentMSecsSinceEpoch() + 5000);
            } else {
                const int attempt = intent.value("attempt").toInt();
                const bool retry = result == "retry" && attempt < maxAttempts;
                next.insert("state", retry ? "queued" : "kept");
                next.insert("reason", detail);
                if (retry)
                    next.insert("retry_at",
                                QDateTime::currentMSecsSinceEpoch() + (5000LL << (attempt - 1)));
            }
            if (!self->updateVerifiedWorktreeCleanup(teamId, taskId, intent, next, true))
                return;
            if (next.value("state") != "kept")
                later();
        });
}

} // namespace faifocode::daemon::teams
