#include "agents/AgentBroker.h"

#include "agents/AgentInstructions.h"
#include "protocol/DaemonProtocol.h"
#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon {
namespace {

QString nowIso() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString tokenKey(const QString& sessionId, const qint64 generation) {
    return sessionId + QLatin1Char(':') + QString::number(generation);
}

QJsonObject ok(QJsonObject payload = {}) {
    payload.insert(QStringLiteral("ok"), true);
    return payload;
}

QJsonObject failure(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

// "4821", "#4821", "@agent/4821" or 4821; empty unless it is four or five digits.
QString normalizedNumber(const QJsonValue& value) {
    const QString text = agent_messaging::bareNumber(
        value.isDouble() ? QString::number(value.toInteger()) : value.toString());
    static const QRegularExpression digits(QStringLiteral("^[1-9][0-9]{3,4}$"));
    return digits.match(text).hasMatch() ? text : QString{};
}

QString truncatedUtf8(const QString& text, const qsizetype maximumBytes) {
    if (text.toUtf8().size() <= maximumBytes)
        return text;
    QString result = text.left(static_cast<qsizetype>(maximumBytes));
    while (!result.isEmpty() && result.toUtf8().size() > maximumBytes)
        result.chop(qMax<qsizetype>(1, result.size() / 16));
    return result;
}

QJsonObject originEntry(const AgentMessageRecord& message) {
    return {{QStringLiteral("message_id"), message.id},
            {QStringLiteral("kind"), message.kind},
            {QStringLiteral("chain_id"), message.chainId},
            {QStringLiteral("hop"), message.hop},
            {QStringLiteral("from_number"), message.fromNumber},
            {QStringLiteral("from_title"), message.fromTitle},
            {QStringLiteral("from_provider"), message.fromProvider},
            {QStringLiteral("to_number"), message.toNumber},
            {QStringLiteral("reply_to"), message.replyTo},
            {QStringLiteral("expect_reply"), message.expectReply},
            {QStringLiteral("urgent"), message.urgent},
            {QStringLiteral("body"), message.body}};
}

// A request to review, which runs read-only (ADR 0067). The findings a team's reviewer sends
// back to a task's owner are also of kind "review" (ADR 0114) but expect no reply: they start
// an ordinary turn, in which the owner fixes them.
bool reviewRequest(const AgentMessageRecord& message) {
    return (message.kind == QStringLiteral("review") && message.expectReply) ||
           (message.kind == QStringLiteral("planning_review") && message.fromSession.isEmpty());
}

// What a conversation sends with agents_send, or a turn's answer to a request: anything else
// was posted by a team (an assignment, a digest, a review round...), and its turn was counted
// against the team's budget when the team sent it (ADR 0114 §2).
bool sentByAgent(const AgentMessageRecord& message) {
    return message.kind == QStringLiteral("request") || message.kind == QStringLiteral("notice") ||
           message.kind == QStringLiteral("reply");
}

// A team's review round (ADR 0114 §2): sent by the team itself, which has no conversation.
// Conversations always send with their own session id, so none can ask for this profile.
bool teamReviewRequest(const AgentMessageRecord& message) {
    return message.kind == QStringLiteral("review") && reviewRequest(message) &&
           message.fromSession.isEmpty();
}

QJsonObject originJson(const QList<AgentMessageRecord>& messages) {
    QJsonArray entries;
    for (const AgentMessageRecord& message : messages)
        entries.append(originEntry(message));
    QJsonObject origin{{QStringLiteral("origin"), QStringLiteral("agent")},
                       {QStringLiteral("agent_messages"), entries}};
    // ADR 0067: the turn reviews another conversation and runs read-only. ADR 0114 §2: a turn
    // that only a team's review rounds start verifies: it may build and test, not change the
    // work. A turn review of ADR 0067 in the same batch keeps the whole turn read-only.
    if (std::any_of(messages.cbegin(), messages.cend(), reviewRequest)) {
        origin.insert(QStringLiteral("review_guard"), true);
        const bool verify =
            std::all_of(messages.cbegin(), messages.cend(), [](const AgentMessageRecord& message) {
                return !reviewRequest(message) || teamReviewRequest(message);
            });
        origin.insert(QStringLiteral("review_profile"),
                      verify ? QStringLiteral("verify") : QStringLiteral("read"));
    }
    if (std::any_of(messages.cbegin(), messages.cend(), [](const AgentMessageRecord& message) {
            return message.kind == QStringLiteral("planning_review") &&
                   message.fromSession.isEmpty();
        }))
        origin.insert(QStringLiteral("planning_review"), true);
    if (!messages.isEmpty() && messages.first().delivery.startsWith("user_authorized:"))
        origin.insert(QStringLiteral("user_release_id"),
                      messages.first().delivery.mid(QStringLiteral("user_authorized:").size()));
    return origin;
}

// What one message adds to its turn's user.message: its prompt block and its agent_messages
// entry, both serialized with their escapes, header and sender title included.
qsizetype deliveryCost(const AgentMessageRecord& message) {
    const QJsonArray encoded{agent_messaging::deliveryText({message}), originEntry(message)};
    return QJsonDocument(encoded).toJson(QJsonDocument::Compact).size();
}

static_assert(AgentBroker::maximumDeliveryBytes < protocol::maximumEventPayloadBytes);

} // namespace

AgentBroker::AgentBroker(LocalJournal* journal, AgentHostPort* host, QObject* parent)
    : QObject(parent), journal_(journal), host_(host) {
    deliveryTimer_.setSingleShot(true);
    deliveryTimer_.setInterval(0);
    connect(&deliveryTimer_, &QTimer::timeout, this, &AgentBroker::processDeliveries);
    expiryTimer_.setInterval(expiryCheckMs);
    connect(&expiryTimer_, &QTimer::timeout, this, &AgentBroker::expireOverdue);
    expiryTimer_.start();
}

QString AgentBroker::tokenFor(const QString& sessionId, const qint64 generation) {
    const QString key = tokenKey(sessionId, generation);
    if (const auto existing = tokenBySession_.constFind(key); existing != tokenBySession_.cend())
        return existing.value();
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator::system()->generate(bytes.begin(), bytes.end());
    const QString token = QString::fromLatin1(bytes.toHex());
    tokenBySession_.insert(key, token);
    sessionByToken_.insert(token, {sessionId, generation});
    return token;
}

std::optional<std::pair<QString, qint64>> AgentBroker::sessionForToken(const QString& token) const {
    const auto found = sessionByToken_.constFind(token);
    if (token.isEmpty() || found == sessionByToken_.cend())
        return std::nullopt;
    return found.value();
}

bool AgentBroker::isOperation(const QString& type) {
    return type == QStringLiteral("agents.whoami") || type == QStringLiteral("agents.list") ||
           type == QStringLiteral("agents.send") || type == QStringLiteral("agents.inbox") ||
           type == QStringLiteral("agents.work_report") ||
           type == QStringLiteral("agents.work_report_read") ||
           type == QStringLiteral("agents.request_user_decision") ||
           type == QStringLiteral("agents.schedule_create") ||
           type == QStringLiteral("agents.schedule_list") ||
           type == QStringLiteral("agents.schedule_cancel") ||
           type.startsWith(QStringLiteral("agents.team_"));
}

QJsonObject AgentBroker::handle(const QString& token, const QString& operation,
                                const QJsonObject& payload) {
    const auto owner = sessionForToken(token);
    if (!owner)
        return failure(QStringLiteral("authentication_failed"),
                       QStringLiteral("The agent credential is invalid."));
    const auto caller = host_->agentConversation(owner->first);
    if (!caller || caller->generation != owner->second)
        return failure(QStringLiteral("session_not_found"),
                       QStringLiteral("This conversation no longer exists."));
    if (operation == QStringLiteral("agents.whoami"))
        return whoami(*caller);
    if (operation == QStringLiteral("agents.list"))
        return list(*caller, payload);
    if (operation == QStringLiteral("agents.send"))
        return send(*caller, payload);
    if (operation == QStringLiteral("agents.inbox"))
        return inbox(*caller, payload);
    if (operation == QStringLiteral("agents.work_report"))
        return host_->recordWorkReport(caller->sessionId, caller->generation, payload);
    if (operation == QStringLiteral("agents.work_report_read"))
        return host_->readAgentWorkReport(caller->sessionId, caller->generation, payload);
    if (operation == QStringLiteral("agents.request_user_decision"))
        return host_->recordUserDecision(caller->sessionId, caller->generation, payload);
    if (operation == QStringLiteral("agents.schedule_create") ||
        operation == QStringLiteral("agents.schedule_list") ||
        operation == QStringLiteral("agents.schedule_cancel"))
        return host_->agentSchedule(caller->sessionId, operation.mid(7), payload);
    if (operation.startsWith(QStringLiteral("agents.team_")))
        return host_->teamOperation(caller->sessionId, operation.mid(7), payload);
    return failure(QStringLiteral("unsupported_operation"),
                   QStringLiteral("Unknown agent operation."));
}

QJsonObject AgentBroker::conversationJson(const AgentConversation& conversation) {
    return {{QStringLiteral("number"), conversation.number},
            {QStringLiteral("title"), conversation.title},
            {QStringLiteral("provider"), conversation.provider},
            {QStringLiteral("model"), conversation.model},
            {QStringLiteral("state"),
             conversation.idle ? QStringLiteral("idle") : QStringLiteral("working")},
            {QStringLiteral("worktree"), conversation.worktree},
            {QStringLiteral("last_activity"), conversation.lastActivity}};
}

QJsonObject AgentBroker::messageJson(const AgentMessageRecord& message) {
    QJsonObject value{{QStringLiteral("message_id"), message.id},
                      {QStringLiteral("kind"), message.kind},
                      {QStringLiteral("from"), message.fromNumber},
                      {QStringLiteral("from_title"), message.fromTitle},
                      {QStringLiteral("to"), message.toNumber},
                      {QStringLiteral("state"), message.state},
                      {QStringLiteral("expect_reply"), message.expectReply},
                      {QStringLiteral("created_at"), message.createdAt}};
    if (!message.replyTo.isEmpty())
        value.insert(QStringLiteral("reply_to"), message.replyTo);
    if (!message.error.isEmpty())
        value.insert(QStringLiteral("reason"), message.error);
    return value;
}

QJsonObject AgentBroker::whoami(const AgentConversation& caller) const {
    QJsonObject value = conversationJson(caller);
    if (const QJsonObject team = host_->teamMembership(caller.sessionId); !team.isEmpty())
        value.insert(QStringLiteral("team"), team);
    return ok(value);
}

QJsonObject AgentBroker::list(const AgentConversation& caller, const QJsonObject& payload) const {
    const QString query = payload.value(QStringLiteral("query")).toString().trimmed();
    const int limit = std::clamp(payload.value(QStringLiteral("limit")).toInt(50), 1, 200);
    QList<AgentConversation> conversations = host_->agentConversations();
    std::sort(conversations.begin(), conversations.end(),
              [](const AgentConversation& left, const AgentConversation& right) {
                  return left.lastActivity > right.lastActivity;
              });
    QJsonArray values;
    int total = 0;
    for (const AgentConversation& conversation : std::as_const(conversations)) {
        if (conversation.number.isEmpty())
            continue;
        const QString haystack =
            QStringList{QLatin1Char('#') + conversation.number, conversation.title,
                        conversation.provider, conversation.worktree}
                .join(QLatin1Char('\n'));
        if (!query.isEmpty() && !haystack.contains(query, Qt::CaseInsensitive))
            continue;
        ++total;
        if (values.size() >= limit)
            continue;
        QJsonObject value = conversationJson(conversation);
        // ADR 0114: a member's role and lane.
        if (const QJsonObject team = host_->teamMembership(conversation.sessionId);
            !team.isEmpty()) {
            value.insert(QStringLiteral("team"), team.value(QStringLiteral("name")));
            value.insert(QStringLiteral("role"), team.value(QStringLiteral("role")));
            if (team.contains(QStringLiteral("lane")))
                value.insert(QStringLiteral("lane"), team.value(QStringLiteral("lane")));
        }
        if (conversation.sessionId == caller.sessionId)
            value.insert(QStringLiteral("self"), true);
        values.append(value);
    }
    return ok({{QStringLiteral("conversations"), values}, {QStringLiteral("total"), total}});
}

bool AgentBroker::leaderSteer(const AgentMessageRecord& message) const {
    if (!message.urgent || !sentByAgent(message))
        return false;
    if (host_->teamMembership(message.fromSession).value(QStringLiteral("role")).toString() !=
        QStringLiteral("leader"))
        return false;
    // The receiver must be a member of the sender's own team.
    return host_->teamRoleNumber(message.toSession, QStringLiteral("leader")) == message.fromNumber;
}

QJsonObject AgentBroker::send(const AgentConversation& caller, const QJsonObject& request) {
    QJsonObject payload = request;
    // ADR 0114: inside a team, "leader" and "reviewer" name the team's member.
    if (const QString role = payload.value(QStringLiteral("to")).toString().trimmed().toLower();
        role == QStringLiteral("leader") || role == QStringLiteral("reviewer")) {
        const QString number = host_->teamRoleNumber(caller.sessionId, role);
        // T-23: with several reviewers, "reviewer" names the one of the caller's work only.
        if (const QJsonArray reviewers = host_->teamMembership(caller.sessionId)
                                             .value(QStringLiteral("reviewers"))
                                             .toArray();
            number.isEmpty() && role == QStringLiteral("reviewer") && reviewers.size() > 1) {
            QStringList named;
            for (const QJsonValue& reviewer : reviewers)
                named.append(
                    QStringLiteral("#%1 (%2)")
                        .arg(reviewer.toObject().value(QStringLiteral("number")).toString(),
                             reviewer.toObject().value(QStringLiteral("name")).toString()));
            return failure(QStringLiteral("ambiguous_role"),
                           QStringLiteral("Your team has %1 reviewers, and it is not clear which "
                                          "one reviews your work. Send to a number: %2.")
                               .arg(reviewers.size())
                               .arg(named.join(QStringLiteral(" or "))));
        }
        if (number.isEmpty())
            return failure(QStringLiteral("not_on_team"),
                           QStringLiteral("\"%1\" names a member of your team, and this "
                                          "conversation is on no team. Use a number.")
                               .arg(role));
        payload.insert(QStringLiteral("to"), number);
    }
    const QString to = normalizedNumber(payload.value(QStringLiteral("to")));
    if (to.isEmpty())
        return failure(QStringLiteral("invalid_number"),
                       QStringLiteral("`to` must be a conversation number such as 4821."));
    const QString text = payload.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty())
        return failure(QStringLiteral("invalid_message"), QStringLiteral("`text` is empty."));
    if (text.toUtf8().size() > maximumBodyBytes)
        return failure(QStringLiteral("message_too_large"),
                       QStringLiteral("A message holds at most 32 KiB of text."));
    if (to == caller.number)
        return failure(QStringLiteral("self_message"),
                       QStringLiteral("A conversation cannot message itself."));
    const auto target = journal_->sessionForConversationNumber(to);
    const auto receiver = target ? host_->agentConversation(target->first) : std::nullopt;
    if (!receiver || receiver->generation != target->second)
        return failure(QStringLiteral("unknown_number"),
                       QStringLiteral("No conversation on this computer has number #%1.").arg(to));
    // A looping sender would otherwise fill the journal and the receiver's next turn.
    if (journal_->undeliveredAgentMessages(caller.sessionId, caller.generation, receiver->sessionId,
                                           receiver->generation) >= maximumUndeliveredPerSender)
        return failure(QStringLiteral("receiver_backlog"),
                       QStringLiteral("#%1 has not received your last %2 messages yet. Wait for "
                                      "it to take them before sending more.")
                           .arg(to)
                           .arg(maximumUndeliveredPerSender));

