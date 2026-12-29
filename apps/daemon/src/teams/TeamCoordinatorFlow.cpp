// ADR 0114 §7 and open point 2: what starts a member's turn, the budget of automatic turns,
// the messages held while a team is paused, the outbox (T-28) and the leader's digest.
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

QJsonObject heldJson(const TeamMessage& message) {
    QJsonObject result{{QStringLiteral("to"), message.toSession},
                       {QStringLiteral("from"), message.fromSession},
                       {QStringLiteral("kind"), message.kind},
                       {QStringLiteral("task_id"), message.taskId},
                       {QStringLiteral("body"), message.body},
                       {QStringLiteral("expect_reply"), message.expectReply},
                       {QStringLiteral("id"), message.id},
                       {QStringLiteral("point_at"), message.pointAt}};
    if (message.planningAssignment)
        result.insert(QStringLiteral("planning_assignment"), true);
    if (message.withState)
        result.insert(QStringLiteral("with_state"), true);
    if (message.digestThrough > 0)
        result.insert(QStringLiteral("digest_through"), message.digestThrough);
    return result;
}

TeamMessage heldMessage(const Team& team, const QJsonObject& json) {
    return {.teamId = team.id,
            .teamName = team.name,
            .toSession = json.value(QStringLiteral("to")).toString(),
            .fromSession = json.value(QStringLiteral("from")).toString(),
            .kind = json.value(QStringLiteral("kind")).toString(),
            .taskId = json.value(QStringLiteral("task_id")).toString(),
            .body = json.value(QStringLiteral("body")).toString(),
            .expectReply = json.value(QStringLiteral("expect_reply")).toBool(),
            .id = json.value(QStringLiteral("id")).toString(),
            .pointAt = json.value(QStringLiteral("point_at")).toString(),
            .planningAssignment = json.value(QStringLiteral("planning_assignment")).toBool(),
            .withState = json.value(QStringLiteral("with_state")).toBool(),
            .digestThrough = json.value(QStringLiteral("digest_through")).toInteger()};
}

bool laneWake(const TeamMessage& message) {
    return message.kind == "assignment" || message.kind == "dependency_resume";
}

bool waitsForLaneTask(const Team& team, const TeamMessage& message) {
    const auto* target = laneWake(message) ? team.task(message.taskId) : nullptr;
    if (!target || target->owner != message.toSession || target->state == state::done)
        return false;
    if (!team.dependenciesDone(*target))
        return true;
    return std::any_of(team.tasks.cbegin(), team.tasks.cend(), [&](const Task& task) {
        return task.owner == message.toSession && task.id != target->id &&
               task.state == state::inProgress;
    });
}

} // namespace

void TeamCoordinator::enqueuePlanningWake(Team& team, const TeamMessage& message) {
    // Persist a phase change and its one wake in the same journal transaction.
    auto& queue =
        team.paused || (team.startWaiting && !team.leaderStarted) ? team.held : team.outbox;
    queue.append(heldJson(message));
}

