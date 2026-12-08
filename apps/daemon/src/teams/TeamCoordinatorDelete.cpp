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
    DeleteAnswer done;
};

void TeamCoordinator::removeWithWorktrees(const qint64 teamId, DeleteAnswer done) {
    const Team* team = this->team(teamId);
    if (!team) {
        done(TeamError{QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists.")},
             {});
        return;
    }
    auto run = std::make_shared<DeleteRun>();
    run->done = std::move(done);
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
        run->waiting.append(task->id);
    }
    continueDelete(teamId, run);
}

void TeamCoordinator::continueDelete(const qint64 teamId, const std::shared_ptr<DeleteRun>& run) {
    if (run->waiting.isEmpty()) {
        const QJsonObject worktrees{{QStringLiteral("removed"), run->removed},
                                    {QStringLiteral("kept"), run->kept},
                                    {QStringLiteral("notes"), run->notes}};
        run->done(remove(teamId), worktrees);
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
