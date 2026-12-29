#include "BrowserAgentInstructions.h"
#include "BrowserToolLaunch.h"
#include "ComputerAgentInstructions.h"
#include "browser/BrowserTabLaunch.h"
#include "providers/acp/AcpAdapter.h"
#include "providers/acp/AcpToolItem.h"
#include "runtime/ResponseGuidance.h"
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <utility>
namespace {
constexpr qsizetype maximumImageBytes = 4 * 1024 * 1024;
QJsonObject occupancyTokenUsage(const QJsonObject& source) {
    QJsonObject usage = source.value(QStringLiteral("tokenUsage")).toObject();
    if (usage.isEmpty())
        usage = source.value(QStringLiteral("usage")).toObject();
    const QJsonObject last = usage.value(QStringLiteral("last")).toObject();
    qint64 used = last.value(QStringLiteral("totalTokens"))
                      .toInteger(last.value(QStringLiteral("total_tokens")).toInteger(-1));
    qint64 limit = usage.value(QStringLiteral("modelContextWindow"))
                       .toInteger(usage.value(QStringLiteral("model_context_window")).toInteger(0));
    if (used < 0) {
        used = source.value(QStringLiteral("used"))
                   .toInteger(usage.value(QStringLiteral("used")).toInteger(-1));
    }
    if (limit <= 0) {
        limit = source.value(QStringLiteral("size"))
                    .toInteger(usage.value(QStringLiteral("size")).toInteger(0));
    }
    if (used < 0 || limit <= 0)
        return {};
    return {{QStringLiteral("last"), QJsonObject{{QStringLiteral("totalTokens"), used}}},
            {QStringLiteral("modelContextWindow"), limit}};
}

QString mimeForPath(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("jpg") || suffix == QStringLiteral("jpeg"))
        return QStringLiteral("image/jpeg");
    return QStringLiteral("image/png");
}

} // namespace