void TeamCoordinator::wake(const Team& snapshot, const TeamMessage& sent) {
    const qint64 teamId = snapshot.id;
    // T-90: a turn a developer starts on its task in progress (a review's findings, an
    // answered question) runs in that task's worktree, wherever the conversation pointed
    // before: another task's worktree, or one merged since.
    TeamMessage message = sent;
    if (const Task* task = message.pointAt.isEmpty() && !message.taskId.isEmpty()
                               ? snapshot.task(message.taskId)
                               : nullptr;
        task && task->owner == message.toSession && task->state == state::inProgress &&
        !task->worktree.isEmpty())
        message.pointAt = task->worktree;
    // A turn the team starts never runs in a worktree its member was handed out of. With the
    // outbox, that is settled when the message is sent; without it (the coordinator's own
    // tests), the host switches at once and this is settled before the lines below.
    if (!deferSending_)
        settleRelocations(teamId, message.toSession, {});
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const Team before = *team;
    // T-69: a team being deleted starts no turn.
    if (deleting_.contains(teamId)) {
        team->held.append(heldJson(message));
        if (commit(*team, before, QStringLiteral("daemon"), {}))
            qWarning("Unable to hold the team's %s.", qUtf8Printable(message.kind));
        return;
    }
    // Only a team still waiting for its start holds turns. A team created to start now
    // has no goal yet and has not started; it still receives assignments and digests.
    if (team->startWaiting && !team->leaderStarted) {
        team->held.append(heldJson(message));
        if (commit(*team, before, QStringLiteral("daemon"), {}))
            qWarning("Unable to hold the team's %s.", qUtf8Printable(message.kind));
        return;
    }
    QList<Update> updates;
    pauseIfBudgetUsed(*team, updates);
    if (team->paused) {
        team->held.append(heldJson(message));
        if (commit(*team, before, QStringLiteral("daemon"), updates))
            qWarning("Unable to hold the team's %s.", qUtf8Printable(message.kind));
        return;
    }
    // The budget counts the turns that start, when the broker delivers the batch (takeMemberTurn),
    // not the messages queued here.
    if (!deferSending_) {
        if (commit(*team, before, QStringLiteral("daemon"), {}))
            return;
        send(teamId, message);
        return;
    }
    // T-28: stored with the turn it counts, sent once the command is answered. The id is
    // chosen now, so a send the daemon did not get to forget is not sent again.
    TeamMessage queued = message;
    if (queued.id.isEmpty())
        queued.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    team->outbox.append(heldJson(queued));
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        return;
    scheduleOutbox();
}

// The message is stored by the same commit as the state that asks for it, so a stop between the
// two loses neither. The caller commits and then calls scheduleOutbox().
void TeamCoordinator::queueWithState(Team& team, TeamMessage message, QList<Update>& updates) {
    if (message.id.isEmpty())
        message.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.withState = true;
    bool hold = deleting_.contains(team.id) || (team.startWaiting && !team.leaderStarted);
    if (!hold) {
        pauseIfBudgetUsed(team, updates);
        hold = team.paused;
    }
    (hold ? team.held : team.outbox).append(heldJson(message));
}

void TeamCoordinator::dropQueuedMessage(Team& team, const QString& id) {
    if (id.isEmpty())
        return;
    for (QJsonArray* queue : {&team.outbox, &team.held})
        for (qsizetype index = queue->size() - 1; index >= 0; --index)
            if (queue->at(index).toObject().value(QStringLiteral("id")) == id)
                queue->removeAt(index);
}

void TeamCoordinator::pauseIfBudgetUsed(Team& team, QList<Update>& updates) {
    if (team.paused || !team.turnBudgetUsed())
        return;
    // The budget is used up: pause once and ask (ADR 0114, open point 2).
    team.paused = true;
    team.pausedReason = QStringLiteral("budget");
    const QString more = say(team.language, QT_TRANSLATE_NOOP("Team", "Continue (%1 more turns)"))
                             .arg(team.turnBudget);
    raiseDecision(
        team, QStringLiteral("budget"),
        say(team.language,
            QT_TRANSLATE_NOOP("Team", "The team used its %1 automatic turns. Continue?"))
            .arg(team.turnBudget),
        say(team.language, QT_TRANSLATE_NOOP("Team", "Automatic turns are paused until you answer. "
                                                     "Held messages are delivered in order when "
                                                     "the team continues.")),
        {more, say(team.language, QT_TRANSLATE_NOOP("Team", "Stop"))}, more, {},
        QStringLiteral("daemon"));
    updates.append(
        {.kind = QStringLiteral("paused"),
         .text = say(team.language,
                     QT_TRANSLATE_NOOP("Team", "Paused: the team used its %1 automatic turns."))
                     .arg(team.turnBudget)});
}

QString TeamCoordinator::takeMemberTurn(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    if (!team)
        return {};
    const Team before = *team;
    QList<Update> updates;
    pauseIfBudgetUsed(*team, updates);
    if (team->paused) {
        if (!updates.isEmpty() && commit(*team, before, QStringLiteral("daemon"), updates))
            qWarning("Unable to pause team %lld for its budget.",
                     static_cast<long long>(before.id));
        return team->pausedReason == QStringLiteral("budget") ? QStringLiteral("team_budget")
                                                              : QStringLiteral("team_paused");
    }
    ++team->automaticTurns;
    // A journal that cannot count the turn does not stop the team's work: the turn runs.
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to count an automatic turn of team %lld.",
                 static_cast<long long>(before.id));
    return {};
}

