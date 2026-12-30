#include "storage/LocalJournal.h"
#include "teams/LeaderUpdates.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamDigest.h"

#include <QDateTime>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cstdlib>

namespace faifocode::daemon::teams {
namespace {

bool digestActionable(const Team& team, const QList<TeamUpdateRecord>& updates,
                      const QString& leader) {
    return std::any_of(updates.cbegin(), updates.cend(), [&](const TeamUpdateRecord& update) {
        return digest::needsLeader(team, update, leader);
    });
}

} // namespace

LeaderHolds TeamCoordinator::leaderHolds(const Team& team) const {
    return team.leaderHolds ? *team.leaderHolds : leaderHoldsSetting();
}

std::optional<LeaderWaiting> TeamCoordinator::digestWaiting(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    const QHash<qint64, qint64> known = idleSince_.take(teamId);
    if (!leader || team->paused || !team->quiescedReason.isEmpty() ||
        !journal_->teamDigestIsDue(teamId, leader->sessionId))
        return std::nullopt;
    const LeaderHolds holds = leaderHolds(*team);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    std::optional<LeaderWaiting> waiting;
    for (const TeamUpdateRecord& update : updateRecords(teamId, true, -1)) {
        if (!digest::needsLeader(*team, update, leader->sessionId))
            continue;
        qint64 since = QDateTime::fromString(update.at, Qt::ISODateWithMs).toMSecsSinceEpoch();
        if (update.kind == QStringLiteral("idle_developer")) {
            since = known.value(update.id, now);
            idleSince_[teamId].insert(update.id, since);
        }
        const qint64 delay =
            leader_updates::delayMs(update, leader_updates::classOf(*team, update), holds);
        const qint64 one = leader_updates::leftMs(since, delay, now);
        waiting = LeaderWaiting{.count = waiting ? waiting->count + 1 : 1,
                                .leftMs = waiting ? std::min(waiting->leftMs, one) : one};
    }
    return waiting;
}

qint64 TeamCoordinator::leaderHoldMs(const AgentMessageRecord& message) const {
    const Team* team = teamOf(message.toSession);
    if (!team || team->paused || quietPeriod_ != defaultQuietPeriodMs)
        return 0;
    return leader_updates::leftMs(
        QDateTime::fromString(message.createdAt, Qt::ISODateWithMs).toMSecsSinceEpoch(),
        leader_updates::delayMs(*team, message, leaderHolds(*team)),
        QDateTime::currentMSecsSinceEpoch());
}

void TeamCoordinator::leaderHoldsChanged(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader)
        return;
    // A longer hold moves the digest back, which scheduleDigest alone never does.
    if (QTimer* timer = digestTimers_.value(teamId))
        timer->stop();
    scheduleDigest(teamId);
    host_->leaderHoldsChanged(leader->sessionId);
}

void TeamCoordinator::scheduleDigest(const qint64 teamId) {
    // With nothing for the leader yet, what the same step writes next may still need it.
    const auto waiting = digestWaiting(teamId);
    const qint64 delay = quietPeriod_ != defaultQuietPeriodMs ? quietPeriod_
                         : waiting                            ? waiting->leftMs
                                                              : leader_updates::settleMs;
    QTimer*& timer = digestTimers_[teamId];
    if (!timer) {
        timer = new QTimer(this);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, this, [this, teamId] {
            const Team* current = team(teamId);
            const Member* leader = current ? current->memberWithRole(role::leader) : nullptr;
            const auto conversation =
                leader ? host_->teamConversation(leader->sessionId) : std::nullopt;
            // A busy leader reads the digest when its turn ends (memberTurnEnded).
            if (conversation && conversation->idle)
                sendDigest(teamId);
        });
    }
    // Bound the delay from the first update. An actionable block can still wake immediately.
    if (!timer->isActive() || timer->remainingTime() > delay)
        timer->start(static_cast<int>(delay));
    noteLeaderWaiting(teamId);
}

