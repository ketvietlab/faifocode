// T-69 (ADR 0114 §10): team.delete with its members' conversations. The members are marked so
// that neither the team nor anyone else starts them again, their turns and background work are
// stopped, then the worktrees go when asked, then the team, then the conversations. The team and
// the list of conversations to delete are written in one transaction: a daemon stopped before it
// keeps the whole team, one stopped after it finishes the list when it starts.
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "teams/TeamRules.h"

#include <QDeadlineTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace faifocode::daemon {
namespace {

constexpr int teamDeletionPollMs = 50;

QJsonObject refusedDeletion(const teams::TeamError& refused) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), refused.code},
            {QStringLiteral("error_message"), refused.message}};
}

QJsonObject keptConversation(const QString& sessionId, const QString& title,
                             const QString& reason) {
    return {{QStringLiteral("session_id"), sessionId},
            {QStringLiteral("title"), title},
            {QStringLiteral("reason"), reason}};
}

QJsonObject sessionRequest(const QString& sessionId, const qint64 generation) {
    return {{QStringLiteral("session_id"), sessionId},
            {QStringLiteral("session_generation"), generation}};
}

} // namespace

struct SessionHost::TeamDeletion final {
    qint64 teamId{0};
    bool removeWorktrees{false};
    bool deleteConversations{false};
    bool selecting{false}; // the request names the worktrees to remove
    QJsonArray selected;   // {path, mark} still to remove
    QJsonObject selection; // removed and kept of those
    QStringList going;     // the members' conversations that will be deleted
    QList<teams::TeamCoordinator::Unstopped> unstopped;
    std::function<void()> removeTeam;
    QStringList members;
    QHash<QString, QString> refusals; // a stop the provider refused, by session id
    QDeadlineTimer deadline;
    CommandCallback done;
};

bool SessionHost::conversationClosing(const QString& sessionId) const {
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    return closingSessions_.contains(sessionId) || (team && teams_->isDeleting(team->id));
}

std::optional<QJsonObject> SessionHost::teamClosingRefusal(const QString& type,
                                                           const QJsonObject& payload) const {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    if (!teams_ || !type.startsWith(QStringLiteral("team.")) ||
        type.endsWith(QStringLiteral(".get")) || type.endsWith(QStringLiteral(".list")))
        return std::nullopt;
    // Nothing else changes a team while a refresh removes its worktrees. team.refresh
    // answers for itself: the same message again waits for the run it started.
    if (refreshRuns_.contains(teamId) && type != QStringLiteral("team.refresh"))
        return refusedDeletion(
            {QStringLiteral("team_busy"), QStringLiteral("The team is being refreshed.")});
    if (!teams_->isDeleting(teamId))
        return std::nullopt;
    return refusedDeletion(
        {QStringLiteral("team_deleting"), QStringLiteral("This team is being deleted.")});
}

// Why the conversation cannot be deleted yet; empty once nothing of it runs.
QString SessionHost::deletionBlocker(const Session& session) const {
    const QString& state = session.stored.state;
    if (session.startingTurn || state == QStringLiteral("starting") ||
        state == QStringLiteral("running") || state == QStringLiteral("waiting_for_input") ||
        state == QStringLiteral("stopping"))
        return QStringLiteral("Its turn did not stop in time.");
    if (hasLiveBackgroundTasks(session) ||
        (managedTasks_ &&
         managedTasks_->ownsLiveJobs({session.stored.id, session.stored.generation, {}})))
        return QStringLiteral("Its background work did not stop in time.");
    return {};
}

void SessionHost::stopForDeletion(const std::shared_ptr<TeamDeletion>& deletion,
                                  const QString& sessionId) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end())
        return;
    const qint64 generation = it->stored.generation;
    const QString state = it->stored.state;
    if (it->startingTurn || !it->stored.turnId.isEmpty() || state == QStringLiteral("running") ||
        state == QStringLiteral("waiting_for_input")) {
        const QJsonObject answer = interrupt(sessionRequest(sessionId, generation));
        if (!answer.value(QStringLiteral("ok")).toBool())
            deletion->refusals.insert(sessionId,
                                      answer.value(QStringLiteral("error_message")).toString());
    }
    if (managedTasks_)
        managedTasks_->cancelOwner({sessionId, generation, {}}, QStringLiteral("user_stopped"));
    it = sessions_.find(sessionId);
    if (it == sessions_.end() || !hasLiveBackgroundTasks(*it))
        return;
    const QJsonArray tasks = it->backgroundTasks;
    for (const QJsonValue& value : tasks) {
        QJsonObject request = sessionRequest(sessionId, generation);
        request.insert(QStringLiteral("message_type"), QStringLiteral("session.task.stop"));
        request.insert(QStringLiteral("payload"),
                       QJsonObject{{QStringLiteral("task_id"),
                                    value.toObject().value(QStringLiteral("task_id"))}});
        // A task that has already ended answers with a refusal nothing needs to hear.
        backgroundTaskCommand(request, [](const QJsonObject&) {});
    }
}