void TeamCoordinator::send(const qint64 teamId, const TeamMessage& message) {
    if (message.digestThrough > 0) {
        if (!postQueuedDigest(teamId, message))
            scheduleDigest(teamId);
        return;
    }
    if (!message.pointAt.isEmpty())
        notePointError(teamId, message,
                       host_->pointConversationAt(message.toSession, message.pointAt));
    if (const QString error = host_->postTeamMessage(message); !error.isEmpty()) {
        qWarning("Unable to send the team's %s to %s: %s", qUtf8Printable(message.kind),
                 qUtf8Printable(message.toSession), qUtf8Printable(error));
        severitiesRequestFailed(message.toSession, message.id, error);
    } else {
        noteDelivered(teamId, message);
    }
}

// T-12: a turn the leader was actually sent, not one only queued, held or dropped.
void TeamCoordinator::noteDelivered(const qint64 teamId, const TeamMessage& message) {
    if (message.kind == QStringLiteral("wait"))
        return;
    const Team* current = team(teamId);
    const Member* leader = current ? current->memberWithRole(role::leader) : nullptr;
    if (leader && leader->sessionId == message.toSession)
        ++leaderWakes_[teamId];
}

void TeamCoordinator::forgetRelocations(const qint64 teamId, const QString& sessionId) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const Team before = *team;
    const qsizetype removed = team->relocations.removeIf(
        [&sessionId](const Relocation& move) { return move.session == sessionId; });
    if (removed > 0 && commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to forget a settled move out of a handed-over worktree.");
}

void TeamCoordinator::notePointError(const qint64 teamId, const TeamMessage& message,
                                     const QString& error) {
    if (error.isEmpty())
        return;
    Team* stored = mutableTeam(teamId);
    if (!stored || !stored->task(message.taskId))
        return;
    const Task& task = *std::as_const(*stored).task(message.taskId);
    const bool reviewer =
        message.kind == QStringLiteral("review") && task.owner != message.toSession;
    const QString text =
        (reviewer ? say(stored->language, QT_TRANSLATE_NOOP("Team", "The reviewer's conversation "
                                                                    "was not moved to %1: %2"))
                  : say(stored->language, QT_TRANSLATE_NOOP("Team", "The owner's conversation was "
                                                                    "not moved to %1: %2")))
            .arg(message.pointAt, error);
    // An outbox entry retries its move every few seconds until it can be made. The same
    // failure is told once: each commit writes the whole team, so a note per retry grows the
    // team without bound and holds the daemon's thread longer with every attempt.
    if (repeatsLastHistory(task, QStringLiteral("daemon"), QStringLiteral("worktree"), text))
        return;
    const Team before = *stored;
    // Found again after the copy: the stored list detaches from `before` only when written.
    addHistory(*stored->task(message.taskId), QStringLiteral("daemon"), QStringLiteral("worktree"),
               text);
    (void)commit(*stored, before, QStringLiteral("daemon"), {});
}

void TeamCoordinator::scheduleOutbox() {
    if (outboxScheduled_)
        return;
    outboxScheduled_ = true;
    QTimer::singleShot(0, this, &TeamCoordinator::sendFromOutbox);
}

bool TeamCoordinator::assignmentWakeWaits(const Team& team, const TeamMessage& message) const {
    if (!laneWake(message))
        return false;
    if (waitsForLaneTask(team, message))
        return true;
    const auto conversation = host_->teamConversation(message.toSession);
    return conversation && (!conversation->idle || conversation->backgroundJobs);
}