void TeamCoordinator::noteLeaderWaiting(const qint64 teamId) {
    if (leaderWaitingNotes_.contains(teamId))
        return;
    leaderWaitingNotes_.insert(teamId);
    QTimer::singleShot(0, this, [this, teamId] {
        leaderWaitingNotes_.remove(teamId);
        refreshLeaderWaiting(teamId);
    });
}

void TeamCoordinator::refreshLeaderWaiting(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    const auto conversation = leader ? host_->teamConversation(leader->sessionId) : std::nullopt;
    const auto shown = leaderWaiting_.constFind(teamId);
    const bool known = shown != leaderWaiting_.cend();
    std::optional<LeaderWaiting> waiting;
    // A leader at work reads what waits when its turn ends.
    if (conversation && conversation->idle && !team->paused && !deleting_.contains(teamId) &&
        quietPeriod_ == defaultQuietPeriodMs) {
        waiting = digestWaiting(teamId);
        if (const auto messages = host_->messagesWaitingForLeader(leader->sessionId))
            waiting = LeaderWaiting{.count = messages->count + (waiting ? waiting->count : 0),
                                    // Whatever is due first takes the rest along.
                                    .leftMs = waiting ? std::min(waiting->leftMs, messages->leftMs)
                                                      : messages->leftMs};
        // The moment that every update waits is not worth showing.
        if (waiting && waiting->leftMs <= (known ? 0 : leader_updates::settleMs))
            waiting.reset();
    }
    if (!waiting) {
        if (leaderWaiting_.remove(teamId) > 0 && team)
            emit teamChanged(directoryJson(*team));
        return;
    }
    const ShownWaiting now{.count = waiting->count,
                           .dueAt = QDateTime::currentMSecsSinceEpoch() + waiting->leftMs};
    // The same time computed twice differs by a few milliseconds.
    if (known && shown->count == now.count && std::abs(shown->dueAt - now.dueAt) < 1'000)
        return;
    leaderWaiting_.insert(teamId, now);
    emit teamChanged(directoryJson(*team));
}

std::optional<TeamMessage> TeamCoordinator::dueDigest(const qint64 teamId, const bool render) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader || team->paused || !team->quiescedReason.isEmpty())
        return std::nullopt;
    // A wait is shown, but it is never the reason for a digest (T-39): a digest that would only
    // repeat waits, the leader's own or a developer's, is not sent and starts no turn. The
    // waits stay undigested and ride along with the next digest that has something to act on.
    // The same holds for what the leader itself did (T-9): closing, assigning or creating a task
    // is context for the next digest, never a reason to start a turn.
    if (!journal_->teamDigestIsDue(teamId, leader->sessionId))
        return std::nullopt;
    // Every waiting update, so routine ones that piled up hide none that needs the leader; the
    // digest bounds what it says, and reading it once clears the backlog.
    const QList<TeamUpdateRecord> updates = updateRecords(teamId, true, -1);
    if (!digestActionable(*team, updates, leader->sessionId))
        return std::nullopt;
    return TeamMessage{.teamId = team->id,
                       .teamName = team->name,
                       .toSession = leader->sessionId,
                       .kind = QStringLiteral("digest"),
                       .body = render ? digest::text(*team, updates, leader->sessionId) : QString{},
                       .digestFirst = updates.first().id,
                       .digestThrough = updates.last().id};
}

void TeamCoordinator::sendDigest(const qint64 teamId) {
    const Team* current = team(teamId);
    if (!current || deleting_.contains(teamId))
        return;
    const auto queuedDigest = [](const QJsonValue& value) {
        return value.toObject().value(QStringLiteral("digest_through")).toInteger() > 0;
    };
    if (std::any_of(current->outbox.cbegin(), current->outbox.cend(), queuedDigest) ||
        std::any_of(current->held.cbegin(), current->held.cend(), queuedDigest))
        return;
    // Held updates wait for the rest of their time; a wait too short to gather anything is not
    // worth another look, as when the leader's turn just ended.
    if (const auto waiting = digestWaiting(teamId); quietPeriod_ == defaultQuietPeriodMs &&
                                                    waiting &&
                                                    waiting->leftMs > leader_updates::settleMs) {
        scheduleDigest(teamId);
        return;
    }
    auto digest = dueDigest(teamId);
    if (!digest)
        return;
    digest->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    wake(*current, *digest);
}

