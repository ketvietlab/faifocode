// ADR 0114 §10 (T-23): the removal of several done worktrees as one background run. The request
// answers at once; the worktrees then go one after another through removeWorktree, so each keeps
// every check a single removal has, while the host does the work off its event loop. What waits,
// what is being removed and what the last run did stay in memory, per team: the team page reads
// them again from team.storage.get, and a restarted daemon has no run that could hang.
#include "teams/TeamCoordinator.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

constexpr qsizetype maximumWorktrees = 200;

QJsonObject reason(const QString& taskId, const QString& key, const QString& text) {
    return {{QStringLiteral("task_id"), taskId}, {key, text}};
}

} // namespace

QJsonObject TeamCoordinator::cleanupJson(const qint64 teamId) const {
    const auto it = cleanups_.constFind(teamId);
    if (it == cleanups_.cend())
        return {{QStringLiteral("run"), 0},
                {QStringLiteral("active"), QJsonArray{}},
                {QStringLiteral("last"), QJsonValue::Null}};
    QJsonArray active;
    if (!it->removing.isEmpty())
        active.append(QJsonObject{{QStringLiteral("task_id"), it->removing},
                                  {QStringLiteral("state"), QStringLiteral("removing")}});
    for (const QString& taskId : it->waiting)
        active.append(QJsonObject{{QStringLiteral("task_id"), taskId},
                                  {QStringLiteral("state"), QStringLiteral("queued")}});
    return {{QStringLiteral("run"), it->run},
            {QStringLiteral("active"), active},
            {QStringLiteral("last"),
             it->last.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(it->last)}};
}