    AgentMessageRecord message;
    message.id = newId();
    message.replyTo = payload.value(QStringLiteral("reply_to")).toString().trimmed();
    message.expectReply = payload.value(QStringLiteral("expect_reply")).toBool();
    message.urgent = payload.value(QStringLiteral("urgent")).toBool();
    // ADR 0114 §11: inside a team only the leader steers. Decided by the member's role, never
    // by what a prompt says; a conversation on no team keeps `urgent` as it was.
    if (message.urgent) {
        const QString role =
            host_->teamMembership(caller.sessionId).value(QStringLiteral("role")).toString();
        if (!role.isEmpty() && role != QStringLiteral("leader"))
            return failure(QStringLiteral("urgent_leader_only"),
                           QStringLiteral("Only the team leader can send an urgent message "
                                          "(steer a running turn). Send it again without "
                                          "`urgent`: it arrives when the receiver's turn ends."));
    }
    std::optional<AgentMessageRecord> replied;
    if (!message.replyTo.isEmpty()) {
        replied = journal_->agentMessage(message.replyTo);
        if (!replied || replied->toSession != caller.sessionId ||
            replied->fromSession != receiver->sessionId)
            return failure(QStringLiteral("invalid_reply"),
                           QStringLiteral("reply_to must name a message #%1 sent to you.").arg(to));
        message.kind = QStringLiteral("reply");
        message.chainId = replied->chainId;
        message.hop = replied->hop + 1;
    } else {
        message.kind = message.expectReply ? QStringLiteral("request") : QStringLiteral("notice");
        const auto origin = turns_.constFind(caller.sessionId);
        if (origin != turns_.cend() && !origin->chainId.isEmpty()) {
            message.chainId = origin->chainId;
            message.hop = origin->hop + 1;
        } else {
            message.chainId = newId();
            message.hop = 1;
        }
    }
    message.fromSession = caller.sessionId;
    message.fromGeneration = caller.generation;
    message.fromNumber = caller.number;
    message.fromTitle = caller.title;
    message.fromProvider = caller.provider;
    message.toSession = receiver->sessionId;
    message.toGeneration = receiver->generation;
    message.toNumber = receiver->number;
    message.body = text;
    message.state = QStringLiteral("queued");
    message.createdAt = nowIso();
    if (message.expectReply)
        message.expiresAt = QDateTime::currentDateTimeUtc()
                                .addSecs(qint64{requestLifetimeHours} * 3600)
                                .toString(Qt::ISODateWithMs);
    // Escapes and the sender's title count: a message that cannot fit a turn on its own would be
    // accepted and then fail.
    if (deliveryCost(message) > maximumDeliveryBytes)
        return failure(QStringLiteral("message_too_large"),
                       QStringLiteral("This message is too large to deliver once encoded. Shorten "
                                      "it or remove control characters."));
    // A review's answer follows the verdict policy however it is sent (ADR 0067).
    const bool recorded = replied && recordReviewReply(message, *replied);
    if (!recorded)
        if (const QString error = post(message); !error.isEmpty())
            return failure(QStringLiteral("journal_error"), error);
    if (replied && replied->state != QStringLiteral("answered")) {
        markState(*replied, QStringLiteral("answered"));
        if (auto origin = turns_.find(caller.sessionId); origin != turns_.end())
            origin->expectReply.removeAll(replied->id);
    }
    // T-39: an urgent message that cannot steer now says so, and what the receiver waits on.
    // Only a team leader's urgent message to a member of its team steers (ADR 0114 §11).
    const bool waits = !recorded && receiver->idle && host_->leaderHoldMs(message) > 0;
    const QString delivery = recorded                ? QStringLiteral("recorded")
                             : waits                 ? QStringLiteral("queued")
                             : receiver->idle        ? QStringLiteral("starting")
                             : !leaderSteer(message) ? QStringLiteral("queued")
                             : receiver->steerable   ? QStringLiteral("steering")
                                                     : QStringLiteral("urgent_waiting");
    // The sender's transcript names the receiver in words; its tool row is provider-specific.
    // The note shows the start of what was sent, as the mock's.
    constexpr qsizetype noteCharacters = 500;
    const QString excerpt = text.size() > noteCharacters
                                ? text.left(noteCharacters).trimmed() + QStringLiteral("…")
                                : text;
    host_->appendAgentNotice(caller.sessionId, caller.generation,
                             {{QStringLiteral("message_id"), message.id},
                              {QStringLiteral("text"), excerpt},
                              {QStringLiteral("kind"), message.kind},
                              {QStringLiteral("state"), QStringLiteral("sent")},
                              {QStringLiteral("delivery"), delivery},
                              {QStringLiteral("expect_reply"), message.expectReply},
                              {QStringLiteral("direction"), QStringLiteral("outgoing")},
                              {QStringLiteral("peer_number"), receiver->number},
                              {QStringLiteral("peer_title"), receiver->title},
                              {QStringLiteral("peer_provider"), receiver->provider}});
    QJsonObject receipt{{QStringLiteral("message_id"), message.id},
                        {QStringLiteral("kind"), message.kind},
                        {QStringLiteral("delivery"), delivery},
                        {QStringLiteral("to"), conversationJson(*receiver)}};
    const QHash<QString, QString> calls = toolCalls_.value(receiver->sessionId);
    if (delivery == QStringLiteral("steering") && !calls.isEmpty()) {
        // Handed to the running turn, but its provider reads it only when the call ends.
        const QString waitingOn = *calls.cbegin();
        receipt.insert(QStringLiteral("waiting_on"), waitingOn);
        receipt.insert(
            QStringLiteral("note"),
            QStringLiteral("Handed to the running turn, but conversation %1 is waiting on %2: "
                           "its provider reads the message when that call ends, before the turn "
                           "ends. Do not send it again.")
                .arg(receiver->number, waitingOn));
    } else if (delivery == QStringLiteral("urgent_waiting")) {
        const QString waitingOn = receiver->waitingOn.isEmpty()
                                      ? QStringLiteral("something that cannot be interrupted")
                                      : receiver->waitingOn;
        receipt.insert(QStringLiteral("waiting_on"), waitingOn);
        receipt.insert(
            QStringLiteral("note"),
            QStringLiteral("Could not steer yet: conversation %1 is waiting on %2. The message "
                           "steers its turn at the first point its provider allows, or starts a "
                           "turn when it is idle; do not send it again.")
                .arg(receiver->number, waitingOn));
    } else if (waits) {
        receipt.insert(QStringLiteral("note"),
                       QStringLiteral("Your team's leader reads it shortly, together with its "
                                      "other updates. Do not send it again."));
    }
    return ok(receipt);
}