void SessionHost::deleteTeamWithConversations(const QJsonObject& request, CommandCallback done) {
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    if (const auto closing = teamClosingRefusal(QStringLiteral("team.delete"), payload))
        return done(*closing);
    if (const auto refused = teams_->deletionRefusal(teamId))
        return done(refusedDeletion(*refused));
    auto deletion = std::make_shared<TeamDeletion>();
    deletion->teamId = teamId;
    deletion->removeWorktrees = payload.value(QStringLiteral("remove_worktrees")).toBool();
    deletion->members = teams_->team(teamId)->memberSessions();
    deletion->deleteConversations = payload.value(QStringLiteral("delete_conversations")).toBool();
    deletion->selecting = payload.contains(QStringLiteral("worktrees"));
    deletion->selected = payload.value(QStringLiteral("worktrees")).toArray();
    deletion->deadline = QDeadlineTimer(teamDeletionTimeoutMs_);
    deletion->done = std::move(done);
    teams_->beginDeletion(teamId);
    if (!deletion->deleteConversations) {
        finishTeamDeletion(deletion);
        return;
    }
    for (const QString& sessionId : std::as_const(deletion->members))
        closingSessions_.insert(sessionId);
    for (const QString& sessionId : std::as_const(deletion->members))
        stopForDeletion(deletion, sessionId);
    awaitTeamStopped(deletion);
}

void SessionHost::awaitTeamStopped(const std::shared_ptr<TeamDeletion>& deletion) {
    const bool busy = std::any_of(
        deletion->members.cbegin(), deletion->members.cend(), [this](const QString& sessionId) {
            const auto it = sessions_.constFind(sessionId);
            return it != sessions_.cend() && !deletionBlocker(*it).isEmpty();
        });
    if (busy && !deletion->deadline.hasExpired()) {
        QTimer::singleShot(teamDeletionPollMs, this,
                           [this, deletion] { awaitTeamStopped(deletion); });
        return;
    }
    finishTeamDeletion(deletion);
}

void SessionHost::finishTeamDeletion(const std::shared_ptr<TeamDeletion>& deletion) {
    QList<QPair<QString, qint64>> conversations;
    QJsonArray kept;
    QList<teams::TeamCoordinator::Unstopped> unstopped;
    for (const QString& sessionId : std::as_const(deletion->members)) {
        const auto it = sessions_.constFind(sessionId);
        if (it == sessions_.cend() || !deletion->deleteConversations)
            continue;
        QString blocker = deletionBlocker(*it);
        if (blocker.isEmpty()) {
            conversations.append({sessionId, it->stored.generation});
            continue;
        }
        if (const QString refusal = deletion->refusals.value(sessionId); !refusal.isEmpty())
            blocker += QLatin1Char(' ') + refusal;
        kept.append(keptConversation(sessionId, it->stored.title, blocker));
        unstopped.append({sessionId, it->stored.title, it->stored.worktreePath});
    }
    const auto removed = [this, deletion, conversations,
                          kept](const std::optional<teams::TeamError>& refused,
                                const QJsonObject& worktrees) {
        QJsonObject answer;
        if (refused) {
            answer = refusedDeletion(*refused);
            teams_->endDeletion(deletion->teamId);
        } else {
            const QJsonObject outcome = deleteTeamConversations(conversations);
            QJsonArray remaining = kept;
            for (const QJsonValue& value : outcome.value(QStringLiteral("kept")).toArray())
                remaining.append(value);
            answer = {{QStringLiteral("ok"), true},
                      {QStringLiteral("team_id"), QString::number(deletion->teamId)}};
            if (deletion->deleteConversations)
                answer.insert(QStringLiteral("conversations"),
                              QJsonObject{{QStringLiteral("deleted"),
                                           outcome.value(QStringLiteral("deleted"))},
                                          {QStringLiteral("kept"), remaining}});
        }
        if (deletion->removeWorktrees || deletion->selecting)
            answer.insert(QStringLiteral("worktrees"), worktrees);
        for (const QString& sessionId : std::as_const(deletion->members))
            closingSessions_.remove(sessionId);
        // What waited for a conversation that stayed is looked at again.
        agents_->resume();
        deletion->done(answer);
    };
    if (deletion->selecting) {
        for (const auto& conversation : std::as_const(conversations))
            deletion->going.append(conversation.first);
        deletion->unstopped = unstopped;
        deletion->removeTeam = [this, deletion, conversations, removed] {
            removed(teams_->remove(deletion->teamId, conversations), deletion->selection);
        };
        removeSelectedWorktrees(deletion);
        return;
    }
    if (deletion->removeWorktrees) {
        teams_->removeWithWorktrees(deletion->teamId, removed, conversations, unstopped);
        return;
    }
    removed(teams_->remove(deletion->teamId, conversations), {});
}

