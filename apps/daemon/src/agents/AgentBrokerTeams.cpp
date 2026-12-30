// ADR 0114: messages a team sends into its members' conversations.
#include "agents/AgentBroker.h"
#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <limits>

namespace faifocode::daemon {

QString AgentBroker::postTeamMessage(const QString& fromSession, const QString& fromTitle,
                                     const QString& toSession, const QString& kind,
                                     const QString& body, const bool expectReply,
                                     QString* messageId, const QString& id, const bool urgent,
                                     const qint64 digestFirst, const qint64 digestThrough) {
    const auto target = host_->agentConversation(toSession);
    if (!target)
        return QStringLiteral("The member's conversation no longer exists.");
    AgentMessageRecord message;
    // A team that must know the id before the message is sent chooses it.
    message.id = id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id;
    message.chainId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.hop = 1;
    if (const auto sender =
            fromSession.isEmpty() ? std::nullopt : host_->agentConversation(fromSession)) {
        message.fromSession = sender->sessionId;
        message.fromGeneration = sender->generation;
        message.fromNumber = sender->number;
        message.fromTitle = sender->title;
        message.fromProvider = sender->provider;
    } else {
        // The team itself: empty, not null, columns.
        message.fromSession = QStringLiteral("");
        message.fromNumber = QStringLiteral("");
        message.fromProvider = QStringLiteral("");
        message.fromTitle = fromTitle;
    }
    message.toSession = target->sessionId;
    message.toGeneration = target->generation;
    message.toNumber = target->number;
    message.kind = kind;
    message.digestFirst = digestFirst;
    message.digestThrough = digestThrough;
    // ADR 0114 §11 (leader interrupt): first in the receiver's next batch.
    message.urgent = urgent;
    message.expectReply = expectReply;
    message.body = body.toUtf8().size() > maximumBodyBytes
                       ? QString::fromUtf8(body.toUtf8().left(maximumBodyBytes - 64)) +
                             QStringLiteral("\n(shortened)")
                       : body;
    message.state = QStringLiteral("queued");
    message.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    message.expiresAt = QDateTime::currentDateTimeUtc()
                            .addSecs(qint64{requestLifetimeHours} * 3600)
                            .toString(Qt::ISODateWithMs);
    if (messageId)
        *messageId = message.id;
    return post(message);
}

QString AgentBroker::takeTeamTurn(const QString& sessionId,
                                  QList<AgentMessageRecord>& deliverable) {
    const QString wait = host_->takeTeamTurn(sessionId);
    if (!wait.isEmpty())
        return wait;
    // What the team would start the receiver's next turn for is read in this one.
    for (const QString& id : host_->teamMessagesForTurn(sessionId))
        if (auto extra = journal_->agentMessage(id);
            extra && extra->state == QStringLiteral("queued") && host_->refreshTeamDigest(*extra))
            deliverable.append(*extra);
    return {};
}

void AgentBroker::holdDelivery(const QString& sessionId, const bool hold) {
    if (hold) {
        heldDeliveries_.insert(sessionId, QDateTime::currentDateTimeUtc().addSecs(300));
        return;
    }
    if (heldDeliveries_.remove(sessionId))
        scheduleDelivery(sessionId);
}

bool AgentBroker::deliveryHeld(const QString& sessionId) const {
    const auto it = heldDeliveries_.constFind(sessionId);
    return it != heldDeliveries_.cend() && *it > QDateTime::currentDateTimeUtc();
}

bool AgentBroker::heldForLeader(const QString& sessionId, const QList<AgentMessageRecord>& queued) {
    qint64 left = std::numeric_limits<int>::max();
    for (const AgentMessageRecord& message : queued)
        left = std::min(left, host_->leaderHoldMs(message));
    if (left <= 0) {
        delete leaderHolds_.take(sessionId);
        return false;
    }
    QTimer*& timer = leaderHolds_[sessionId];
    if (!timer) {
        timer = new QTimer(this);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, this, [this, sessionId] { scheduleDelivery(sessionId); });
    }
    timer->start(static_cast<int>(left));
    host_->leaderMessagesHeld(sessionId);
    return true;
}

void AgentBroker::leaderHoldsChanged(const QString& sessionId) {
    if (leaderHolds_.contains(sessionId))
        scheduleDelivery(sessionId);
}

void AgentBroker::releaseTeamHeldMessages(const QStringList& sessionIds) {
    // What waited for the team, and what an earlier build's loop guard held inside it.
    static const QStringList waitedForTeam{
        QStringLiteral("team_paused"), QStringLiteral("team_budget"), QStringLiteral("hop_limit"),
        QStringLiteral("chain_limit"), QStringLiteral("hourly_limit")};
    for (const QString& sessionId : sessionIds) {
        const auto receiver = host_->agentConversation(sessionId);
        if (!receiver)
            continue;
        bool released = false;
        for (AgentMessageRecord message :
             journal_->agentMessagesTo(sessionId, receiver->generation, {QStringLiteral("held")})) {
            if (!waitedForTeam.contains(message.error) || !host_->teamLimitsMessage(message))
                continue;
            markState(message, QStringLiteral("queued"), {});
            notice(message, QStringLiteral("released"), QStringLiteral("team_continued"));
            released = true;
        }
        if (released)
            scheduleDelivery(sessionId);
    }
}

} // namespace faifocode::daemon