// One entry per pass, oldest first, so the events of running conversations and the next
// command are not held up behind a long outbox. Sent first, then forgotten: a stop between
// the two finds the message queued and only forgets it.
void TeamCoordinator::sendFromOutbox() {
    outboxScheduled_ = false;
    if (outboxSending_)
        return;
    QList<qint64> ids = teams_.keys();
    std::sort(ids.begin(), ids.end());
    // A quiet mark whose member has nothing left in any outbox (the member or its team was
    // removed) is void: its hold is released so the member is not left held.
    for (const QString& session : outboxQuiet_.keys()) {
        const bool waiting =
            std::any_of(teams_.cbegin(), teams_.cend(), [&](const Team& candidate) {
                return std::any_of(candidate.outbox.cbegin(), candidate.outbox.cend(),
                                   [&](const QJsonValue& value) {
                                       return waitsInQuietBurst(candidate, value, session);
                                   });
            });
        if (!waiting && outboxQuiet_.remove(session))
            host_->holdTeamDelivery(session, false);
    }
    for (const qint64 id : std::as_const(ids)) {
        const Team* team = this->team(id);
        if (!team || team->outbox.isEmpty() || isDeleting(id))
            continue;
        QJsonObject entry;
        QSet<QString> waiting;
        bool found = false;
        for (const QJsonValue& value : team->outbox) {
            entry = value.toObject();
            const auto message = heldMessage(*team, entry);
            const QString session = message.toSession;
            const auto* task = team->task(message.taskId);
            // The order of one member's messages is kept: nothing passes a held one.
            if (waiting.contains(session))
                continue;
            // A blocked assignment must let through the very task or message that can unblock it.
            if (stillDelivers(id, message) && assignmentWakeWaits(*team, message)) {
                const auto conversation = host_->teamConversation(session);
                if (!waitsForLaneTask(*team, message) && conversation &&
                    conversation->backgroundJobs && !outboxBackoff_.contains(message.id))
                    retryOutboxEntry(message.id);
                continue;
            }
            if ((message.kind == "assignment" && task && !sddAssignmentMatches(*team, *task)) ||
                outboxBackoff_.contains(entry.value("id").toString()) ||
                waitsForPreparation(*team, entry) || holdForQuiet(*team, entry)) {
                waiting.insert(session);
                continue;
            }
            found = true;
            break;
        }
        if (!found)
            continue;
        const TeamMessage message = heldMessage(*team, entry);
        // A member that left meanwhile receives nothing of the team's.
        if (!stillDelivers(id, message)) {
            finishOutboxEntry(id, entry, false);
            return;
        }
        // Git runs off this thread; the entry stays stored meanwhile, and the next entry
        // waits for it. T-32: without a worktree of its own, the message waits until its
        // conversation has left a worktree it was handed out of.
        outboxSending_ = true;
        const QPointer<TeamCoordinator> self(this);
        const auto finish = [self, id, entry, message](const QString& error) {
            if (!self)
                return;
            self->outboxSending_ = false;
            if (self->isDeleting(id)) {
                self->scheduleOutbox();
                return;
            }
            const auto* current = self->team(id);
            const auto* task = current ? current->task(message.taskId) : nullptr;
            if (message.kind == "assignment" && task && !sddAssignmentMatches(*current, *task)) {
                self->retryOutboxEntry(message.id);
                return;
            }
            const bool deliver = self->stillDelivers(id, message);
            if (deliver && self->assignmentWakeWaits(*current, message)) {
                self->scheduleOutbox();
                return;
            }
            if (deliver && message.planningAssignment) {
                const auto conversation = self->host_->teamConversation(message.toSession);
                if (!error.isEmpty() ||
                    (!message.pointAt.isEmpty() &&
                     (!conversation || QDir::cleanPath(conversation->worktree) !=
                                           QDir::cleanPath(message.pointAt)))) {
                    self->retryOutboxEntry(message.id);
                    return;
                }
            }
            self->finishOutboxEntry(id, entry, deliver);
        };
        if (message.pointAt.isEmpty()) {
            settleRelocations(id, message.toSession, finish);
            return;
        }
        // A failed switch may fall back to settling a previous move for legacy messages.
        // A Planning assignment instead stays queued for the exact task checkout.
        const auto canSwitch = [self, id, message] {
            if (!self || self->isDeleting(id) || !self->stillDelivers(id, message))
                return false;
            const auto* current = self->team(id);
            const auto* task = current->task(message.taskId);
            return !(message.kind == "assignment" && task &&
                     !sddAssignmentMatches(*current, *task)) &&
                   !self->assignmentWakeWaits(*current, message);
        };
        whenConversationFree(message.toSession, [self, id, entry, message, finish, canSwitch] {
            if (!self)
                return;
            if (!canSwitch()) {
                finish({});
                self->conversationFree(message.toSession);
                return;
            }
            self->host_->askPointConversationAt(
                message.toSession, message.pointAt,
                [self, id, entry, message, finish, canSwitch](const QString& error) {
                    if (!self)
                        return;
                    if (!error.isEmpty() && !canSwitch()) {
                        finish(error);
                        self->conversationFree(message.toSession);
                        return;
                    }
                    // A Planning assignment waits for its exact checkout, but one that is gone
                    // does not come back by waiting: retried, it would also hold every later
                    // message to this member.
                    if (!error.isEmpty() && message.planningAssignment &&
                        !self->host_->teamMessagePosted(message.id) &&
                        !self->host_->worktreeExists(message.pointAt)) {
                        self->outboxSending_ = false;
                        self->withdrawForMissingWorktree(id, entry, message);
                        self->conversationFree(message.toSession);
                        return;
                    }
                    self->notePointError(id, message, error);
                    if (error.isEmpty()) {
                        self->forgetRelocations(id, message.toSession);
                        finish({});
                        self->conversationFree(message.toSession);
                        return;
                    }
                    if (message.planningAssignment) {
                        finish(error);
                        self->conversationFree(message.toSession);
                        return;
                    }
                    self->settleStep(id, message.toSession,
                                     [self, message, finish](const QString& waiting) {
                                         finish(waiting);
                                         if (self)
                                             self->conversationFree(message.toSession);
                                     });
                },
                canSwitch);
        });
        return;
    }
}