namespace {

// A review request is read only in the review turn it starts (ADR 0067, ADR 0114 §2). Shown in
// another turn, under that turn's permissions, it could be carried out outside its guard.
bool withheldFrom(const AgentMessageRecord& message, const QString& sessionId) {
    return reviewRequest(message) && message.toSession == sessionId &&
           (message.state == QStringLiteral("queued") || message.state == QStringLiteral("held"));
}

const QString withheldBody = QStringLiteral(
    "(A review request. It is delivered in a review turn of its own when this turn ends; do not "
    "start the review here.)");

} // namespace

QJsonObject AgentBroker::inbox(const AgentConversation& caller, const QJsonObject& payload) const {
    const QString wanted = payload.value(QStringLiteral("message_id")).toString();
    if (!wanted.isEmpty()) {
        const auto message = journal_->agentMessage(wanted);
        if (!message ||
            (message->toSession != caller.sessionId && message->fromSession != caller.sessionId))
            return failure(QStringLiteral("message_not_found"),
                           QStringLiteral("No such message for this conversation."));
        QJsonObject value = messageJson(*message);
        value.insert(QStringLiteral("body"),
                     withheldFrom(*message, caller.sessionId) ? withheldBody : message->body);
        return ok({{QStringLiteral("message"), value}});
    }
    const int limit = std::clamp(payload.value(QStringLiteral("limit")).toInt(20), 1, 50);
    QJsonArray values;
    for (const AgentMessageRecord& message :
         journal_->agentMessagesOf(caller.sessionId, caller.generation, limit)) {
        QJsonObject value = messageJson(message);
        value.insert(QStringLiteral("direction"), message.toSession == caller.sessionId
                                                      ? QStringLiteral("incoming")
                                                      : QStringLiteral("outgoing"));
        constexpr qsizetype previewBytes = 2000;
        if (withheldFrom(message, caller.sessionId)) {
            value.insert(QStringLiteral("body"), withheldBody);
            values.append(value);
            continue;
        }
        value.insert(QStringLiteral("body"), truncatedUtf8(message.body, previewBytes));
        if (message.body.toUtf8().size() > previewBytes)
            value.insert(QStringLiteral("truncated"), true);
        values.append(value);
    }
    return ok({{QStringLiteral("messages"), values}});
}