namespace faifocode::daemon {
void AcpAdapter::call(const QString& method, const QJsonObject& params, Callback callback,
                      DispatchGuard beforeDispatch) {
    if (routeIsolatedCall(method, params, callback, beforeDispatch))
        return;
    if (!isAvailable()) {
        callback({}, missingMessage());
        return;
    }
    if (!ready_) {
        queued_.append({method, params, std::move(callback), std::move(beforeDispatch)});
        ensureStarted();
        return;
    }
    if (method == QStringLiteral("turn/start"))
        startTurn(params, std::move(callback), std::move(beforeDispatch));
    else if (method == QStringLiteral("turn/interrupt"))
        interruptTurn(params, std::move(callback));
    else
        sendCall(method, params, std::move(callback));
}

void AcpAdapter::startTurn(const QJsonObject& params, Callback callback,
                           DispatchGuard beforeDispatch) {
    const QString sessionId = params.value(QStringLiteral("sessionId")).toString();
    const QString cwd = params.value(QStringLiteral("cwd")).toString();
    if (sessionId.isEmpty() || cwd.isEmpty()) {
        callback({}, QStringLiteral("%1 turn is missing a session or worktree.").arg(label_));
        return;
    }
    // One turn at a time per session: a second start would drop the running turn's state, and its
    // still-pending prompt reply would then complete the new turn.
    if (turns_.contains(sessionId) || startingSessions_.contains(sessionId)) {
        callback({}, QStringLiteral("A %1 turn is already running for this session.").arg(label_));
        return;
    }
    startingSessions_.insert(sessionId);
    browserTabChannels_.insert(
        sessionId, params.value(QLatin1String(browser_tab::channelParameter)).toObject());
    permissionBySession_.insert(sessionId, params.value(QStringLiteral("permission")).toString());
    if (const QJsonObject server = params.value(QStringLiteral("agentMcpServer")).toObject();
        server.isEmpty()) {
        agentServers_.remove(sessionId);
        agentInstructions_.remove(sessionId);
    } else {
        agentServers_.insert(sessionId, server);
        agentInstructions_.insert(sessionId,
                                  params.value(QStringLiteral("agentInstructions")).toString());
    }
    ensureAcpSession(
        sessionId, cwd, params.value(QStringLiteral("resume")).toString(),
        params.value(QStringLiteral("model")).toString(), params.value("desktopRetry").toBool(),
        [this, params, callback = std::move(callback), sessionId,
         beforeDispatch = std::move(beforeDispatch)](const QJsonObject& result,
                                                     const QString& error) {
            const auto settle = [this, params, callback, sessionId, beforeDispatch,
                                 acpId = result.value(QStringLiteral("sessionId")).toString()](
                                    const QString& failure) {
                startingSessions_.remove(sessionId);
                if (cancelledPreparations_.remove(sessionId)) {
                    callback({}, QStringLiteral("Turn preparation was stopped."));
                    return;
                }
                if (!failure.isEmpty()) {
                    callback({}, failure);
                    return;
                }
                beginPrompt(params, acpId, callback, beforeDispatch);
            };
            if (!error.isEmpty() || cancelledPreparations_.contains(sessionId) ||
                !params.value(QStringLiteral("compact")).toBool()) {
                settle(error.isEmpty() ? QString{} : sessionError(error));
                return;
            }
            // A new ACP session has none of the history the user asked to compact.
            const QString loaded = result.value(QStringLiteral("sessionId")).toString();
            if (loaded != params.value(QStringLiteral("resume")).toString()) {
                settle(QStringLiteral("%1 could not reopen this conversation's history, so "
                                      "there is nothing to compact.")
                           .arg(label_));
                return;
            }
            awaitCompactCommand(loaded, settle);
        });
}

void AcpAdapter::beginPrompt(const QJsonObject& params, const QString& acpSessionId,
                             const Callback& callback, const DispatchGuard& beforeDispatch) {
    const QString sessionId = params.value(QStringLiteral("sessionId")).toString();
    TurnState turn;
    turn.faifocodeSessionId = sessionId;
    turn.acpSessionId = acpSessionId;
    // Unique across restarts: a transcript joins items by id, so an id a later
    // process reuses would land this turn's text in an earlier turn.
    turn.turnId = QStringLiteral("%1-turn-%2-%3")
                      .arg(name())
                      .arg(nextTurnNumber_++)
                      .arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
    turn.itemId = QStringLiteral("%1-answer-%2-0").arg(name(), turn.turnId);
    turn.permission = permissionBySession_.value(sessionId);
    turns_.insert(sessionId, turn);
    QJsonObject reply{
        {QStringLiteral("turn"), QJsonObject{{QStringLiteral("id"), turn.turnId}}},
        {QStringLiteral("thread"), QJsonObject{{QStringLiteral("id"), turn.acpSessionId}}}};
    if (isolatedWorker_)
        reply.insert("managedTransportEpoch", params.value("managedTransportEpoch"));
    const auto dispatchError = sendPrompt(turn, params, beforeDispatch);
    if (!dispatchError.isEmpty()) {
        turns_.remove(sessionId);
        callback({}, dispatchError);
        return;
    }
    callback(reply, {});
    emit canonicalEvent(sessionId, QStringLiteral("turn.started"),
                        {{QStringLiteral("turn_id"), turn.turnId},
                         {QStringLiteral("thread_id"), turn.acpSessionId}});
}

QString AcpAdapter::sendPrompt(const TurnState& turn, const QJsonObject& params,
                               DispatchGuard beforeDispatch) {
    // ACP has no system-prompt field. Supply host context as a separate block;
    // the journal and user prompt remain unchanged, including image attachments.
    // A compaction is the agent's own command: one text block, with nothing added to it.
    const bool compact = params.value(QStringLiteral("compact")).toBool();
    auto prompt =
        compact
            ? QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                     {QStringLiteral("text"), QLatin1Char('/') + compactCommand()}}}
            : promptContent(params);
    QString hostText =
        browser_tools::hostAgentInstructions(browserSessions_.contains(turn.faifocodeSessionId)) +
        QStringLiteral("\n\n") +
        computer_tools::agentInstructions(computerSessions_.contains(turn.faifocodeSessionId));
    const bool agentTools = agentSessions_.contains(turn.faifocodeSessionId);
    if (agentTools && !agentInstructions_.value(turn.faifocodeSessionId).isEmpty())
        hostText += QStringLiteral("\n\n") + agentInstructions_.value(turn.faifocodeSessionId);
    hostText = withResponseGuidance(hostText, agentTools, params.value("teamRole") == "reviewer");
    const auto guidanceKey = qMakePair(turn.faifocodeSessionId, turn.acpSessionId);
    const auto digest = QCryptographicHash::hash(hostText.toUtf8(), QCryptographicHash::Sha256);
    const bool sendGuidance =
        !compact && guidanceOwner_->sentHostGuidance_.value(guidanceKey) != digest;
    if (sendGuidance)
        prompt.prepend(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                   {QStringLiteral("text"), hostText}});
    if (compact && !advertisesCompact_.value(turn.acpSessionId))
        return compactUnavailable();
    if (beforeDispatch) {
        const auto error = process_->state() != QProcess::Running
                               ? QStringLiteral("The provider transport is no longer running.")
                               : beforeDispatch();
        if (!error.isEmpty())
            return error;
    }
    sendCall(QStringLiteral("session/prompt"),
             {{QStringLiteral("sessionId"), turn.acpSessionId}, {QStringLiteral("prompt"), prompt}},
             [this, sessionId = turn.faifocodeSessionId, guidanceKey, digest, sendGuidance,
              compact](const QJsonObject& result, const QString& error) {
                 auto it = turns_.find(sessionId);
                 if (it == turns_.end())
                     return;
                 if (!error.isEmpty()) {
                     finishTurn(sessionId, QStringLiteral("failed"), turnFailureMessage(error));
                     return;
                 }
                 if (isFailureText(it->assistantText)) {
                     finishTurn(sessionId, QStringLiteral("failed"),
                                turnFailureMessage(it->assistantText));
                     return;
                 }
                 emitContextUsage(sessionId, result);
                 const QString stop = result.value(QStringLiteral("stopReason")).toString();
                 if (sendGuidance && stop != "cancelled" && stop != "interrupted")
                     guidanceOwner_->sentHostGuidance_.insert(guidanceKey, digest);
                 // A summary may drop the host guidance; the next turn supplies it again.
                 if (compact)
                     guidanceOwner_->sentHostGuidance_.remove(guidanceKey);
                 finishTurn(sessionId, stop == QStringLiteral("cancelled") ||
                                               stop == QStringLiteral("interrupted")
                                           ? QStringLiteral("interrupted")
                                           : QStringLiteral("completed"));
             });
    return {};
}

