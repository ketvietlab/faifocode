// ADR 0114 §7: a member handed out of a task's worktree leaves it. T-32: the switch asks git
// off the daemon's thread through askPointConversationAt, as the outbox's switch does, and
// one conversation's switches run one after another, each deciding where to go once the one
// before it is stored.
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QPointer>
#include <QTimer>

#include <utility>

namespace faifocode::daemon::teams {

std::optional<QString> TeamCoordinator::relocationHome(const Team& team,
                                                       const Relocation& move) const {
    const QString from = QDir::cleanPath(move.from);
    const auto conversation = host_->teamConversation(move.session);
    // Settled without a move: the conversation is gone or stands elsewhere already, or the
    // task came back to this member.
    if (!team.member(move.session) || !conversation ||
        QDir::cleanPath(conversation->worktree) != from)
        return std::nullopt;
    // It goes to the task it works on, else to another task of its own, else to the
    // repository.
    QString home = team.repository;
    bool working = false;
    for (const Task& task : std::as_const(team.tasks)) {
        if (task.owner != move.session || task.state == state::done || task.worktree.isEmpty())
            continue;
        if (QDir::cleanPath(task.worktree) == from)
            return std::nullopt;
        if (!working && (task.state == state::inProgress || home == team.repository)) {
            home = task.worktree;
            working = task.state == state::inProgress;
        }
    }
    return home;
}

QString TeamCoordinator::taskWorktreeRepository(const QString& worktree) const {
    const QString path = QDir::cleanPath(worktree);
    for (const Team& team : teams_)
        for (const Task& task : team.tasks)
            if (!task.worktree.isEmpty() && QDir::cleanPath(task.worktree) == path)
                return taskScope(team, task).repository; // T-90: the task's own, if any.
    return {};
}

void TeamCoordinator::whenConversationFree(const QString& sessionId, std::function<void()> job) {
    if (auto it = conversationJobs_.find(sessionId); it != conversationJobs_.end()) {
        it->append(std::move(job));
        return;
    }
    conversationJobs_.insert(sessionId, {});
    job();
}

void TeamCoordinator::conversationFree(const QString& sessionId) {
    auto it = conversationJobs_.find(sessionId);
    if (it == conversationJobs_.end())
        return;
    if (it->isEmpty()) {
        conversationJobs_.erase(it);
        return;
    }
    const std::function<void()> next = it->takeFirst();
    next();
}

void TeamCoordinator::settleRelocations(const qint64 teamId, const QString& sessionId,
                                        PointDone done) {
    whenConversationFree(sessionId, [this, teamId, sessionId, done = std::move(done)] {
        settleStep(teamId, sessionId, [this, teamId, sessionId, done](const QString& waiting) {
            if (done)
                done(waiting);
            conversationFree(sessionId);
            // ADR 0140: a merged task's worktree may have waited for this move.
            if (mergedRemovals_.contains(teamId))
                QTimer::singleShot(0, this, [guard = QPointer<TeamCoordinator>(this), teamId] {
                    if (guard)
                        guard->removeMergedWorktrees(teamId);
                });
        });
    });
}

// Forgets the moves that are settled without a switch, then switches for the first one left.
// A switch that worked is forgotten and the rest is looked at again; one that failed stays
// stored, with the moves after it, and is tried again when the member's turn ends.
void TeamCoordinator::settleStep(const qint64 teamId, const QString& sessionId, PointDone done) {
    Team* team = mutableTeam(teamId);
    std::optional<Relocation> next;
    QString home;
    if (team && !team->relocations.isEmpty()) {
        QList<Relocation> kept;
        for (const Relocation& move : std::as_const(team->relocations)) {
            if (move.session != sessionId) {
                kept.append(move);
                continue;
            }
            const std::optional<QString> target = relocationHome(*team, move);
            if (!target)
                continue;
            kept.append(move);
            if (!next) {
                next = move;
                home = *target;
            }
        }
        if (kept.size() != team->relocations.size()) {
            const Team before = *team;
            team->relocations = kept;
            // A move that stays stored is tried again and found settled.
            if (commit(*team, before, QStringLiteral("daemon"), {}))
                qWarning("Unable to forget a settled move out of a handed-over worktree.");
        }
    }
    if (!next) {
        done({});
        return;
    }
    host_->askPointConversationAt(
        sessionId, home,
        [self = QPointer<TeamCoordinator>(this), teamId, sessionId, move = *next,
         done = std::move(done)](const QString& error) {
            if (!self)
                return;
            if (!error.isEmpty()) {
                if (const Team* current = self->team(teamId)) {
                    QStringList affected;
                    for (const Task& task : current->tasks)
                        if (task.worktree == move.from && task.state == state::done &&
                            task.mergedWorktreeCleanup.value("state") == "queued")
                            affected.append(task.id);
                    for (const QString& id : affected)
                        self->finishVerifiedWorktreeCleanup(teamId, id, QStringLiteral("kept"),
                                                            error);
                }
                done(error);
                return;
            }
            if (Team* current = self->mutableTeam(teamId); current) {
                const Team before = *current;
                if (current->relocations.removeAll(move) > 0 &&
                    self->commit(*current, before, QStringLiteral("daemon"), {}))
                    qWarning("Unable to forget a settled move out of a handed-over worktree.");
            }
            self->settleStep(teamId, sessionId, done);
        });
}

void TeamCoordinator::settleStoredRelocations() {
    for (const qint64 id : teams_.keys()) {
        const Team* team = this->team(id);
        if (!team)
            continue;
        QStringList sessions;
        for (const Relocation& move : team->relocations)
            if (!sessions.contains(move.session))
                sessions.append(move.session);
        for (const QString& session : std::as_const(sessions))
            settleRelocations(id, session, {});
    }
}

// A Planning assignment waits in the outbox until its owner's conversation stands in the task's
// worktree. A worktree that is gone, deleted or on a volume that is not mounted, does not come
// back by waiting: the message is withdrawn, the task says why and the leader is told. A task
// its owner has not started goes back to nobody, so it is assigned again once the worktree is
// restored, or closed.
void TeamCoordinator::withdrawForMissingWorktree(const qint64 teamId, const QJsonObject& entry,
                                                 const TeamMessage& message) {
    if (!stillDelivers(teamId, message)) {
        finishOutboxEntry(teamId, entry, false);
        return;
    }
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const Team before = *team;
    team->outbox.removeIf([&entry](const QJsonValue& value) {
        return value.toObject().value(QStringLiteral("id")) == entry.value(QStringLiteral("id"));
    });
    const bool assignment = message.kind == QStringLiteral("assignment");
    // Found after the copy: the stored list detaches from `before` only when written.
    Task* task = team->task(message.taskId);
    const bool unassign = task && assignment && task->owner == message.toSession &&
                          task->state == state::todo && !task->hasStarted();
    QString text =
        (assignment ? say(team->language,
                          QT_TRANSLATE_NOOP("Team", "The worktree %1 no longer exists, so the "
                                                    "assignment to %2 was withdrawn."))
                    : say(team->language,
                          QT_TRANSLATE_NOOP("Team", "The worktree %1 no longer exists, so the "
                                                    "team's message to %2 was withdrawn.")))
            .arg(message.pointAt, actorName(*team, message.toSession));
    if (unassign) {
        task->owner.clear();
        text += QLatin1Char(' ') +
                say(team->language,
                    QT_TRANSLATE_NOOP("Team", "The task has no owner now: restore the worktree "
                                              "and assign it again, or close it."));
    }
    const QJsonObject data{{QStringLiteral("path"), message.pointAt},
                           {QStringLiteral("to"), message.toSession},
                           {QStringLiteral("unassigned"), unassign}};
    if (task)
        addHistory(*task, QStringLiteral("daemon"), QStringLiteral("worktree_missing"), text, data);
    if (const auto failed = commit(*team, before, QStringLiteral("daemon"),
                                   {{.kind = QStringLiteral("worktree_missing"),
                                     .text = QStringLiteral("%1: %2").arg(message.taskId, text),
                                     .taskId = message.taskId,
                                     .actionable = true,
                                     .data = data}})) {
        // The entry is still stored: it is tried again, and withdrawn then.
        qWarning("Unable to withdraw a team message whose worktree is gone: %s",
                 qUtf8Printable(failed->message));
        retryOutboxEntry(message.id);
        return;
    }
    const Team* current = this->team(teamId);
    const Member* leader = current ? current->memberWithRole(role::leader) : nullptr;
    if (leader && leader->sessionId != message.toSession)
        wake(
            *current,
            {.teamId = teamId,
             .teamName = current->name,
             .toSession = leader->sessionId,
             .kind = QStringLiteral("team"),
             .taskId = message.taskId,
             .body =
                 QStringList{
                     QStringLiteral("Team %1, %2: %3").arg(current->name, message.taskId, text),
                     unassign ? QStringLiteral("Ask the user to restore the worktree, then assign "
                                               "the task again, or close it. Raise a decision with "
                                               "team_decision_raise if only the user can.")
                              : QStringLiteral("Ask the user to restore the worktree, or decide "
                                               "with them what the task does without it "
                                               "(team_decision_raise).")}
                     .join(QLatin1Char('\n'))});
    scheduleOutbox();
}

} // namespace faifocode::daemon::teams