bool TeamCoordinator::postQueuedDigest(const qint64 teamId, TeamMessage message) {
    // If the broker already took it before a restart, finish advancing its saved cursor.
    if (host_->teamMessagePosted(message.id))
        return journal_->markTeamUpdatesDigested(teamId, message.digestThrough);
    const auto* current = team(teamId);
    const auto* leader = current ? current->memberWithRole(role::leader) : nullptr;
    if (!leader || leader->sessionId != message.toSession)
        return true;
    const auto updates = updateRecords(teamId, true, -1, message.digestThrough + 1);
    if (!digestActionable(*current, updates, leader->sessionId))
        return true;
    message.digestFirst = updates.first().id;
    message.body = digest::text(*current, updates, leader->sessionId);
    const auto reminders =
        host_->deliversDigestThroughBroker() ? QStringList{} : addWorktreeReminder(message);
    if (const auto error = host_->postTeamMessage(message); !error.isEmpty()) {
        qWarning("Unable to send the team's digest: %s", qUtf8Printable(error));
        return false;
    }
    noteDelivered(teamId, message);
    noteDigestReminders(message.toSession, reminders);
    return journal_->markTeamUpdatesDigested(teamId, message.digestThrough);
}

QString TeamCoordinator::refreshDigest(const QString& sessionId, const qint64 first,
                                       const qint64 through, QStringList* reminders) const {
    const Team* current = teamOf(sessionId);
    const Member* leader = current ? current->memberWithRole(role::leader) : nullptr;
    if (!leader || leader->sessionId != sessionId || first <= 0 || through < first)
        return {};
    auto updates = updateRecords(current->id, false, -1, through + 1, first);
    if (updates.isEmpty() || updates.first().id != through)
        return {};
    std::reverse(updates.begin(), updates.end());
    if (!digestActionable(*current, updates, sessionId))
        return {};
    TeamMessage rendered{.teamId = current->id, .body = digest::text(*current, updates, sessionId)};
    *reminders = addWorktreeReminder(rendered);
    return rendered.body;
}

void TeamCoordinator::digestRead(const qint64 teamId, const qint64 lastUpdate) {
    if (QTimer* timer = digestTimers_.value(teamId))
        timer->stop();
    (void)journal_->markTeamUpdatesDigested(teamId, lastUpdate);
    noteLeaderWaiting(teamId);
}

QString TeamCoordinator::postDigestForTurn(const QString& sessionId) {
    const Team* team = teamOf(sessionId);
    const Member* member = team ? team->member(sessionId) : nullptr;
    if (!member || member->role != role::leader)
        return {};
    const qint64 teamId = team->id;
    auto digest = dueDigest(teamId, true);
    if (!digest)
        return {};
    // Posted, not queued in the outbox: the turn that is starting takes it now. It starts no
    // turn of its own, so it is no leader wake a developer's wait would count (noteDelivered).
    digest->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto reminders =
        host_->deliversDigestThroughBroker() ? QStringList{} : addWorktreeReminder(*digest);
    if (const QString error = host_->postTeamMessage(*digest); !error.isEmpty()) {
        // Nothing is marked read: the timer or the end of this turn sends the digest instead.
        qWarning("Unable to add the team's digest to its leader's turn: %s", qUtf8Printable(error));
        return {};
    }
    // Only a stored digest reads its updates. A daemon that stops between the two sends them
    // once more, which a leader can ignore; the other order could lose a question for good.
    digestRead(teamId, digest->digestThrough);
    noteDigestReminders(sessionId, reminders);
    return digest->id;
}

} // namespace faifocode::daemon::teams