QJsonArray AcpAdapter::promptContent(const QJsonObject& params) const {
    QJsonArray prompt;
    const QString text = params.value(QStringLiteral("prompt")).toString();
    if (!text.isEmpty())
        prompt.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                  {QStringLiteral("text"), text}});
    for (const QJsonValue& value : params.value(QStringLiteral("images")).toArray()) {
        const QString path = value.toString();
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray bytes = file.read(maximumImageBytes + 1);
        if (bytes.isEmpty() || bytes.size() > maximumImageBytes)
            continue;
        prompt.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                                  {QStringLiteral("mimeType"), mimeForPath(path)},
                                  {QStringLiteral("data"), QString::fromLatin1(bytes.toBase64())}});
    }
    if (prompt.isEmpty())
        prompt.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                  {QStringLiteral("text"), QStringLiteral(" ")}});
    return prompt;
}

void AcpAdapter::interruptTurn(const QJsonObject& params, Callback callback) {
    const QString sessionId = params.value(QStringLiteral("sessionId")).toString();
    const QString acpId = acpSessionByFaifoCode_.value(sessionId);
    if (acpId.isEmpty()) {
        callback(
            {},
            QStringLiteral("The %1 session has no active ACP session to interrupt.").arg(label_));
        return;
    }
    auto turn = turns_.find(sessionId);
    if (turn != turns_.end())
        turn->interrupted = true;
    cancelPermissions(sessionId);
    sendObject({{"jsonrpc", "2.0"},
                {"method", "session/cancel"},
                {"params", QJsonObject{{"sessionId", acpId}}}});
    callback({}, {});
    // A compaction still waiting for the agent's commands has no prompt to cancel. It ends after
    // the caller has recorded the stop.
    QTimer::singleShot(0, this, [this, acpId] {
        settleCompactWaits(acpId, QStringLiteral("The compaction was stopped."));
    });
}