QJsonArray TeamCoordinator::sddDispatchQueue(const Team& team) {
    if (planning::sddVersion(team.planSdd) != 2)
        return {};
    const auto links = team.planSdd.value("task_links").toObject();
    QSet<QString> taskIds;
    for (const auto& value : links)
        taskIds.insert(value.toObject().value("task").toString());
    QJsonArray queue;
    const auto append = [&](const QJsonArray& messages) {
        for (const auto& value : messages) {
            const auto message = heldMessage(team, value.toObject());
            if (!laneWake(message) || !taskIds.contains(message.taskId))
                continue;
            const auto* task = team.task(message.taskId);
            if (!task || task->state == state::done || task->owner != message.toSession)
                continue;
            const auto reason = !team.dependenciesDone(*task)     ? "dependencies"
                                : waitsForLaneTask(team, message) ? "lane_busy"
                                : team.paused                     ? "team_paused"
                                                                  : "delivery_pending";
            queue.append(
                QJsonObject{{"task_id", task->id}, {"lane", task->lane}, {"reason", reason}});
        }
    };
    append(team.outbox);
    append(team.held);
    return queue;
}

QString TeamCoordinator::planningAssignmentTask(const QString& sessionId,
                                                const QString& messageId) const {
    const auto* current = teamOf(sessionId);
    if (current && !messageId.isEmpty())
        for (const auto& value : current->outbox) {
            const auto entry = value.toObject();
            if (!entry.value("planning_assignment").toBool() || entry.value("id") != messageId ||
                entry.value("to") != sessionId)
                continue;
            if (entry.value("kind") == "dependency_resume" &&
                !stillDelivers(current->id, heldMessage(*current, entry)))
                return {};
            return entry.value("task_id").toString();
        }
    return {};
}

bool TeamCoordinator::assignmentWaitsForLaneTask(const QString& sessionId,
                                                 const QString& messageId) const {
    const auto* current = teamOf(sessionId);
    return current && !messageId.isEmpty() &&
           std::any_of(
               current->outbox.cbegin(), current->outbox.cend(), [&](const QJsonValue& value) {
                   const auto entry = value.toObject();
                   return entry.value("id") == messageId && entry.value("to") == sessionId &&
                          waitsForLaneTask(*current, heldMessage(*current, entry));
               });
}

bool TeamCoordinator::messageAwaitsDelivery(const QString& id,
                                            const bool planningAssignment) const {
    return !host_->teamMessagePosted(id) || (planningAssignment && host_->teamMessagePending(id));
}