// One ticked worktree at a time, each read again: whose it is, who stays in it, what it holds.
void SessionHost::removeSelectedWorktrees(const std::shared_ptr<TeamDeletion>& deletion) {
    const auto note = [deletion](const QString& list, const QJsonValue& value) {
        QJsonArray values = deletion->selection.value(list).toArray();
        values.append(value);
        deletion->selection.insert(list, values);
    };
    while (!deletion->selected.isEmpty()) {
        const QJsonObject chosen = deletion->selected.takeAt(0).toObject();
        const QString path = chosen.value(QStringLiteral("path")).toString();
        const QString mark = chosen.value(QStringLiteral("mark")).toString();
        const auto keep = [&](const QString& reason) {
            note(QStringLiteral("kept"),
                 QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("reason"), reason}});
        };
        const auto entries = leftWorktrees(deletion->teamId);
        const auto entry = std::find_if(entries.cbegin(), entries.cend(),
                                        [&](const auto& item) { return item.path == path; });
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
        const auto writer = std::find_if(
            deletion->unstopped.cbegin(), deletion->unstopped.cend(),
            [&](const auto& member) { return entry->workers.contains(member.session); });
        if (writer != deletion->unstopped.cend()) {
            keep(QStringLiteral("“%1” did not stop and may still be writing in it.")
                     .arg(writer->title));
            continue;
        }
        const auto staying =
            std::find_if(entry->sessions.cbegin(), entry->sessions.cend(),
                         [&](const QString& id) { return !deletion->going.contains(id); });
        if (staying != entry->sessions.cend()) {
            keep(QStringLiteral("The conversation “%1” stays and works in it.")
                     .arg(sessions_.value(*staying).stored.title));
            continue;
        }
        // One that was never read carries no mark. It gets one that cannot match, so the read
        // names why it stays; an empty mark would take the unmarked removal instead.
        const QString seen = mark.isEmpty() ? QStringLiteral("unread") : mark;
        removeTeamWorktree(entry->repository, path, {{QStringLiteral("mark"), seen}},
                           [this, deletion, note, path](const QString& error) {
                               if (error.isEmpty())
                                   note(QStringLiteral("removed"), path);
                               else
                                   note(QStringLiteral("kept"),
                                        QJsonObject{{QStringLiteral("path"), path},
                                                    {QStringLiteral("reason"), error}});
                               removeSelectedWorktrees(deletion);
                           });
        return;
    }
    for (const auto* list : {"removed", "kept"})
        if (!deletion->selection.contains(QLatin1String(list)))
            deletion->selection.insert(QLatin1String(list), QJsonArray{});
    // It holds the deletion: taken out, or the two would keep each other for good.
    const auto removeTeam = std::exchange(deletion->removeTeam, {});
    removeTeam();
}

// Deletes what a team's deletion listed; each leaves the list whatever came of it, since the
// conversation that stays is the user's again.
QJsonObject
SessionHost::deleteTeamConversations(const QList<QPair<QString, qint64>>& conversations) {
    QJsonArray deleted;
    QJsonArray kept;
    for (const auto& [sessionId, generation] : conversations) {
        const auto it = sessions_.constFind(sessionId);
        if (it != sessions_.cend() && it->stored.generation == generation) {
            const QString title = it->stored.title;
            QJsonObject request = sessionRequest(sessionId, generation);
            request.insert(QStringLiteral("message_id"),
                           QStringLiteral("team-delete:%1:%2").arg(sessionId).arg(generation));
            const QJsonObject answer = deleteSession(request);
            if (answer.value(QStringLiteral("ok")).toBool())
                deleted.append(sessionId);
            else
                kept.append(keptConversation(
                    sessionId, title, answer.value(QStringLiteral("error_message")).toString()));
        }
        journal_->forgetTeamConversationDeletion(sessionId);
    }
    return {{QStringLiteral("deleted"), deleted}, {QStringLiteral("kept"), kept}};
}

void SessionHost::resumeTeamConversationDeletions() {
    const auto pending = journal_->pendingTeamConversationDeletions();
    if (pending.isEmpty())
        return;
    const QJsonObject outcome = deleteTeamConversations(pending);
    for (const QJsonValue& value : outcome.value(QStringLiteral("kept")).toArray())
        qWarning("A conversation of a deleted team was kept: %s",
                 qUtf8Printable(value.toObject().value(QStringLiteral("reason")).toString()));
}

} // namespace faifocode::daemon