void AcpAdapter::finishTurn(const QString& faifocodeSessionId, const QString& status,
                            const QString& errorMessage) {
    const auto it = turns_.find(faifocodeSessionId);
    if (it == turns_.end())
        return;
    cancelPermissions(faifocodeSessionId);
    const TurnState turn = it.value();
    turns_.erase(it);
    TurnState ended = turn;
    endThought(ended,
               turn.interrupted ? QStringLiteral("interrupted") : QStringLiteral("completed"));
    if (const QString signal = browserSessions_.value(faifocodeSessionId);
        !signal.isEmpty() && !browser_tools::signalTurnEnd(signal))
        qWarning("Unable to signal the browser server that a turn of %s ended",
                 qUtf8Printable(faifocodeSessionId));
    // The last stretch of text is the answer; a turn that ended on a tool call answers with
    // the stretch before it.
    QString answerId = turn.itemId;
    QString answer = turn.assistantText;
    if (answer.isEmpty()) {
        answerId = turn.lastTextId;
        answer = turn.lastText;
    }
    if (!answer.isEmpty() && !isFailureText(answer)) {
        emit canonicalEvent(
            faifocodeSessionId, QStringLiteral("item.completed"),
            {{QStringLiteral("item_id"), answerId},
             {QStringLiteral("item_type"), QStringLiteral("agentMessage")},
             {QStringLiteral("text"), answer},
             {QStringLiteral("item"),
              QJsonObject{{QStringLiteral("id"), answerId},
                          {QStringLiteral("type"), QStringLiteral("agentMessage")},
                          {QStringLiteral("phase"), QStringLiteral("final_answer")},
                          {QStringLiteral("text"), answer},
                          {QStringLiteral("status"), QStringLiteral("completed")}}}});
    }
    if (!turn.interrupted && !errorMessage.isEmpty()) {
        QJsonObject payload{{QStringLiteral("message"), errorMessage}};
        if (const qint64 resetsAt = failureResetsAt(errorMessage); resetsAt > 0)
            payload.insert(QStringLiteral("resets_at"), resetsAt);
        emit canonicalEvent(faifocodeSessionId, QStringLiteral("runtime.error"), payload);
    }
    emit canonicalEvent(
        faifocodeSessionId, QStringLiteral("turn.completed"),
        {{QStringLiteral("status"), turn.interrupted ? QStringLiteral("interrupted") : status},
         {QStringLiteral("thread_id"), turn.acpSessionId}});
}

void AcpAdapter::startThought(TurnState& turn) {
    if (!turn.thoughtId.isEmpty())
        return;
    turn.thoughtId =
        QStringLiteral("%1-thought-%2-%3").arg(name(), turn.turnId).arg(++turn.thoughts);
    emitThought(turn, turn.thoughtId, QStringLiteral("item.started"), QStringLiteral("inProgress"));
}

void AcpAdapter::endThought(TurnState& turn, const QString& status) {
    if (turn.thoughtId.isEmpty())
        return;
    emitThought(turn, std::exchange(turn.thoughtId, {}), QStringLiteral("item.completed"), status);
}

void AcpAdapter::emitThought(const TurnState& turn, const QString& itemId, const QString& type,
                             const QString& status) {
    emit canonicalEvent(
        turn.faifocodeSessionId, type,
        {{QStringLiteral("item_id"), itemId},
         {QStringLiteral("item_type"), QStringLiteral("reasoning")},
         {QStringLiteral("item"), QJsonObject{{QStringLiteral("id"), itemId},
                                              {QStringLiteral("type"), QStringLiteral("reasoning")},
                                              {QStringLiteral("statusOnly"), true},
                                              {QStringLiteral("status"), status}}}});
}

void AcpAdapter::endTextSegment(TurnState& turn) {
    // Text held as a possible failure stays with the turn until it reads otherwise.
    if (turn.assistantText.isEmpty() || turn.heldAssistant)
        return;
    emit canonicalEvent(turn.faifocodeSessionId, QStringLiteral("item.completed"),
                        {{QStringLiteral("item_id"), turn.itemId},
                         {QStringLiteral("item_type"), QStringLiteral("agentMessage")},
                         {QStringLiteral("text"), turn.assistantText},
                         {QStringLiteral("item"),
                          QJsonObject{{QStringLiteral("id"), turn.itemId},
                                      {QStringLiteral("type"), QStringLiteral("agentMessage")},
                                      {QStringLiteral("phase"), QStringLiteral("commentary")},
                                      {QStringLiteral("text"), turn.assistantText},
                                      {QStringLiteral("status"), QStringLiteral("completed")}}}});
    turn.lastTextId = turn.itemId;
    turn.lastText = turn.assistantText;
    turn.assistantText.clear();
    turn.itemId =
        QStringLiteral("%1-answer-%2-%3").arg(name(), turn.turnId).arg(++turn.textSegment);
}