QString AgentBroker::post(AgentMessageRecord& message) {
    QString error;
    if (!journal_->insertAgentMessage(message, &error))
        return error.isEmpty() ? QStringLiteral("The journal rejected the message.") : error;
    scheduleDelivery(message.toSession);
    return {};
}

void AgentBroker::scheduleDelivery(const QString& sessionId) {
    pendingDeliveries_.insert(sessionId);
    deliveryTimer_.start();
}

void AgentBroker::retryCheckoutDelivery(const QString& sessionId) {
    constexpr int initialDelayMs = 2'000;
    constexpr int maximumDelayMs = 60'000;
    if (auto* timer = checkoutRetries_.value(sessionId)) {
        if (!timer->isActive())
            timer->start(std::min(timer->interval() * 2, maximumDelayMs));
        return;
    }
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    checkoutRetries_.insert(sessionId, timer);
    connect(timer, &QTimer::timeout, this, [this, sessionId] { scheduleDelivery(sessionId); });
    timer->start(initialDelayMs);
}

void AgentBroker::checkoutReady(const QString& sessionId) {
    auto* timer = checkoutRetries_.value(sessionId);
    if (!timer)
        return;
    timer->stop();
    scheduleDelivery(sessionId);
}

void AgentBroker::processDeliveries() {
    const QSet<QString> sessions = std::exchange(pendingDeliveries_, {});
    for (const QString& sessionId : sessions)
        deliverTo(sessionId);
}