bool TeamCoordinator::stillDelivers(const qint64 teamId, const TeamMessage& message) const {
    const Team* current = team(teamId);
    if (!current || !current->member(message.toSession) ||
        !messageAwaitsDelivery(message.id, message.planningAssignment))
        return false;
    // A plan's review request has no task: it goes only while its record still asks for it.
    if (message.kind == "review" && message.taskId.isEmpty() &&
        std::ranges::none_of(current->planReviews, [&](const PlanReview& review) {
            return review.state == plan_review::reviewing && review.message == message.id;
        }))
        return false;
    // Its report tells the leader what to do about one head: not after the plan moved on.
    if (message.withState && message.kind == "team" &&
        std::ranges::none_of(current->planReviews, [&](const PlanReview& review) {
            return review.report == message.id && !review.superseded &&
                   current->planningPullRequestOpen() && review.number == current->planNumber &&
                   review.url == current->planPullRequest;
        }))
        return false;
    if (message.kind == "planning_review" || (current->planningDocument && message.kind == "team" &&
                                              current->planningRoundById(message.id)))
        return false; // A legacy Planning review or merge handoff may still be queued.
    if (message.kind == "dependency_resume") {
        const auto* task = current->task(message.taskId);
        return task && task->owner == message.toSession && task->worktree == message.pointAt &&
               task->state == state::blocked && task->reviewBlock.isEmpty() &&
               task->externalWaitQuestion.isEmpty() && current->dependenciesDone(*task) &&
               !current->planningHolds(*task) && !current->planningRequiresRelease(*task);
    }
    if (message.kind == "assignment") {
        const auto* task = current->task(message.taskId);
        return task && task->owner == message.toSession && task->state != state::done &&
               (!message.planningAssignment || task->worktree == message.pointAt) &&
               !current->planningHolds(*task) && !current->planningRequiresRelease(*task);
    }
    return true;
}

bool TeamCoordinator::waitsInQuietBurst(const Team& team, const QJsonValue& value,
                                        const QString& session) const {
    const TeamMessage message = heldMessage(team, value.toObject());
    return message.toSession == session && !message.planningAssignment &&
           stillDelivers(team.id, message) && !assignmentWakeWaits(team, message);
}

// ADR 0114 §2: a member that is not the leader, idle, with more than one message waiting in the
// outbox, receives them as one turn: the first waits one quiet period for the rest to arrive,
// then the whole burst is posted with the member's delivery held, so a single turn serves it.
// A member's only message, or a busy member's, is never delayed.
bool TeamCoordinator::holdForQuiet(const Team& team, const QJsonObject& entry) {
    const TeamMessage message = heldMessage(team, entry);
    const QString& session = message.toSession;
    if (message.planningAssignment) {
        // An assignment discarded by the outbox does not split an ordinary burst.
        if (outboxQuiet_.contains(session) && stillDelivers(team.id, message)) {
            outboxQuiet_.remove(session);
            host_->holdTeamDelivery(session, false);
        }
        return false;
    }
    const auto member = team.member(session);
    if (!member || member->role == role::leader)
        return false;
    if (const auto it = outboxQuiet_.constFind(session); it != outboxQuiet_.cend()) {
        // Released: the burst is posted without waiting again.
        if (QDateTime::currentDateTimeUtc() >= *it)
            return false;
        return true;
    }
    qsizetype count = 0;
    for (const QJsonValue& value : team.outbox)
        if (waitsInQuietBurst(team, value, session))
            ++count;
    const auto conversation = host_->teamConversation(session);
    if (count < 2 || !conversation || !conversation->idle)
        return false;
    const QDateTime until = QDateTime::currentDateTimeUtc().addMSecs(quietPeriod_);
    outboxQuiet_.insert(session, until);
    host_->holdTeamDelivery(session, true);
    // The timer is the release. A coarse timer may fire before `until`; a pass that then still
    // found the burst held would leave it in the outbox with nothing to send it later.
    QTimer::singleShot(quietPeriod_, this, [this, session] {
        if (const auto held = outboxQuiet_.find(session); held != outboxQuiet_.end())
            *held = QDateTime::currentDateTimeUtc();
        scheduleOutbox();
    });
    return true;
}

