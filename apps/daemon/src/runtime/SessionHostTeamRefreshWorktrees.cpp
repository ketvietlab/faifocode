// teams.refresh_worktrees/1 (ADR 2026-12-28): a refresh that first removes the worktrees the
// user ticked. Everything that refuses the refresh is asked before anything is removed; the team
// takes no new work until the round is closed.
#include "agents/AgentBroker.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>

namespace faifocode::daemon {

struct SessionHost::RefreshRun final {
    qint64 teamId{0};
    QString messageId;
    QJsonObject payload;
    QJsonArray selected; // {path, mark} still to remove
    QJsonArray removed;
    QJsonArray kept;
    // Every delivery of the command that waits for its answer.
    QList<CommandCallback> done;
};

namespace {

QJsonObject refusedRefresh(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QString canonicalFolder(const QString& path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? path : canonical);
}

} // namespace

// What a team deletion lists, with what a refresh keeps as well: the team and its members live
// on, so only the worktree of work that is done may go.
QList<SessionHost::LeftWorktree> SessionHost::refreshWorktrees(const qint64 teamId) const {
    QList<LeftWorktree> entries = leftWorktrees(teamId);
    const teams::Team* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team)
        return entries;
    const teams::Member* leader = team->memberWithRole(teams::role::leader);
    for (LeftWorktree& entry : entries) {
        if (!entry.blocked.isEmpty())
            continue;
        const auto open = std::ranges::find_if(team->tasks, [&entry](const teams::Task& task) {
            return task.state != teams::state::done && !task.worktree.isEmpty() &&
                   canonicalFolder(task.worktree) == entry.path;
        });
        if (open != team->tasks.cend())
            entry.blocked = QStringLiteral("%1 is not done; its worktree stays.").arg(open->id);
        else if (entry.taskId.isEmpty())
            entry.blocked = QStringLiteral("A team member’s own checkout stays.");
        else if (leader && entry.sessions.contains(leader->sessionId))
            entry.blocked = QStringLiteral("The leader works in it.");
    }
    return entries;
}

void SessionHost::refreshTeamRemovingWorktrees(const QJsonObject& request, CommandCallback done) {
    const QString messageId = request.value(QStringLiteral("message_id")).toString();
    if (const QJsonObject cached = journal_->commandResult(messageId); !cached.isEmpty())
        return done(cached);
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    if (const auto running = refreshRuns_.value(teamId)) {
        if (running->messageId != messageId)
            return done(refusedRefresh(QStringLiteral("team_busy"),
                                       QStringLiteral("The team is being refreshed.")));
        running->done.append(std::move(done));
        return;
    }
    if (!teams_ || !teams_->isLoaded())
        return done(refusedRefresh(QStringLiteral("teams_unavailable"),
                                   QStringLiteral("The teams could not be read. Try again.")));
    if (const auto closing = teamClosingRefusal(QStringLiteral("team.refresh"), payload))
        return done(*closing);
    if (updateHeld_)
        return done(heldForUpdateError());
    const QJsonValue listed = payload.value(QStringLiteral("worktrees"));
    const QJsonArray selected = listed.toArray();
    const bool wellFormed = listed.isArray() && std::ranges::all_of(selected, [](const auto& row) {
                                const QJsonObject one = row.toObject();
                                return !one.value(QStringLiteral("path")).toString().isEmpty() &&
                                       one.value(QStringLiteral("mark")).isString();
                            });
    if (!wellFormed)
        return done(refusedRefresh(QStringLiteral("invalid_payload"),
                                   QStringLiteral("worktrees lists a path and a mark each.")));
    if (const QJsonObject refused = refreshRefusal(payload); !refused.isEmpty())
        return done(refused);
    auto run = std::make_shared<RefreshRun>();
    run->teamId = teamId;
    run->messageId = messageId;
    run->payload = payload;
    run->payload.remove(QStringLiteral("worktrees"));
    run->selected = selected;
    run->done.append(std::move(done));
    refreshRuns_.insert(teamId, run);
    teams_->holdForRefresh(teamId, true);
    removeForRefresh(run);
}

// One ticked worktree at a time, each read again as the team stands now.
void SessionHost::removeForRefresh(const std::shared_ptr<RefreshRun>& run) {
    while (!run->selected.isEmpty()) {
        const QJsonObject chosen = run->selected.takeAt(0).toObject();
        const QString path = chosen.value(QStringLiteral("path")).toString();
        const auto keep = [run, path](const QString& reason) {
            run->kept.append(
                QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("reason"), reason}});
        };
        const auto entries = refreshWorktrees(run->teamId);
        const auto entry = std::ranges::find_if(
            entries, [&path](const LeftWorktree& item) { return item.path == path; });
        if (entry == entries.cend()) {
            // Gone already, as after a restart midway: nothing left to do.
            if (QFileInfo::exists(path))
                keep(QStringLiteral("It is not a worktree of this team."));
            continue;
        }
        if (!entry->blocked.isEmpty()) {
            keep(entry->blocked);
            continue;
        }
        // An empty mark would take the unmarked removal; this one cannot match.
        QString mark = chosen.value(QStringLiteral("mark")).toString();
        if (mark.isEmpty())
            mark = QStringLiteral("unread");
        // Asked while the folder is there to be resolved.
        const QStringList tasks = teams_->tasksWorkingIn(run->teamId, path);
        removeTeamWorktree(entry->repository, path, {{QStringLiteral("mark"), mark}},
                           [this, run, path, keep, tasks](const QString& error) {
                               if (!error.isEmpty()) {
                                   keep(error);
                                   removeForRefresh(run);
                                   return;
                               }
                               run->removed.append(path);
                               teams_->forgetRemovedWorktree(run->teamId, tasks, path, [this, run] {
                                   removeForRefresh(run);
                               });
                           });
        return;
    }
    finishRefreshRun(run);
}

void SessionHost::finishRefreshRun(const std::shared_ptr<RefreshRun>& run) {
    refreshRuns_.remove(run->teamId);
    const QJsonObject worktrees{{QStringLiteral("removed"), run->removed},
                                {QStringLiteral("kept"), run->kept}};
    // The removals changed the team themselves: the revision was checked before them.
    if (const teams::Team* team = teams_->team(run->teamId))
        run->payload.insert(QStringLiteral("expected_revision"), team->revision);
    QJsonObject answer =
        refreshTeam(run->messageId, run->payload,
                    [&worktrees](const teams::Team&, const QJsonObject& refreshed) {
                        QJsonObject presented = refreshed;
                        presented.insert(QStringLiteral("worktrees"), worktrees);
                        return presented;
                    });
    if (!answer.value(QStringLiteral("ok")).toBool())
        answer.insert(QStringLiteral("worktrees"), worktrees);
    teams_->holdForRefresh(run->teamId, false);
    // What waited for the team is looked at again.
    agents_->resume();
    for (const CommandCallback& done : std::as_const(run->done))
        done(answer);
}

} // namespace faifocode::daemon
