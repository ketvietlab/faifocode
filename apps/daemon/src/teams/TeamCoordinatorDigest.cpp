#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamDigest.h"

#include <QTimer>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

bool digestActionable(const Team& team, const QList<TeamUpdateRecord>& updates,
                      const QString& leader) {
    return std::any_of(updates.cbegin(), updates.cend(), [&](const TeamUpdateRecord& update) {
        return digest::needsLeader(team, update, leader);
    });
}

} // namespace

void TeamCoordinator::scheduleDigest(const qint64 teamId, bool background) {
    constexpr int backgroundWakeDelayMs = 3'000;
    const int delay =
        quietPeriod_ == defaultQuietPeriodMs && background ? backgroundWakeDelayMs : quietPeriod_;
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
        timer->start(delay);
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