// The host may have to read before it knows what an assignment says. The entry stays stored
// meanwhile; the member's later messages wait behind it, other members' do not.
bool TeamCoordinator::waitsForPreparation(const Team& team, const QJsonObject& entry) {
    const TeamMessage message = heldMessage(team, entry);
    if (message.kind != QStringLiteral("assignment"))
        return false;
    if (const auto asked = outboxPrepared_.constFind(message.id); asked != outboxPrepared_.cend())
        return !asked->has_value();
    // Sent before, or no longer to be sent: nothing starts for it.
    if (!stillDelivers(team.id, message) || host_->teamMessagePosted(message.id))
        return false;
    outboxPrepared_.insert(message.id, std::nullopt);
    host_->prepareAssignment(
        message, [self = QPointer<TeamCoordinator>(this), id = message.id](const QString& said) {
            if (!self)
                return;
            self->outboxPrepared_.insert(id, said);
            self->scheduleOutbox();
        });
    return !outboxPrepared_.value(message.id).has_value();
}

void TeamCoordinator::retryOutboxEntry(const QString& id) {
    outboxBackoff_.insert(id);
    QTimer::singleShot(5000, this, [this, id] {
        outboxBackoff_.remove(id);
        scheduleOutbox();
    });
    scheduleOutbox();
}

// Sent first, then forgotten: a stop between the two finds the message queued and only
// forgets it.
void TeamCoordinator::finishOutboxEntry(const qint64 teamId, const QJsonObject& entry,
                                        const bool deliver) {
    const qint64 digestThrough = entry.value(QStringLiteral("digest_through")).toInteger();
    if (const Team* current = team(teamId); current && digestThrough > 0) {
        const TeamMessage digest = heldMessage(*current, entry);
        if ((deliver || host_->teamMessagePosted(digest.id)) && !postQueuedDigest(teamId, digest)) {
            retryOutboxEntry(digest.id);
            return;
        }
    }
    if (const Team* team = this->team(teamId); team && deliver && digestThrough <= 0) {
        TeamMessage message = heldMessage(*team, entry);
        message.body += outboxPrepared_.value(message.id).value_or(QString());
        const bool posted = (message.planningAssignment || message.withState) &&
                            host_->teamMessagePosted(message.id);
        if (const QString error = posted ? QString{} : host_->postTeamMessage(message);
            !error.isEmpty()) {
            qWarning("Unable to send the team's %s to %s: %s", qUtf8Printable(message.kind),
                     qUtf8Printable(message.toSession), qUtf8Printable(error));
            // A review request that cannot be sent ends its review instead (below); a
            // report has no other way to reach the leader.
            const bool report = message.withState && message.kind == QStringLiteral("team");
            if (message.planningAssignment || report) {
                // This is the only durable delivery intent until the broker acknowledges it.
                // Back off for this recipient without blocking unrelated members or teams.
                retryOutboxEntry(message.id);
                return;
            }
            severitiesRequestFailed(message.toSession, message.id, error);
        } else if (!posted) {
            noteDelivered(teamId, message);
        }
        if (message.planningAssignment && host_->teamMessagePending(message.id)) {
            // Retain the exact message-to-task binding and the per-recipient barrier across
            // restart, even after the broker has journaled the message.
            if (posted)
                host_->retryPendingTeamDelivery(message.toSession);
            retryOutboxEntry(message.id);
            return;
        }
    }
    outboxPrepared_.remove(entry.value(QStringLiteral("id")).toString());
    Team* current = mutableTeam(teamId);
    if (current) {
        const Team before = *current;
        const QString session = heldMessage(before, entry).toSession;
        for (qsizetype index = 0; index < current->outbox.size(); ++index)
            if (current->outbox.at(index).toObject().value(QStringLiteral("id")) ==
                entry.value(QStringLiteral("id"))) {
                current->outbox.removeAt(index);
                break;
            }
        // The member's burst is over with its last entry: its delivery is released (see
        // holdForQuiet), so one turn serves what was posted.
        const bool more = std::any_of(
            current->outbox.cbegin(), current->outbox.cend(),
            [&](const QJsonValue& value) { return waitsInQuietBurst(*current, value, session); });
        if (!more && outboxQuiet_.remove(session))
            host_->holdTeamDelivery(session, false);
        // A journal that refuses keeps the entry; the next start sends what is left.
        if (commit(*current, before, QStringLiteral("daemon"), {})) {
            qWarning("Unable to forget a sent team message.");
            return;
        }
    }
    if (digestThrough > 0)
        scheduleDigest(teamId);
    for (const qint64 id : teams_.keys())
        if (const Team* team = this->team(id); team && !team->outbox.isEmpty()) {
            scheduleOutbox();
            return;
        }
}