void AgentBroker::deliverTo(const QString& sessionId, const QString& checkedAssignment) {
    // Before any message is claimed: a claimed one whose turn is refused is marked failed.
    if (host_->workHeld() || host_->conversationClosing(sessionId) ||
        host_->conversationHandingOver(sessionId))
        return;
    const auto receiver = host_->agentConversation(sessionId);
    if (!receiver)
        return;
    // A crash after persisting a claim must never replay the provider turn. The
    // durable user.message marker tells us whether that turn was already opened.
    for (auto message : journal_->agentMessagesTo(sessionId, receiver->generation,
                                                  {QStringLiteral("releasing")})) {
        const auto journaled = journal_->agentReleaseJournaled(message);
        if (!journaled.has_value())
            return;
        if (!*journaled && message.kind == "planning_assignment") {
            message.deliveredTurn = 0;
            markState(message, QStringLiteral("queued"));
            continue;
        }
        markState(
            message, *journaled ? QStringLiteral("delivered") : QStringLiteral("failed"),
            *journaled
                ? QString{}
                : QStringLiteral("Delivery was interrupted before a turn started. You can retry."));
        notice(message, message.state, message.error);
    }
    QList<AgentMessageRecord> queued =
        journal_->agentMessagesTo(sessionId, receiver->generation, {QStringLiteral("queued")});
    if (queued.isEmpty()) {
        delete checkoutRetries_.take(sessionId);
        urgentWaiting_.remove(sessionId);
        return;
    }
    if (!receiver->idle) {
        QList<AgentMessageRecord> urgent;
        for (const AgentMessageRecord& message : std::as_const(queued))
            if (leaderSteer(message) && !message.delivery.startsWith("user_authorized:"))
                urgent.append(message);
        if (urgent.isEmpty()) {
            urgentWaiting_.remove(sessionId);
            return;
        }
        // Not steerable now (a tool call, an approval, a background task): the receiver's
        // next event tries again (noteEvent), and its turn's end delivers it in any case.
        urgentWaiting_.insert(sessionId);
        if (!receiver->steerable)
            return;
        keepOneTurn(urgent);
        if (urgent.isEmpty())
            return;
        if (!host_
                 ->steerAgentTurn(sessionId, receiver->generation,
                                  agent_messaging::deliveryText(urgent), originJson(urgent))
                 .isEmpty())
            return; // Not handed over: the messages wait for the next try or the turn's end.
        urgentWaiting_.remove(sessionId);
        const qint64 turn = host_->agentTurnSequence(sessionId);
        for (AgentMessageRecord& message : urgent) {
            message.state = QStringLiteral("delivered");
            message.delivery = QStringLiteral("steer");
            message.deliveredTurn = turn;
            message.deliveredAt = nowIso();
            (void)journal_->updateAgentMessage(message);
        }
        return;
    }
    // Idle: what was waiting is delivered in the turn this starts.
    urgentWaiting_.remove(sessionId);
    if (deliveryHeld(sessionId) || heldForLeader(sessionId, queued))
        return;
    // An urgent message comes first in the batch; the rest keep their order.
    std::stable_partition(queued.begin(), queued.end(), [](const AgentMessageRecord& message) {
        return message.urgent && !message.delivery.startsWith("user_authorized:");
    });
    QString authorizedBatch;
    for (const auto& message : std::as_const(queued)) {
        if (message.delivery.startsWith("user_authorized:")) {
            authorizedBatch = message.delivery;
            break;
        }
    }
    const int hourly = journal_->automaticAgentTurnsSince(
        sessionId, receiver->generation, QDateTime::currentDateTimeUtc().addSecs(-3600));
    QList<AgentMessageRecord> deliverable;
    for (AgentMessageRecord& message : queued) {
        if (!host_->refreshTeamDigest(message)) {
            markState(message, QStringLiteral("expired"), QStringLiteral("digest_superseded"));
            continue;
        }
        if (!host_->teamDeliveryAllowed(message)) {
            // The prerequisite (or a reply it needs) may sit behind this assignment.
            if (host_->teamAssignmentWaitsForLane(message))
                continue;
            if (host_->teamAssignmentWaitsForCheckout(message)) {
                retryCheckoutDelivery(sessionId);
                break;
            }
            markState(message, QStringLiteral("failed"), QStringLiteral("stale_team_work"));
            notice(message, QStringLiteral("failed"), QStringLiteral("stale_team_work"));
            continue;
        }
        if (!deliverable.isEmpty() && ((deliverable.first().kind == "planning_review") !=
                                           (message.kind == "planning_review") ||
                                       host_->managedPlanningAssignment(deliverable.first()) ||
                                       host_->managedPlanningAssignment(message)))
            break; // Planning reviews and assignments each have their own turn context.
        // The receiver may have switched provider or lowered its policy since the request.
        if (reviewRequest(message) && !canReview(*receiver)) {
            markState(message, QStringLiteral("failed"), QStringLiteral("reviewer_unsupported"));
            notice(message, QStringLiteral("failed"), QStringLiteral("reviewer_unsupported"));
            continue;
        }
        if (!authorizedBatch.isEmpty()) {
            if (message.delivery == authorizedBatch && !message.expiresAt.isEmpty() &&
                QDateTime::fromString(message.expiresAt, Qt::ISODateWithMs) <=
                    QDateTime::currentDateTimeUtc()) {
                markState(message, QStringLiteral("expired"),
                          QStringLiteral("expired_before_delivery"));
                notice(message, message.state, message.error);
                scheduleDelivery(sessionId);
                continue;
            }
            // A user's release authorizes exactly this batch, not other pending messages.
            if (message.delivery == authorizedBatch)
                deliverable.append(message);
            continue;
        }
        // ADR 0114 §2: inside a team, its budget limits the turns, not the loop guard.
        if (host_->teamLimitsMessage(message)) {
            deliverable.append(message);
            continue;
        }
        const QString reason =
            message.hop > maximumAutomaticHop ? QStringLiteral("hop_limit")
            : journal_->automaticAgentTurnsInChain(message.chainId) >= maximumChainTurns
                ? QStringLiteral("chain_limit")
            : hourly >= maximumHourlyTurns ? QStringLiteral("hourly_limit")
                                           : QString{};
        if (reason.isEmpty()) {
            deliverable.append(message);
            continue;
        }
        markState(message, QStringLiteral("held"), reason);
        notice(message, QStringLiteral("held"), reason);
    }
    if (deliverable.isEmpty())
        return;
    keepOneTurn(deliverable);
    if (deliverable.isEmpty())
        return;
    if (const auto* timer = checkoutRetries_.value(sessionId); timer && timer->isActive())
        return;
    if (!host_->prepareAgentTurnCheckout(sessionId)) {
        retryCheckoutDelivery(sessionId);
        return;
    }
    if (std::any_of(deliverable.cbegin(), deliverable.cend(), [this](const auto& message) {
            return host_->teamAssignmentWaitsForCheckout(message);
        })) {
        retryCheckoutDelivery(sessionId);
        return;
    }
    if (!branchesRecorded(sessionId, *receiver, deliverable))
        return;
    if (host_->managedPlanningAssignment(deliverable.first()) &&
        deliverable.first().id != checkedAssignment) {
        if (assignmentBranchChecks_.contains(sessionId))
            return;
        assignmentBranchChecks_.insert(sessionId);
        const auto message = deliverable.first();
        host_->checkTeamAssignmentBranch(message, [guard = QPointer<AgentBroker>(this), sessionId,
                                                   id = message.id](bool matches) {
            if (!guard)
                return;
            guard->assignmentBranchChecks_.remove(sessionId);
            if (matches)
                guard->deliverTo(sessionId, id);
            else
                guard->retryCheckoutDelivery(sessionId);
        });
        return;
    }
    delete checkoutRetries_.take(sessionId);
    const auto teammate = [this](const AgentMessageRecord& message) {
        return host_->teamLimitsMessage(message);
    };
    const bool teamTurn =
        authorizedBatch.isEmpty() && std::all_of(deliverable.cbegin(), deliverable.cend(),
                                                 [this](const AgentMessageRecord& message) {
                                                     return host_->teamLimitsMessage(message);
                                                 });
    // One turn that teammates' messages start counts once against the team's budget. A
    // paused team, or one whose budget is used up, keeps them until it continues.
    if (authorizedBatch.isEmpty() &&
        std::any_of(deliverable.cbegin(), deliverable.cend(), teammate)) {
        if (const QString wait = takeTeamTurn(sessionId, deliverable); !wait.isEmpty()) {
            QList<AgentMessageRecord> kept;
            for (AgentMessageRecord& message : deliverable) {
                if (!teammate(message)) {
                    kept.append(message);
                    continue;
                }
                markState(message, QStringLiteral("held"), wait);
                notice(message, QStringLiteral("held"), wait);
            }
            deliverable = std::move(kept);
            if (deliverable.isEmpty())
                return;
        }
    }
    const bool durableAssignment = deliverable.first().kind == "planning_assignment";
    const bool claimDelivery = !authorizedBatch.isEmpty() || durableAssignment;
    if (claimDelivery) {
        const qint64 turn = host_->agentTurnSequence(sessionId) + 1;
        QString claimError;
        if (!journal_->claimAgentRelease(deliverable, turn, &claimError)) {
            if (durableAssignment) {
                retryCheckoutDelivery(sessionId);
                return;
            }
            for (auto message : deliverable) {
                const auto current = journal_->agentMessage(message.id);
                if (current && current->state == "queued" && current->delivery == authorizedBatch) {
                    markState(message, QStringLiteral("failed"), claimError);
                    notice(message, message.state, claimError);
                }
            }
            return;
        }
        for (auto& message : deliverable) {
            message.state = QStringLiteral("releasing");
            message.deliveredTurn = turn;
            notice(message, message.state, {});
        }
    }
    TurnOrigin origin;
    origin.automatic = true;
    origin.sender = {{QStringLiteral("number"), deliverable.first().fromNumber},
                     {QStringLiteral("title"), deliverable.first().fromTitle},
                     {QStringLiteral("kind"), deliverable.first().kind}};
    for (const AgentMessageRecord& message : std::as_const(deliverable)) {
        if (message.hop >= origin.hop) {
            origin.hop = message.hop;
            origin.chainId = message.chainId;
        }
        if (message.expectReply)
            origin.expectReply.append(message.id);
        if (reviewRequest(message))
            origin.review = true;
    }
    // A turn only its team started begins a new exchange: what it sends outside the team is
    // guarded from hop 1, not from how long the team has been talking.
    if (teamTurn) {
        origin.hop = 0;
        origin.chainId = newId();
    }
    origin.turn = host_->agentTurnSequence(sessionId) + 1;
    const QString text =
        takeRecordedBranches(sessionId, origin, agent_messaging::deliveryText(deliverable));
    turns_.insert(sessionId, origin);
    QJsonObject turnOrigin = originJson(deliverable);
    // T-1: a turn only its team's messages start may begin a fresh context (never a user's).
    if (teamTurn)
        turnOrigin.insert(QStringLiteral("team_wake"), true);
    QString errorCode;
    const QString error =
        host_->startAgentTurn(sessionId, receiver->generation, text, turnOrigin, &errorCode);
    if (!error.isEmpty()) {
        turns_.remove(sessionId);
        if (errorCode == "team_checkout_preparing" || errorCode == "team_checkout_blocked" ||
            errorCode == "worktree_being_removed") {
            // The checkout could change even between preflight and admission. None of these
            // refusals journals input, so a release claim can safely return to the queue.
            if (claimDelivery)
                for (AgentMessageRecord& message : deliverable) {
                    message.deliveredTurn = 0;
                    markState(message, QStringLiteral("queued"));
                    notice(message, message.state, {});
                }
            retryCheckoutDelivery(sessionId);
            return;
        }
        for (AgentMessageRecord& message : deliverable) {
            // startAgentTurn can fail after journaling the input. Never make that
            // already-opened turn eligible for a second provider invocation.
            const auto journaled = claimDelivery ? journal_->agentReleaseJournaled(message)
                                                 : std::optional<bool>(false);
            if (!journaled.has_value())
                continue;
            markState(message, *journaled ? QStringLiteral("delivered") : QStringLiteral("failed"),
                      error);
            notice(message, message.state, error);
        }
        return;
    }
    const qint64 turn = host_->agentTurnSequence(sessionId);
    for (AgentMessageRecord& message : deliverable) {
        message.state = QStringLiteral("delivered");
        if (authorizedBatch.isEmpty())
            message.delivery = QStringLiteral("auto");
        message.deliveredTurn = turn;
        message.deliveredAt = nowIso();
        (void)journal_->updateAgentMessage(message);
        if (message.digestFirst > 0)
            host_->teamDigestDelivered(message);
        if (!authorizedBatch.isEmpty())
            notice(message, message.state, {});
    }
}

