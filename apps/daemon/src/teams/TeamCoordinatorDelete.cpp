// ADR 0114 §10 (T-10): deleting a team with the worktrees of its done tasks. The worktrees go
// first, one after another through removeWorktree, so each keeps every check a single removal
// has and an idle conversation in one moves to the main checkout while the team still says
// whose it is. The team is deleted after the last one, whatever was kept.
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

QString canonical(const QString& path) {
    const QString resolved = QFileInfo(path).canonicalFilePath();
    return resolved.isEmpty() ? QDir::cleanPath(path) : resolved;
}

QJsonObject kept(const QString& path, const QString& reason) {
    return {{QStringLiteral("path"), path}, {QStringLiteral("reason"), reason}};
}

} // namespace

struct TeamCoordinator::DeleteRun final {
    QStringList waiting; // task ids
    QJsonArray removed;
    QJsonArray kept;
    QJsonArray notes;
    QList<QPair<QString, qint64>> conversations;
    DeleteAnswer done;
};

std::optional<TeamError> TeamCoordinator::deletionRefusal(const qint64 teamId) const {
    if (!team(teamId))
        return TeamError{QStringLiteral("team_not_found"),
                         QStringLiteral("The team no longer exists.")};
    if (planningMergeSubmissions_.contains(teamId))
        return TeamError{QStringLiteral("planning_conflict"),
                         QStringLiteral("Wait for the Planning merge to finish.")};
    return std::nullopt;
}

void TeamCoordinator::beginDeletion(const qint64 teamId) {
    const Team* team = this->team(teamId);
    if (!team)
        return;
    deleting_.insert(teamId);
    for (const QString& session : team->memberSessions())
        cancelWait(session);
    delete digestTimers_.take(teamId);
    delete stallTimers_.take(teamId);
}

// The team stayed: what it held goes out, and it is watched again.
void TeamCoordinator::endDeletion(const qint64 teamId) {
    if (!deleting_.remove(teamId) || !team(teamId))
        return;
    releaseHeld(teamId);
    scheduleOutbox();
    if (const auto* current = team(teamId);
        current && approvedSddHandoffRequest(*current).value("state") == "pending")
        emit approvedSddHandoffReady(teamId);
    scheduleDigest(teamId);
    watchForStall(teamId);
}

void TeamCoordinator::removeWithWorktrees(const qint64 teamId, DeleteAnswer done,
                                          const QList<QPair<QString, qint64>>& conversations,
                                          const QList<Unstopped>& unstopped) {
    const Team* team = this->team(teamId);
    if (!team) {
        done(TeamError{QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists.")},
             {});
        return;
    }
    auto run = std::make_shared<DeleteRun>();
    run->done = std::move(done);
    run->conversations = conversations;
    QSet<QString> seen;
    for (const Task* task : doneWorktrees(*team)) {
        const QString path = canonical(task->worktree);
        // Two done tasks in one worktree remove it once.
        if (seen.contains(path))
            continue;
        seen.insert(path);
        // An open task in the same folder has work that is not merged.
        const auto open = std::ranges::find_if(team->tasks, [&](const Task& other) {
            return other.state != state::done && !other.worktree.isEmpty() &&
                   canonical(other.worktree) == path;
        });
        if (open != team->tasks.cend()) {
            run->kept.append(kept(task->worktree, QStringLiteral("%1 also works in it and is not "
                                                                 "done.")
                                                      .arg(open->id)));
            continue;
        }
        // Never a folder from under a process that may still be writing to it.
        const auto writer = std::ranges::find_if(unstopped, [&](const Unstopped& member) {
            if (!member.worktree.isEmpty() && canonical(member.worktree) == path)
                return true;
            return std::ranges::any_of(team->tasks, [&](const Task& other) {
                return (other.owner == member.session || other.reviewer == member.session) &&
                       !other.worktree.isEmpty() && canonical(other.worktree) == path;
            });
        });
        if (writer != unstopped.cend()) {
            run->kept.append(
                kept(task->worktree, QStringLiteral("“%1” did not stop and may still be writing "
                                                    "in it.")
                                         .arg(writer->title)));
            continue;
        }
        run->waiting.append(task->id);
    }
    continueDelete(teamId, run);
}

void TeamCoordinator::continueDelete(const qint64 teamId, const std::shared_ptr<DeleteRun>& run) {
    if (run->waiting.isEmpty()) {
        const QJsonObject worktrees{{QStringLiteral("removed"), run->removed},
                                    {QStringLiteral("kept"), run->kept},
                                    {QStringLiteral("notes"), run->notes}};
        run->done(remove(teamId, run->conversations), worktrees);
        return;
    }
    const QString taskId = run->waiting.takeFirst();
    const Team* team = this->team(teamId);
    const Task* task = team ? team->task(taskId) : nullptr;
    const QString path = task ? task->worktree : QString{};
    removeWorktree(teamId, taskId, QStringLiteral("user"),
                   [guard = QPointer<TeamCoordinator>(this), teamId, run,
                    path](const TeamResult& result, const QString& note) {
                       if (!guard)
                           return;
                       if (result.ok())
                           run->removed.append(path);
                       else
                           run->kept.append(kept(path, result.error->message));
                       if (!note.isEmpty())
                           run->notes.append(note);
                       guard->continueDelete(teamId, run);
                   });
}

} // namespace faifocode::daemon::teams