void TeamCoordinator::releaseHeld(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team || team->paused || team->held.isEmpty() || deleting_.contains(teamId))
        return;
    const Team before = *team;
    const QJsonArray held = team->held;
    team->held = {};
    // These move in the same commit: a stop before wake() stored them again would lose them.
    const auto moves = [](const QJsonValue& value) {
        const QJsonObject entry = value.toObject();
        return entry.value("planning_assignment").toBool() || entry.value("with_state").toBool();
    };
    bool queued = false;
    for (const auto& value : held) {
        if (moves(value)) {
            team->outbox.append(value);
            queued = true;
        }
    }
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        return;
    if (queued)
        scheduleOutbox();
    for (const auto& value : held) {
        if (moves(value))
            continue;
        const Team* current = this->team(teamId);
        if (!current)
            return;
        const TeamMessage message = heldMessage(*current, value.toObject());
        // A member that left meanwhile receives nothing of the team's.
        if (!current->member(message.toSession))
            continue;
        // The user's Stop is respected here as well: what only wakes a member to go on by
        // itself is dropped for a member that is stopped now, whenever it was held.
        static const QStringList wakesOnly{QStringLiteral("wait"), QStringLiteral("message_failed"),
                                           QStringLiteral("nudge"), QStringLiteral("stall")};
        if (wakesOnly.contains(message.kind) &&
            stalls_.value(teamId).stopped.contains(message.toSession))
            continue;
        // Past the budget, wake() holds the rest again, still in order.
        wake(*current, message);
    }
}

void TeamCoordinator::userMessageReceived(const QString& sessionId) {
    const Team* team = teamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    if (member && member->role == role::leader)
        unquiesce(team->id);
}

void TeamCoordinator::unquiesce(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team || team->quiescedReason.isEmpty())
        return;
    const Team before = *team;
    team->quiescedReason.clear();
    (void)commit(*team, before, QStringLiteral("daemon"), {});
}

void TeamCoordinator::memberTurnEnded(const QString& sessionId,
                                      const std::optional<bool> stoppedByUser) {
    const Team* team = teamOf(sessionId);
    if (!team || deleting_.contains(team->id))
        return;
    const Member* member = team->member(sessionId);
    const QString memberRole = member ? member->role : QString{};
    const qint64 teamId = team->id;
    if (stoppedByUser == true) {
        stalls_[teamId].stopped.insert(sessionId);
        // The user's Stop also ends what the member asked to be woken for: the timer, and
        // a wake that ended while the team was paused and is held for Resume.
        cancelWait(sessionId);
        QJsonArray kept;
        for (const QJsonValue& value : team->held) {
            const QJsonObject message = value.toObject();
            if (message.value(QStringLiteral("kind")).toString() != QStringLiteral("wait") ||
                message.value(QStringLiteral("to")).toString() != sessionId)
                kept.append(value);
        }
        if (Team* changed = kept.size() == team->held.size() ? nullptr : mutableTeam(teamId)) {
            const Team before = *changed;
            changed->held = kept;
            if (commit(*changed, before, QStringLiteral("daemon"), {}))
                qWarning("Unable to drop the held wait of a stopped member.");
        }
    } else if (stoppedByUser == false) {
        stalls_[teamId].stopped.remove(sessionId);
    }
    forgetEndedWait(sessionId);
    // The turn is over: a conversation that could not leave a handed-over worktree can now,
    // before the next message to it starts a turn (the outbox waits for this switch).
    settleRelocations(teamId, sessionId, {});
    scheduleOutbox();
    watchForStall(teamId);
    checkMerged(teamId);
    if (memberRole == role::leader) {
        askFirstPlanAgain(teamId);
        sendDigest(teamId);
        if (Team* current = mutableTeam(teamId); current && current->quiescedReason.isEmpty()) {
            const QString reason = quiescenceReason(*current);
            if (!reason.isEmpty() && !dueDigest(teamId)) {
                const Team before = *current;
                current->quiescedReason = reason;
                (void)commit(*current, before, QStringLiteral("daemon"), {});
            }
        }
    }
}

} // namespace faifocode::daemon::teams