QString AgentBroker::takeForUserTurn(const QString& sessionId, const qint64 generation) {
    TurnOrigin origin;
    origin.chainId = newId();
    turns_.insert(sessionId, origin);
    // What is held for a team's leader goes with the user's message.
    (void)host_->teamMessagesForTurn(sessionId);
    QList<AgentMessageRecord> pending = journal_->agentMessagesTo(
        sessionId, generation, {QStringLiteral("queued"), QStringLiteral("held")});
    // Planning assignments need their bound checkout, and reviews need a read-only turn.
    pending.removeIf([this](const AgentMessageRecord& message) {
        return reviewRequest(message) || host_->managedPlanningAssignment(message);
    });
    for (auto message = pending.begin(); message != pending.end();) {
        if (host_->refreshTeamDigest(*message)) {
            ++message;
        } else {
            markState(*message, QStringLiteral("expired"), QStringLiteral("digest_superseded"));
            message = pending.erase(message);
        }
    }
    if (pending.isEmpty())
        return {};
    // Messages left over are delivered when this turn ends.
    keepOneTurn(pending);
    if (pending.isEmpty())
        return {};
    // Called once the turn's user.message is journaled, which opened this turn sequence.
    const qint64 turn = host_->agentTurnSequence(sessionId);
    for (AgentMessageRecord& message : pending) {
        message.state = QStringLiteral("delivered");
        message.delivery = QStringLiteral("user_turn");
        message.deliveredTurn = turn;
        message.deliveredAt = nowIso();
        message.error.clear();
        (void)journal_->updateAgentMessage(message);
        if (message.digestFirst > 0)
            host_->teamDigestDelivered(message);
    }
    return agent_messaging::deliveryText(pending);
}