void AcpAdapter::emitContextUsage(const QString& sessionId, const QJsonObject& source) {
    const QJsonObject usage = occupancyTokenUsage(source);
    if (sessionId.isEmpty() || usage.isEmpty())
        return;
    emit canonicalEvent(sessionId, QStringLiteral("usage.context"),
                        {{QStringLiteral("tokenUsage"), usage}});
}

void AcpAdapter::handleSessionUpdate(const QJsonObject& params) {
    QJsonObject update = params.value(QStringLiteral("update")).toObject();
    if (update.isEmpty() && params.contains(QStringLiteral("sessionUpdate")))
        update = params;
    const QString acpId = params.value(QStringLiteral("sessionId")).toString();
    const QString kind = update.value(QStringLiteral("sessionUpdate")).toString();
    if (kind == QStringLiteral("available_commands_update")) {
        noteAvailableCommands(acpId, update);
        return;
    }
    const QString sessionId = faifocodeByAcp_.value(acpId);
    if (sessionId.isEmpty())
        return;
    if (kind == QStringLiteral("usage_update")) {
        emitContextUsage(sessionId, update);
        return;
    }
    auto it = turns_.find(sessionId);
    if (it == turns_.end())
        return;
    // ACP's thought stream says only that the agent is thinking; its content is dropped.
    if (kind == QStringLiteral("agent_thought_chunk")) {
        startThought(*it);
        return;
    }
    if (kind == QStringLiteral("agent_message_chunk") || kind == QStringLiteral("tool_call") ||
        kind == QStringLiteral("tool_call_update") || kind == QStringLiteral("plan"))
        endThought(*it, QStringLiteral("completed"));
    if (kind == QStringLiteral("agent_message_chunk")) {
        const QString delta = update.value(QStringLiteral("content"))
                                  .toObject()
                                  .value(QStringLiteral("text"))
                                  .toString();
        if (delta.isEmpty())
            return;
        const QString combined = it->assistantText + delta;
        if (holdAssistantText(combined)) {
            it->assistantText = combined;
            it->heldAssistant = true;
            return;
        }
        QString outgoing = delta;
        if (it->heldAssistant) {
            outgoing = combined;
            it->assistantText.clear();
            it->heldAssistant = false;
        }
        if (outgoing.isEmpty())
            return;
        if (it->assistantText.isEmpty()) {
            emit canonicalEvent(
                sessionId, QStringLiteral("item.started"),
                {{QStringLiteral("item_id"), it->itemId},
                 {QStringLiteral("item_type"), QStringLiteral("agentMessage")},
                 {QStringLiteral("item"),
                  QJsonObject{{QStringLiteral("id"), it->itemId},
                              {QStringLiteral("type"), QStringLiteral("agentMessage")},
                              {QStringLiteral("phase"), QStringLiteral("commentary")},
                              {QStringLiteral("text"), QString()},
                              {QStringLiteral("status"), QStringLiteral("inProgress")}}}});
        }
        it->assistantText += outgoing;
        emit canonicalEvent(
            sessionId, QStringLiteral("assistant.delta"),
            {{QStringLiteral("item_id"), it->itemId}, {QStringLiteral("delta"), outgoing}});
        return;
    }
    if (kind == QStringLiteral("tool_call") || kind == QStringLiteral("tool_call_update")) {
        const QString toolId = update.value("toolCallId").toString();
        if (toolId.isEmpty())
            return;
        endTextSegment(*it);
        auto& raw = it->toolItems[toolId];
        raw = acpToolUpdate(raw, update);
        const auto item = acpToolItem(raw);
        if (item.isEmpty())
            return;
        const auto status = item.value("status").toString();
        emit canonicalEvent(
            sessionId, status == "inProgress" ? "item.started" : "item.completed",
            {{"item_id", toolId}, {"item_type", item.value("type")}, {"item", item}});
        return;
    }
    if (kind == "plan") {
        endTextSegment(*it);
        const QJsonObject item{{"id", it->turnId + ":plan"},
                               {"type", "dynamicToolCall"},
                               {"tool", "Plan"},
                               {"status", "completed"},
                               {"entries", update.value("entries")}};
        emit canonicalEvent(sessionId, "item.completed",
                            {{"item_id", item.value("id")}, {"item", item}});
    }
}

} // namespace faifocode::daemon