void TeamCoordinator::cleanupWorktrees(const qint64 teamId, const QStringList& taskIds,
                                       const QString& actor, CleanupAnswer done) {
    if (!team(teamId)) {
        done(TeamError{QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists.")},
             {});
        return;
    }
    // ADR 0140: the daemon queues the worktrees of merged work itself.
    const bool automatic = actor == QStringLiteral("daemon");
    if (actor != QStringLiteral("user") && !automatic) {
        done(TeamError{QStringLiteral("role_forbidden"),
                       QStringLiteral("Only you remove a worktree, from the team page.")},
             {});
        return;
    }
    QStringList ids;
    for (const QString& id : taskIds)
        if (!id.trimmed().isEmpty() && !ids.contains(id.trimmed()))
            ids.append(id.trimmed());
    if (ids.isEmpty() || ids.size() > maximumWorktrees) {
        done(TeamError{QStringLiteral("invalid_payload"),
                       QStringLiteral("Name one to %1 worktrees to remove.").arg(maximumWorktrees)},
             {});
        return;
    }
    Cleanup& cleanup = cleanups_[teamId];
    // A run that finished is replaced by the next, and its summary with it.
    if (cleanup.removing.isEmpty() && cleanup.waiting.isEmpty()) {
        cleanup = {};
        // Run numbers only grow, also across a restart (they start from the clock), so a
        // desktop that dismissed an older run never hides the summary of a later one.
        cleanup.run = cleanupRuns_ =
            std::max(cleanupRuns_ + 1, QDateTime::currentMSecsSinceEpoch());
    }
    for (const QString& id : ids) {
        if (cleanup.removing == id || cleanup.waiting.contains(id))
            continue;
        if (const auto refused = removalRefusal(teamId, id, actor)) {
            cleanup.kept.append({.taskId = id, .text = refused->message});
            continue;
        }
        cleanup.waiting.append(id);
        if (automatic)
            cleanup.automatic.insert(id);
    }
    if (cleanup.waiting.isEmpty() && cleanup.removing.isEmpty()) {
        // Every one was refused: there is nothing to wait for.
        finishCleanup(teamId);
        done(std::nullopt, cleanupJson(teamId));
        return;
    }
    emit storageChanged(teamId);
    // The first removal starts before the answer, so the answer says which is being removed.
    pumpCleanup(teamId);
    done(std::nullopt, cleanupJson(teamId));
}

// Starts the next removal when none runs; the one that ends starts the one after it.
void TeamCoordinator::pumpCleanup(const qint64 teamId) {
    auto it = cleanups_.find(teamId);
    if (it == cleanups_.end() || !it->removing.isEmpty())
        return;
    if (!team(teamId)) {
        cleanups_.erase(it);
        return;
    }
    while (!it->waiting.isEmpty()) {
        const QString taskId = it->waiting.takeFirst();
        const QString actor =
            it->automatic.remove(taskId) ? QStringLiteral("daemon") : QStringLiteral("user");
        // At its turn: a conversation may have started in the folder since it was asked for.
        if (const auto refused = removalRefusal(teamId, taskId, actor)) {
            it->kept.append({.taskId = taskId, .text = refused->message});
            if (actor == QStringLiteral("daemon")) {
                if (const Task* task = team(teamId)->task(taskId);
                    task && !host_->conversationRunningIn(task->worktree).isEmpty())
                    queueMergedRemoval(teamId, taskId);
                else
                    finishVerifiedWorktreeCleanup(teamId, taskId, QStringLiteral("kept"),
                                                  refused->message);
            }
            continue;
        }
        const Task* task = team(teamId)->task(taskId);
        const qint64 bytes = worktreeSizes_.value(task->worktree, -1);
        it->removing = taskId;
        emit storageChanged(teamId);
        removeWorktree(teamId, taskId, actor,
                       [guard = QPointer<TeamCoordinator>(this), teamId, taskId, bytes,
                        actor](const TeamResult& result, const QString& note) {
                           if (!guard)
                               return;
                           auto now = guard->cleanups_.find(teamId);
                           if (now == guard->cleanups_.end())
                               return;
                           now->removing.clear();
                           if (result.ok())
                               now->removed.append(
                                   {.taskId = taskId, .text = note, .bytes = bytes});
                           else
                               now->kept.append({.taskId = taskId, .text = result.error->message});
                           if (!result.ok() && actor == QStringLiteral("daemon"))
                               guard->verifiedWorktreeRemovalFailed(teamId, taskId, *result.error);
                           guard->pumpCleanup(teamId);
                       });
        return;
    }
    finishCleanup(teamId);
}

void TeamCoordinator::finishCleanup(const qint64 teamId) {
    auto it = cleanups_.find(teamId);
    if (it == cleanups_.end())
        return;
    QJsonArray removed;
    QJsonArray notes;
    QJsonArray kept;
    qint64 freed = 0;
    bool exact = true;
    for (const CleanupItem& item : std::as_const(it->removed)) {
        removed.append(QJsonObject{{QStringLiteral("task_id"), item.taskId},
                                   {QStringLiteral("size_bytes"),
                                    item.bytes >= 0 ? QJsonValue(item.bytes) : QJsonValue()}});
        if (item.bytes >= 0)
            freed += item.bytes;
        else
            exact = false;
        if (!item.text.isEmpty())
            notes.append(reason(item.taskId, QStringLiteral("note"), item.text));
    }
    for (const CleanupItem& item : std::as_const(it->kept))
        kept.append(reason(item.taskId, QStringLiteral("reason"), item.text));
    it->last = {{QStringLiteral("run"), it->run},
                {QStringLiteral("removed"), removed},
                {QStringLiteral("kept"), kept},
                {QStringLiteral("notes"), notes},
                {QStringLiteral("freed_bytes"), freed},
                {QStringLiteral("freed_exact"), exact},
                {QStringLiteral("finished_at"),
                 QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    it->removed.clear();
    it->kept.clear();
    emit storageChanged(teamId);
}

// ADR 0140: a task's worktree outlives its pull request's review and goes once the work is
// merged. The removal waits while a conversation runs a turn in the folder or a move out of it
// is pending, and is asked again at the team's next pull request check; then it goes through
// the cleanup run and every check a removal the user asks for has. A daemon that restarts
// forgets what waits: the team page still offers those worktrees.
void TeamCoordinator::queueMergedRemoval(const qint64 teamId, const QString& taskId) {
    QStringList& waiting = mergedRemovals_[teamId];
    if (!waiting.contains(taskId))
        waiting.append(taskId);
    // After the change that made the task done is stored.
    QTimer::singleShot(0, this, [guard = QPointer<TeamCoordinator>(this), teamId] {
        if (guard)
            guard->removeMergedWorktrees(teamId);
    });
}

void TeamCoordinator::removeMergedWorktrees(const qint64 teamId) {
    const auto it = mergedRemovals_.find(teamId);
    if (it == mergedRemovals_.end())
        return;
    const Team* team = this->team(teamId);
    if (!team) {
        mergedRemovals_.erase(it);
        return;
    }
    QStringList ready;
    QStringList still;
    QStringList verified;
    for (const QString& taskId : std::as_const(*it)) {
        const Task* task = team->task(taskId);
        if (task && !task->mergedWorktreeCleanup.isEmpty()) {
            verified.append(taskId);
            continue;
        }
        // A task that is not done (its change was not stored) or has no folder: nothing to do.
        if (!task || task->state != state::done || task->worktree.isEmpty() ||
            !QFileInfo(task->worktree).isDir())
            continue;
        const QString path = task->worktree;
        const bool moving = std::ranges::any_of(
            team->relocations, [&path](const Relocation& move) { return move.from == path; });
        if (moving || worktreeRemovals_.contains(path) ||
            !host_->conversationRunningIn(path).isEmpty()) {
            still.append(taskId);
            continue;
        }
        ready.append(taskId);
    }
    if (still.isEmpty())
        mergedRemovals_.erase(it);
    else
        *it = still;
    for (const QString& taskId : std::as_const(verified))
        pollVerifiedWorktreeCleanup(teamId, taskId);
    for (qsizetype start = 0; start < ready.size(); start += maximumWorktrees)
        cleanupWorktrees(teamId, ready.mid(start, maximumWorktrees), QStringLiteral("daemon"),
                         [](const std::optional<TeamError>&, const QJsonObject&) {});
}

} // namespace faifocode::daemon::teams