QString AgentBroker::referenceBlock(const QString& sessionId, const QString& text) const {
    // `#4821` or `@agent/4821`, the form the conversation header and sidebar show.
    static const QRegularExpression reference(
        QStringLiteral("(?<![\\w#@/])(?:#|@agent/)([1-9][0-9]{3,4})(?!\\d)"));
    QStringList seen;
    QList<AgentConversation> conversations;
    for (auto match = reference.globalMatch(text); match.hasNext();) {
        const QString number = match.next().captured(1);
        if (seen.contains(number))
            continue;
        seen.append(number);
        const auto target = journal_->sessionForConversationNumber(number);
        if (!target || target->first == sessionId)
            continue;
        if (const auto conversation = host_->agentConversation(target->first);
            conversation && conversation->generation == target->second)
            conversations.append(*conversation);
    }
    return agent_messaging::referenceText(conversations);
}

void AgentBroker::noteToolCall(const QString& sessionId, const QString& type,
                               const QJsonObject& payload) {
    if (type == QStringLiteral("turn.completed") || type == QStringLiteral("runtime.stopped") ||
        type == QStringLiteral("user.message")) {
        toolCalls_.remove(sessionId);
        return;
    }
    if (type != QStringLiteral("item.started") && type != QStringLiteral("item.completed"))
        return;
    const QString itemId = payload.value(QStringLiteral("item_id")).toString();
    if (itemId.isEmpty())
        return;
    if (type == QStringLiteral("item.completed")) {
        if (auto calls = toolCalls_.find(sessionId); calls != toolCalls_.end()) {
            calls->remove(itemId);
            if (calls->isEmpty())
                toolCalls_.erase(calls);
        }
        return;
    }
    const QString itemType = payload.value(QStringLiteral("item_type")).toString();
    // The Claude sidecar reports every tool but Bash, MCP tools and wait loops included, as a
    // dynamicToolCall.
    const bool command = itemType == QStringLiteral("commandExecution");
    if (!command && itemType != QStringLiteral("dynamicToolCall") &&
        itemType != QStringLiteral("mcpToolCall") && itemType != QStringLiteral("webSearch"))
        return;
    QString tool = payload.value(QStringLiteral("item"))
                       .toObject()
                       .value(QStringLiteral("tool"))
                       .toString()
                       .simplified();
    // An MCP tool's name is mcp__<server>__<tool>; its last part says what it does.
    if (tool.startsWith(QStringLiteral("mcp__")))
        tool = tool.mid(tool.lastIndexOf(QStringLiteral("__")) + 2);
    const QString what = command ? QStringLiteral("a command")
                         : itemType == QStringLiteral("dynamicToolCall")
                             ? QStringLiteral("a tool")
                             : QStringLiteral("a tool call");
    toolCalls_[sessionId].insert(itemId, tool.isEmpty() || tool.size() > 60
                                             ? what
                                             : QStringLiteral("%1 (%2)").arg(what, tool));
}

