// ADR 0114 §10: the disk under a team's worktrees, and the removal of a done task's worktree.
// Both are the user's, from the desktop's team page; the leader reaches the removal of merged
// work alone, through team_task_cleanup (ADR 0140). Nothing here pauses a team or removes a
// worktree on its own.
#include "teams/TeamCoordinator.h"
#include "teams/TeamRounds.h"
#include "teams/TeamWorkplaces.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <memory>

namespace faifocode::daemon::teams {
namespace {

TeamError notRemoved(const QString& message) {
    return {QStringLiteral("worktree_not_removed"), message};
}

QString canonical(const QString& path) {
    const QString resolved = QFileInfo(path).canonicalFilePath();
    return resolved.isEmpty() ? QDir::cleanPath(path) : resolved;
}

} // namespace

namespace storage {
QString level(const std::optional<qint64> freeBytes) {
    if (!freeBytes)
        return {};
    if (*freeBytes < stopBytes)
        return QStringLiteral("stop");
    if (*freeBytes < warnBytes)
        return QStringLiteral("low");
    return {};
}

QString busy(const QString& state, const bool idle, const bool approvalsPending) {
    if (approvalsPending)
        return QStringLiteral("waits for your approval");
    if (state == QStringLiteral("waiting_for_input"))
        return QStringLiteral("waits for your answer");
    if (!idle)
        return QStringLiteral("is running a turn");
    return {};
}
} // namespace storage

QList<const Task*> TeamCoordinator::doneWorktrees(const Team& team) {
    QList<const Task*> done;
    for (const Task& task : team.tasks)
        // T-90: never the main checkout of the repository the task worked in.
        if (task.state == state::done && !task.worktree.isEmpty() &&
            QFileInfo(task.worktree).isDir() &&
            canonical(task.worktree) != canonical(taskScope(team, task).repository))
            done.append(&task);
    return done;
}

void TeamCoordinator::storage(const qint64 teamId, StorageAnswer done) {
    const Team* team = this->team(teamId);
    if (!team) {
        done(TeamError{QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists.")},
             {});
        return;
    }
    // Only a worktree not measured yet is walked; the free space is read every time.
    QStringList unmeasured;
    for (const Task* task : doneWorktrees(*team))
        if (!worktreeSizes_.contains(task->worktree))
            unmeasured.append(task->worktree);
    host_->askStorage(
        team->repository, unmeasured,
        [guard = QPointer<TeamCoordinator>(this), teamId,
         done = std::move(done)](StorageFacts facts) {
            if (guard)
                for (auto size = facts.sizes.cbegin(); size != facts.sizes.cend(); ++size)
                    guard->worktreeSizes_.insert(size.key(), size.value());
            const Team* now = guard ? guard->team(teamId) : nullptr;
            if (!now) {
                done(TeamError{QStringLiteral("team_not_found"),
                               QStringLiteral("The team no longer exists.")},
                     {});
                return;
            }
            QJsonArray worktrees;
            const auto cleanup = guard->cleanups_.constFind(teamId);
            for (const Task* task : doneWorktrees(*now)) {
                const auto size = guard->worktreeSizes_.constFind(task->worktree);
                QJsonObject entry{
                    {QStringLiteral("task_id"), task->id},
                    {QStringLiteral("title"), task->title},
                    {QStringLiteral("branch"), task->branch},
                    {QStringLiteral("path"), task->worktree},
                    {QStringLiteral("size_bytes"),
                     size == guard->worktreeSizes_.cend() ? QJsonValue() : QJsonValue(*size)}};
                // T-23: the row of a worktree a cleanup holds; clients without it ignore this.
                if (cleanup != guard->cleanups_.cend()) {
                    if (cleanup->removing == task->id)
                        entry.insert(QStringLiteral("removal"), QStringLiteral("removing"));
                    else if (cleanup->waiting.contains(task->id))
                        entry.insert(QStringLiteral("removal"), QStringLiteral("queued"));
                }
                worktrees.append(entry);
            }
            done(std::nullopt,
                 QJsonObject{{QStringLiteral("free_bytes"),
                              facts.freeBytes ? QJsonValue(*facts.freeBytes) : QJsonValue()},
                             {QStringLiteral("level"), storage::level(facts.freeBytes)},
                             {QStringLiteral("warn_bytes"), storage::warnBytes},
                             {QStringLiteral("stop_bytes"), storage::stopBytes},
                             {QStringLiteral("worktrees"), worktrees},
                             {QStringLiteral("cleanup"), guard->cleanupJson(teamId)}});
        });
}

// Why a done task's worktree is not removed now, or nothing when it may be. Run again when a
// queued removal comes to its turn, as the state it saw may have changed since.
std::optional<TeamError> TeamCoordinator::removalRefusal(const qint64 teamId, const QString& taskId,
                                                         const QString& actor) const {
    const Team* team = this->team(teamId);
    if (!team)
        return TeamError{QStringLiteral("team_not_found"),
                         QStringLiteral("The team no longer exists.")};
    // The daemon serves team.* only to the desktop; this keeps any other caller out as well.
    // ADR 0140: the leader removes the worktrees of merged work, never another one.
    const bool byLeader = actor != QStringLiteral("user");
    if (byLeader && !isLeader(*team, actor))
        return TeamError{QStringLiteral("role_forbidden"),
                         QStringLiteral("Only you remove a worktree, from the team page.")};
    const Task* task = team->task(taskId);
    if (!task)
        return TeamError{QStringLiteral("task_not_found"),
                         QStringLiteral("There is no task %1.").arg(taskId)};
    if (task->state != state::done)
        return notRemoved(
            QStringLiteral("%1 is not done; only a done task's worktree is removed.").arg(taskId));
    const QString path = task->worktree;
    const QJsonObject verified = task->mergedWorktreeCleanup;
    if (byLeader && verified.isEmpty())
        return TeamError{QStringLiteral("role_forbidden"),
                         QStringLiteral("%1 was not closed by a merge FaifoCode verified; only the "
                                        "user removes its worktree, from the team page.")
                             .arg(taskId)};
    if (byLeader &&
        (verified.value("path") != path || verified.value("accepted_head") != task->headCommit ||
         verified.value("accepted_branch") != task->branch ||
         verified.value("pull_request") != task->pullRequest ||
         verified.value("repository") != taskScope(*team, *task).repository ||
         verified.value("integration_branch") != taskScope(*team, *task).integrationBranch))
        return notRemoved(
            QStringLiteral("The task no longer matches the verified merge and worktree."));
    // T-90: the worktree belongs to the repository the task worked in.
    const QString repository = taskScope(*team, *task).repository;
    // The folder of a verified merge can be gone already: Git's registration then goes, too.
    const QFileInfo checkout(path);
    const bool gone = byLeader && !checkout.exists() && !checkout.isSymLink();
    if (path.isEmpty() || (!checkout.isDir() && !gone))
        return notRemoved(QStringLiteral("%1 has no worktree on disk.").arg(taskId));
    if (canonical(path) == canonical(repository))
        return notRemoved(QStringLiteral("%1 is the repository's main checkout, which is "
                                         "never removed.")
                              .arg(path));
    if (const QString busy = host_->conversationRunningIn(path); !busy.isEmpty())
        return notRemoved(
            QStringLiteral("%1 in %2. Remove the worktree once it is idle.").arg(busy, path));
    if (worktreeRemovals_.contains(path))
        return notRemoved(QStringLiteral("%1 is being removed already.").arg(path));
    // An open task in the same folder has work that is not merged.
    const QString folder = canonical(path);
    for (const Team& board : teams_)
        for (const Task& other : board.tasks)
            if ((board.id != teamId || other.id != taskId) && other.state != state::done &&
                !other.worktree.isEmpty() && canonical(other.worktree) == folder)
                return notRemoved(
                    QStringLiteral("%1 also works in %2 and is not done.").arg(other.id, path));
    // ADR 0140: what others use in it would go with it. The user, who sees the folder, decides.
    if (!byLeader)
        return std::nullopt;
    places::Request others;
    protectPlaces(teamId, taskId, others);
    const auto isInside = [&](const QString& place) {
        return QFileInfo::exists(place) &&
               (canonical(place) + QLatin1Char('/')).startsWith(folder + QLatin1Char('/'));
    };
    for (auto place = others.inUse.cbegin(); place != others.inUse.cend(); ++place)
        if (isInside(place.key()))
            return notRemoved(QStringLiteral("%1 also works in %2 and is not done.")
                                  .arg(place.value(), place.key()));
    for (auto place = others.shared.cbegin(); place != others.shared.cend(); ++place)
        if (isInside(place.key()))
            return notRemoved(
                QStringLiteral("%1 is there, which is reported as shared with other work.")
                    .arg(place.value()));
    return std::nullopt;
}

void TeamCoordinator::removeWorktree(const qint64 teamId, const QString& taskId,
                                     const QString& actor, RemovalAnswer done) {
    if (const auto refused = removalRefusal(teamId, taskId, actor)) {
        done({.error = *refused, .teamId = teamId}, {});
        return;
    }
    const Team* team = this->team(teamId);
    const Task* task = team->task(taskId);
    const QString path = task->worktree;
    const QString repository = taskScope(*team, *task).repository;
    auto cleanup = task->mergedWorktreeCleanup;
    const bool byLeader = actor != QStringLiteral("user");
    if (byLeader) {
        const auto before = cleanup;
        // Recorded first: a daemon that stops here finds the task again and finishes it when
        // the leader asks.
        cleanup.insert("state", "removing");
        for (const auto key : {"reason", "at", "by"})
            cleanup.remove(key);
        if (!updateMergedWorktree(teamId, taskId, before, cleanup)) {
            done({.error = TeamError{"journal_error", "The cleanup could not be recorded."},
                  .teamId = teamId},
                 {});
            return;
        }
    }
    worktreeRemovals_.insert(path);
    auto onRemoved = [guard = QPointer<TeamCoordinator>(this), teamId, taskId, path, actor,
                      done = std::move(done)](const QString& error) {
        if (!guard)
            return;
        if (!error.isEmpty()) {
            guard->worktreeRemovals_.remove(path);
            done({.error = notRemoved(error), .teamId = teamId}, {});
            return;
        }
        guard->worktreeSizes_.remove(path);
        guard->worktreeRemoved(
            teamId, taskId, path, actor,
            [guard, path, done = std::move(done)](const TeamResult& result, const QString& note) {
                if (guard)
                    guard->worktreeRemovals_.remove(path);
                done(result, note);
            });
    };
    const QFileInfo checkout(path);
    if (byLeader) {
        auto request = cleanup;
        request.insert("reconcile_only", !checkout.exists() && !checkout.isSymLink());
        host_->askRemoveVerifiedWorktree(repository, path, request, std::move(onRemoved));
    } else
        host_->askRemoveWorktree(repository, path, std::move(onRemoved));
}

QStringList TeamCoordinator::tasksWorkingIn(const qint64 teamId, const QString& path) const {
    QStringList found;
    if (const Team* team = this->team(teamId))
        for (const Task& task : team->tasks)
            if (!task.worktree.isEmpty() && canonical(task.worktree) == path)
                found.append(task.id);
    return found;
}

void TeamCoordinator::forgetRemovedWorktree(const qint64 teamId, QStringList taskIds,
                                            const QString& path, std::function<void()> done) {
    const QString taskId = taskIds.isEmpty() ? QString{} : taskIds.takeFirst();
    const Team* team = this->team(teamId);
    const Task* task = team && !taskId.isEmpty() ? team->task(taskId) : nullptr;
    // As the task and its conversations name it, which the removed folder no longer resolves.
    worktreeRemoved(teamId, taskId, task ? task->worktree : path, QStringLiteral("user"),
                    [guard = QPointer<TeamCoordinator>(this), teamId, taskIds, path,
                     done = std::move(done)](const TeamResult&, const QString&) {
                        if (!guard)
                            return;
                        // Another task may have worked in the same folder.
                        if (!taskIds.isEmpty())
                            guard->forgetRemovedWorktree(teamId, taskIds, path, done);
                        else
                            done();
                    });
}

QStringList TeamCoordinator::tasksFreedByRemoving(const qint64 teamId, const QString& path) const {
    const Team* team = this->team(teamId);
    if (!team)
        return {};
    Team without = *team;
    for (Task& task : without.tasks)
        if (!task.worktree.isEmpty() && canonical(task.worktree) == path) {
            const QString worktree = task.worktree;
            task.worktree.clear();
            workplaces::worktreeRemoved(task, worktree, QStringLiteral("user"));
        }
    QStringList freed;
    const auto stayed = rounds::split(*team).stayingTasks;
    const auto stays = rounds::split(without).stayingTasks;
    for (const auto& [id, reason] : stayed)
        if (std::ranges::none_of(stays, [&id](const auto& row) { return row.first == id; }))
            freed.append(id);
    return freed;
}

// The folder is gone. An idle conversation still in it, such as the developer of the team's
// last task, is moved to the main checkout; the task forgets the worktree once every move has
// answered, and its history says what happened to each conversation.
void TeamCoordinator::worktreeRemoved(const qint64 teamId, const QString& taskId,
                                      const QString& path, const QString& actor,
                                      RemovalAnswer done) {
    const Team* team = this->team(teamId);
    if (!team) {
        done({.error = std::nullopt, .teamId = teamId}, {});
        return;
    }
    struct Moves final {
        int waiting{0};
        QStringList moved;
        QStringList stayed;
    };
    // T-90: the main checkout of the repository the task worked in.
    const Task* task = team->task(taskId);
    const QString home = task ? taskScope(*team, *task).repository : team->repository;
    const QList<FolderConversation> inFolder = host_->conversationsIn(path);
    auto moves = std::make_shared<Moves>();
    moves->waiting = static_cast<int>(inFolder.size());
    const QJsonObject dispatch =
        actor != QStringLiteral("user") && task ? task->mergedWorktreeCleanup : QJsonObject{};
    const auto finish = [guard = QPointer<TeamCoordinator>(this), teamId, taskId, path, moves,
                         actor, dispatch, done = std::move(done)] {
        if (!guard)
            return;
        guard->recordWorktreeRemoval(teamId, taskId, path, actor, dispatch, moves->moved,
                                     moves->stayed, done);
    };
    if (inFolder.isEmpty()) {
        finish();
        return;
    }
    for (const FolderConversation& conversation : inFolder) {
        const QString name = QStringLiteral("“%1”").arg(
            conversation.title.isEmpty() ? conversation.sessionId : conversation.title);
        host_->askPointConversationAt(
            conversation.sessionId, home, [moves, name, finish](const QString& error) {
                if (error.isEmpty())
                    moves->moved.append(name);
                else
                    moves->stayed.append(QStringLiteral("%1 (%2)").arg(name, error));
                if (--moves->waiting == 0)
                    finish();
            });
    }
}

void TeamCoordinator::recordWorktreeRemoval(qint64 teamId, const QString& taskId,
                                            const QString& path, const QString& actor,
                                            const QJsonObject& dispatch, const QStringList& moved,
                                            const QStringList& stayed, RemovalAnswer done) {
    Team* now = mutableTeam(teamId);
    if (!now) {
        done({.error = std::nullopt, .teamId = teamId}, {});
        return;
    }
    // Snapshot before taking a mutable task pointer so QList detaches on lookup.
    const Team before = *now;
    Task* removed = now->task(taskId);
    const QString note =
        stayed.isEmpty()
            ? QString{}
            : QStringLiteral("%1 could not be moved to the main checkout and still points at "
                             "the removed folder. Open it on another folder before its next "
                             "turn.")
                  .arg(stayed.join(QStringLiteral("; ")));
    if (!removed || removed->worktree != path ||
        (!dispatch.isEmpty() && removed->mergedWorktreeCleanup != dispatch)) {
        done({.error = std::nullopt, .teamId = teamId}, note);
        return;
    }
    const QFileInfo checkout(path);
    if (!dispatch.isEmpty() && (checkout.exists() || checkout.isSymLink())) {
        // A receipt for the deleted registration cannot finalize a replacement checkout.
        const auto reason = QStringLiteral("The removed checkout path has been reused.");
        auto kept = dispatch;
        kept.insert("state", "kept");
        kept.insert("reason", reason);
        (void)updateMergedWorktree(teamId, taskId, dispatch, kept);
        done({.error = TeamError{"worktree_path_reused", reason}, .teamId = teamId}, {});
        return;
    }
    removed->worktree.clear();
    workplaces::worktreeRemoved(*removed, path, actor);
    if (!removed->mergedWorktreeCleanup.isEmpty()) {
        removed->mergedWorktreeCleanup.insert(QStringLiteral("state"), QStringLiteral("removed"));
        removed->mergedWorktreeCleanup.remove(QStringLiteral("reason"));
        removed->mergedWorktreeCleanup.insert(
            QStringLiteral("at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        removed->mergedWorktreeCleanup.insert(QStringLiteral("by"), actor);
    }
    const bool byLeader = actor != QStringLiteral("user");
    QString text =
        (byLeader
             ? say(now->language, QT_TRANSLATE_NOOP("Team", "The leader removed the worktree %1: "
                                                            "the task's work is merged."))
             : say(now->language, QT_TRANSLATE_NOOP("Team", "You removed the worktree %1.")))
            .arg(path);
    if (!moved.isEmpty())
        text += QLatin1Char(' ') +
                (moved.size() == 1
                     ? say(now->language,
                           QT_TRANSLATE_NOOP("Team", "%1 now works in the main checkout."))
                     : say(now->language,
                           QT_TRANSLATE_NOOP("Team", "%1 now work in the main checkout.")))
                    .arg(moved.join(QStringLiteral(", ")));
    if (!note.isEmpty())
        text += QLatin1Char(' ') + note;
    const QJsonObject data{{QStringLiteral("path"), path},
                           {QStringLiteral("moved"), QJsonArray::fromStringList(moved)},
                           {QStringLiteral("not_moved"), QJsonArray::fromStringList(stayed)}};
    addHistory(*removed, actor, QStringLiteral("worktree_removed"), text, data);
    // The leader has it as the answer of its own call; its next digest does not repeat it.
    const QList<Update> updates =
        byLeader ? QList<Update>{}
                 : QList<Update>{{.kind = QStringLiteral("worktree_removed"),
                                  .text = QStringLiteral("%1: %2").arg(taskId, text),
                                  .taskId = taskId,
                                  .actionable = false,
                                  .data = data}};
    const auto failed = commit(*now, before, actor, updates);
    done({.error = failed, .teamId = teamId}, note);
}

} // namespace faifocode::daemon::teams