void AgentBroker::noteEvent(const QString& sessionId, const qint64 generation, const QString& type,
                            const QJsonObject& payload) {
    if (type == QStringLiteral("conversation.checkout_ready")) {
        if (auto* timer = checkoutRetries_.take(sessionId)) {
            delete timer;
            scheduleDelivery(sessionId);
        }
    }
    // T-39: a waiting urgent message tries again when the receiver's state may have changed
    // (a tool call or an approval finished, a turn started); streamed text changes nothing.
    if (urgentWaiting_.contains(sessionId) && !type.endsWith(QStringLiteral(".delta")))
        scheduleDelivery(sessionId);
    noteToolCall(sessionId, type, payload);
    if (type == QStringLiteral("assistant.delta") || type == QStringLiteral("item.completed")) {
        auto origin = turns_.find(sessionId);
        if (origin == turns_.end() || !origin->automatic)
            return;
        const QString itemId = payload.value(QStringLiteral("item_id")).toString();
        if (type == QStringLiteral("assistant.delta")) {
            if (itemId != origin->lastItemId) {
                origin->lastItemId = itemId;
                origin->lastText.clear();
            }
            origin->lastText += payload.value(QStringLiteral("delta")).toString();
            return;
        }
        if (payload.value(QStringLiteral("item_type")).toString() != QStringLiteral("agentMessage"))
            return;
        const QJsonValue text =
            payload.contains(QStringLiteral("text"))
                ? payload.value(QStringLiteral("text"))
                : payload.value(QStringLiteral("item")).toObject().value(QStringLiteral("text"));
        origin->lastItemId = itemId;
        origin->lastText = text.toString();
        return;
    }
    if (type == QStringLiteral("user.message") &&
        payload.value(QStringLiteral("origin")).toString() != QStringLiteral("agent")) {
        userRequests_.insert(sessionId, payload.value(QStringLiteral("text")).toString());
        return;
    }
    if (type == QStringLiteral("turn.completed") || type == QStringLiteral("runtime.stopped")) {
        finishTurn(sessionId, generation,
                   type == QStringLiteral("runtime.stopped")
                       ? QStringLiteral("stopped")
                       : payload.value(QStringLiteral("status")).toString());
        scheduleDelivery(sessionId);
        return;
    }
    if (type == QStringLiteral("runtime.error")) {
        // A turn the provider refused to start ends with this alone, no turn.completed: its
        // requests would wait for an answer until they expire. The host says so on the
        // event and names the turn, because the event may be journaled late: an error
        // inside a turn that goes on, or one of an earlier turn, ends nothing here.
        const auto origin = turns_.constFind(sessionId);
        if (origin != turns_.cend() && origin->turn > 0 &&
            payload.value(QStringLiteral("turn_start_failed")).toBool() &&
            payload.value(QStringLiteral("turn_sequence")).toInteger() == origin->turn)
            finishTurn(sessionId, generation, QStringLiteral("failed"));
        scheduleDelivery(sessionId);
        return;
    }
    if (type == QStringLiteral("tasks.changed"))
        scheduleDelivery(sessionId);
}

QHash<QString, QJsonObject> AgentBroker::automaticTurnSenders() const {
    QHash<QString, QJsonObject> senders;
    for (auto it = turns_.cbegin(); it != turns_.cend(); ++it)
        if (it->automatic && !it->sender.value(QStringLiteral("number")).toString().isEmpty())
            senders.insert(it.key(), it->sender);
    return senders;
}

void AgentBroker::expireOverdue() {
    for (AgentMessageRecord message :
         journal_->overdueAgentRequests(QDateTime::currentDateTimeUtc())) {
        markState(message, QStringLiteral("expired"), QStringLiteral("no_reply_in_time"));
        notice(message, QStringLiteral("expired"), QStringLiteral("no_reply_in_time"));
    }
}

void AgentBroker::keepOneTurn(QList<AgentMessageRecord>& messages) {
    QList<AgentMessageRecord> turn;
    qsizetype bytes = 0;
    for (AgentMessageRecord& message : messages) {
        const qsizetype cost = deliveryCost(message);
        if (cost > maximumDeliveryBytes) {
            // Accepted before send measured it this way; it can never fit a turn.
            markState(message, QStringLiteral("failed"), QStringLiteral("message_too_large"));
            notice(message, QStringLiteral("failed"), QStringLiteral("message_too_large"));
            continue;
        }
        if (bytes + cost > maximumDeliveryBytes)
            break;
        bytes += cost;
        turn.append(message);
    }
    messages = std::move(turn);
}

void AgentBroker::markState(AgentMessageRecord& message, const QString& state,
                            const QString& reason) {
    message.state = state;
    message.error = reason;
    QString error;
    if (!journal_->updateAgentMessage(message, &error))
        qWarning("Unable to record agent message %s as %s: %s", qUtf8Printable(message.id),
                 qUtf8Printable(state), qUtf8Printable(error));
}

void AgentBroker::notice(const AgentMessageRecord& message, const QString& state,
                         const QString& reason) {
    const QJsonObject common{{QStringLiteral("message_id"), message.id},
                             {QStringLiteral("kind"), message.kind},
                             {QStringLiteral("state"), state},
                             {QStringLiteral("reason"), reason}};
    QJsonObject outgoing = common;
    outgoing.insert(QStringLiteral("direction"), QStringLiteral("outgoing"));
    outgoing.insert(QStringLiteral("peer_number"), message.toNumber);
    host_->appendAgentNotice(message.fromSession, message.fromGeneration, outgoing);
    // The notice is for the reader of the transcript; the sending agent's turn has ended.
    // A team has no conversation to tell; it hears of a review request nobody will answer.
    if ((state == QStringLiteral("failed") || state == QStringLiteral("expired")) &&
        (!message.fromSession.isEmpty() || teamReviewRequest(message)))
        host_->agentMessageFailed(message, reason);
    if (state != QStringLiteral("held") && state != QStringLiteral("released") &&
        !message.delivery.startsWith("user_authorized:"))
        return;
    QJsonObject incoming = common;
    incoming.insert(QStringLiteral("direction"), QStringLiteral("incoming"));
    incoming.insert(QStringLiteral("peer_number"), message.fromNumber);
    incoming.insert(QStringLiteral("peer_title"), message.fromTitle);
    host_->appendAgentNotice(message.toSession, message.toGeneration, incoming);
}

void AgentBroker::forget(const QString& sessionId) {
    const QString prefix = sessionId + QLatin1Char(':');
    for (auto it = tokenBySession_.begin(); it != tokenBySession_.end();) {
        if (it.key().startsWith(prefix)) {
            sessionByToken_.remove(it.value());
            it = tokenBySession_.erase(it);
        } else {
            ++it;
        }
    }
    turns_.remove(sessionId);
    pendingDeliveries_.remove(sessionId);
    delete checkoutRetries_.take(sessionId);
    heldDeliveries_.remove(sessionId);
    delete leaderHolds_.take(sessionId);
    urgentWaiting_.remove(sessionId);
    toolCalls_.remove(sessionId);
    reviewSnapshots_.remove(sessionId);
    snapshotEpochs_.remove(sessionId);
    userRequests_.remove(sessionId);
    recordedBranches_.remove(sessionId);
}

void AgentBroker::resume() {
    expireOverdue();
    for (const QString& sessionId : journal_->sessionsWithQueuedAgentMessages())
        scheduleDelivery(sessionId);
}

} // namespace faifocode::daemon
