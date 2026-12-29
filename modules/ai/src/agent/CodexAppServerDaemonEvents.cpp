#include "BrowserAgentInstructions.h"
#include "agent/ApprovalDetails.h"
#include "agent/CodexAppServer.h"
#include "agent/DaemonAgentNotes.h"
#include "agent/DaemonTranscriptNotices.h"

#include "agent/DaemonTranscriptProjection.h"
#include <algorithm>

#include "CodexBrowserTools.h"
#include "CodexLaunchReloader.h"
#include "CodexServerRequests.h"
#include "DaemonClient.h"
#include "TranscriptVisibility.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTimer>

#include <utility>

// Daemon mode: journal events and approvals projected into Codex-shaped notifications.

namespace faifocode {
namespace {

// A finished turn's question, in the fields session.list uses (session.open_question/1).
// A request that no longer holds (another checkout, generation or turn) keeps its choices to
// itself, as SessionHost::openQuestion does.
QJsonObject openQuestionOf(const QJsonObject& completed, const qint64 turn, const QString& askedAt,
                           const bool active) {
    if (!completed.value(QStringLiteral("awaiting_reply")).toBool())
        return {};
    QJsonObject question{{"turn_sequence", turn}, {"asked_at", askedAt}};
    const auto decision =
        active ? completed.value(QStringLiteral("decision_request")).toObject() : QJsonObject{};
    for (const char* key : {"summary", "context", "choices", "request_id", "revision",
                            "team_decision_id", "pull_request_url"})
        if (const auto value = decision.value(QLatin1String(key)); !value.isUndefined())
            question.insert(QLatin1String(key), value);
    if (!decision.isEmpty())
        question.insert("expected_context_revision", decision.value("context_revision"));
    else if (const auto summary = completed.value("question_summary"); !summary.isUndefined())
        question.insert("summary", summary);
    return question;
}

} // namespace

void CodexAppServer::consumeDaemonEvent(const QJsonObject& envelope) {
    const QString sessionId = envelope.value(QStringLiteral("session_id")).toString();
    auto found = daemonSessions_.find(sessionId);
    if (found == daemonSessions_.end()) {
        queueDaemonDiscovery(envelope);
        return;
    }
    if (envelope.value("session_generation").toInteger(found->generation) != found->generation)
        return;
    if (envelope.value("payload").toObject().value("event_type") == "session.deleted") {
        dispatchDaemonEvent(envelope);
        return;
    }
    if (found->replaying) {
        const qint64 cursor = envelope.value(QStringLiteral("cursor")).toInteger();
        found->deferredCursor = std::max(found->deferredCursor, cursor);
        if (daemonHasTranscriptWindow_) {
            if (found->windowOverflow || found->deferredEvents.contains(cursor))
                return;
            const auto bytes = QJsonDocument(envelope).toJson(QJsonDocument::Compact).size();
            if (found->deferredEvents.size() >= 128 || found->deferredBytes + bytes > 512 * 1024) {
                found->windowOverflow = true;
                found->deferredEvents.clear();
                found->deferredBytes = 0;
                return;
            }
            found->deferredBytes += bytes;
        }
        found->deferredEvents.insert(cursor, envelope);
        return;
    }
    dispatchDaemonEvent(envelope);
}

void CodexAppServer::finishDaemonReplay(const QString& sessionId) {
    restoringDaemonSessions_.remove(sessionId);
    const bool scheduledRestore = activeDaemonRestoreSession_ == sessionId;
    if (scheduledRestore) {
        activeDaemonRestoreSession_.clear();
    }
    auto found = daemonSessions_.find(sessionId);
    if (found == daemonSessions_.end()) {
        emit daemonSessionRestoreFinished(sessionId);
        if (scheduledRestore) {
            QTimer::singleShot(0, this, &CodexAppServer::restoreNextDaemonSession);
        } else if (!daemonSessionListInFlight_ && restoringDaemonSessions_.isEmpty()) {
            setRestoring(false);
        }
        return;
    }
    const auto deferred = std::exchange(found->deferredEvents, {});
    found->replaying = false;
    found->replayRequestInFlight = false;
    for (const QJsonObject& event : deferred) {
        dispatchDaemonEvent(event);
    }
    emit daemonSessionRestoreFinished(sessionId);
    if (scheduledRestore) {
        QTimer::singleShot(0, this, &CodexAppServer::restoreNextDaemonSession);
    } else if (!daemonSessionListInFlight_ && restoringDaemonSessions_.isEmpty()) {
        setRestoring(false);
    }
}

void CodexAppServer::dispatchDaemonEvent(const QJsonObject& envelope) {
    const QString sessionId = envelope.value(QStringLiteral("session_id")).toString();
    auto found = daemonSessions_.find(sessionId);
    if (found == daemonSessions_.end()) {
        return;
    }
    const qint64 generation =
        envelope.value(QStringLiteral("session_generation")).toInteger(found->generation);
    const qint64 cursor = envelope.value(QStringLiteral("cursor")).toInteger();
    if (generation != found->generation || cursor <= found->cursor) {
        return;
    }
    found->cursor = cursor;
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
    const QString type = payload.value(QStringLiteral("event_type")).toString();
    const QJsonObject data = payload.value(QStringLiteral("data")).toObject();
    // Time and size the turn from the daemon's own journal, so a late or replayed end reads
    // as it does after a reload.
    const qint64 sequence = envelope.value(QStringLiteral("turn_sequence")).toInteger();
    const QDateTime sentAt = QDateTime::fromString(
        envelope.value(QStringLiteral("sent_at")).toString(), Qt::ISODateWithMs);
    if (agent_message::daemonTurnStarts(type) && sequence != found->turnSequence) {
        found->turnSequence = sequence;
        found->turnStartedAt = sentAt;
        found->turnContextTokens = -1;
        found->turnReport = {};
    }
    // Only a published scope projection refreshes the pane. Legacy tool updates are
    // cached for their matching terminal row, never shown while the turn is open.
    if (type == QStringLiteral("work_report.updated")) {
        if (sequence == found->turnSequence)
            found->turnReport =
                data.value(QStringLiteral("scope_only")).toBool() ? QJsonObject{} : data;
        if (data.value(QStringLiteral("scope_only")).toBool())
            emit notificationReceived(QStringLiteral("daemon/workReport"),
                                      {{QStringLiteral("threadId"), sessionId},
                                       {QStringLiteral("report"), data},
                                       {QStringLiteral("currentTurn"), false}});
        return;
    }
    if (type == QStringLiteral("usage.context") && sequence == found->turnSequence)
        found->turnContextTokens = agent_message::daemonContextTokens(data);
    const auto emitNotice = [&] {
        agent_message::TurnFacts turn;
        if (type == QStringLiteral("turn.completed") && sequence == found->turnSequence) {
            if (found->turnStartedAt.isValid() && sentAt.isValid())
                turn.durationMs = found->turnStartedAt.msecsTo(sentAt);
            turn.contextTokens = found->turnContextTokens;
        }
        auto notice = agent_message::daemonEventNotice(
            type, data, agent_message::daemonNoticeItemId(cursor), {}, turn);
        if (turn.durationMs >= 0)
            notice.insert(QStringLiteral("durationMs"), turn.durationMs);
        if (turn.contextTokens >= 0)
            notice.insert(QStringLiteral("contextTokens"), turn.contextTokens);
        if (notice.isEmpty())
            return;
        if (type == QStringLiteral("turn.completed")) {
            QJsonObject report =
                data.contains(QStringLiteral("work_report"))
                    ? data.value(QStringLiteral("work_report")).toObject()
                    : (sequence == found->turnSequence ? found->turnReport : QJsonObject{});
            if (!report.isEmpty()) {
                notice.insert(QStringLiteral("workReport"), report.toVariantMap());
                report.insert(QStringLiteral("terminal_status"),
                              data.value(QStringLiteral("status")));
                emit notificationReceived(QStringLiteral("daemon/workReport"),
                                          {{QStringLiteral("threadId"), sessionId},
                                           {QStringLiteral("report"), report},
                                           {QStringLiteral("currentTurn"), false}});
            }
        }
        if (daemonHasTranscriptWindow_ &&
            (!found->windowReady || sessionId != daemonRestorePrioritySession_)) {
            if (found->windowReady) {
                found->windowReady = false;
                emit daemonTranscriptInvalidated(sessionId);
            }
            return;
        }
        notice.insert("messageKey",
                      agent_message::daemonMessageKey(envelope.value("turn_sequence").toInteger(),
                                                      notice.value("itemId").toString()));
        notice.insert("turnId",
                      agent_message::daemonTurnId(envelope.value("turn_sequence").toInteger()));
        emit notificationReceived("daemon/providerNotice",
                                  {{"threadId", sessionId},
                                   {"itemId", notice.value("itemId").toString()},
                                   {"presentation", QJsonObject::fromVariantMap(notice)}});
    };
    if (type != "turn.completed")
        emitNotice();

    if (type == "session.deleted") {
        daemonSessions_.remove(sessionId);
        emit daemonSessionDeleted(sessionId, generation);
        return;
    }
    if (type == "session.configuration_changed") {
        const auto effective = data.value("effective").toObject();
        found->options.insert("model", effective.value("model"));
        found->options.insert("effort", effective.value("effort"));
        QJsonObject settings = data;
        settings.insert("threadId", sessionId);
        emit notificationReceived("daemon/configurationChanged", settings);
        return;
    }
    if (type == "conversation.context_changed") {
        found->contextRevision = data.value("context_revision").toInteger(found->contextRevision);
        const qint64 revision = found->contextRevision;
        emit notificationReceived("daemon/decisionSettled", {{"threadId", sessionId}});
        emit executionContextMoved(sessionId, revision);
        executionWorktreeCommand(
            sessionId, "session.worktrees", {{"limit", 1}},
            [this, sessionId, revision](const QJsonObject& reply, const QString& error) {
                if (!error.isEmpty())
                    emit executionContextUnavailable(sessionId, revision,
                                                     reply.value("error_code").toString());
            });
        return;
    }
    if (type == "conversation.checkout_blocked" || type == "conversation.checkout_ready")
        executionWorktreeCommand(sessionId, "session.worktrees", {{"limit", 1}},
                                 [](const QJsonObject&, const QString&) {});
    if (type == QStringLiteral("user.message")) {
        // Every client lists conversations by the daemon's turn start, including background
        // ones whose transcript events are skipped below.
        emit notificationReceived(QStringLiteral("daemon/turnStartedAt"),
                                  {{QStringLiteral("threadId"), sessionId},
                                   {QStringLiteral("startedAt"), envelope.value("sent_at")}});
        // The sidebar names the conversation whose message started this turn, if any.
        QJsonObject sender;
        if (data.value(QStringLiteral("origin")).toString() == QStringLiteral("agent")) {
            const QJsonObject first =
                data.value(QStringLiteral("agent_messages")).toArray().first().toObject();
            sender = {{QStringLiteral("number"), first.value(QStringLiteral("from_number"))},
                      {QStringLiteral("title"), first.value(QStringLiteral("from_title"))},
                      {QStringLiteral("kind"), first.value(QStringLiteral("kind"))}};
        }
        emit notificationReceived(
            QStringLiteral("daemon/agentTurn"),
            {{QStringLiteral("threadId"), sessionId}, {QStringLiteral("sender"), sender}});
    }
    if (type == QStringLiteral("session.renamed")) {
        emit notificationReceived(
            QStringLiteral("thread/name/updated"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("threadName"), data.value(QStringLiteral("title"))},
             {QStringLiteral("customTitle"), data.value(QStringLiteral("custom_title")).toBool()}});
        return;
    }
    if (type == QStringLiteral("usage.context")) {
        emit notificationReceived(
            QStringLiteral("thread/tokenUsage/updated"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("tokenUsage"), data.value(QStringLiteral("tokenUsage"))}});
        return;
    }
    if (type == QStringLiteral("tasks.changed")) {
        emit notificationReceived(
            QStringLiteral("thread/backgroundTasks/updated"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("tasks"), data.value(QStringLiteral("tasks"))},
             {QStringLiteral("summary"), data.value(QStringLiteral("summary"))}});
        return;
    }
    if (type == QStringLiteral("usage.session")) {
        emit notificationReceived(QStringLiteral("thread/sessionUsage/updated"),
                                  {{"threadId", sessionId}, {"usage", data}});
        return;
    }
    if (type == QStringLiteral("usage.limits")) {
        emit notificationReceived(
            QStringLiteral("thread/planLimits/updated"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("limits"), data.value(QStringLiteral("limits"))}});
        return;
    }
    if (daemonHasTranscriptWindow_ && envelope.contains("turn_sequence")) {
        emit notificationReceived("daemon/eventScope",
                                  {{"threadId", sessionId},
                                   {"turnSequence", envelope.value("turn_sequence")},
                                   {"cursor", cursor}});
    }
    // Sidebar attention is metadata: retain it even when the transcript window is inactive.
    if (type == "approval.requested" || type == "approval.resolved" || type == "approval.expired" ||
        type == "question.answered" || type == "question.expired") {
        auto id = data.value("approval_id").toString();
        if (id.isEmpty())
            id = data.value("request_id").toString();
        emit notificationReceived("daemon/inputPending",
                                  {{"threadId", sessionId},
                                   {"requestId", id},
                                   {"pending", type == "approval.requested"}});
    }
    // Another client put the question away; inactive conversations hear it too.
    if (type == "decision.dismissed" && sequence == found->turnSequence)
        emit notificationReceived("daemon/questionDismissed", {{"threadId", sessionId}});
    // A state-only thought changes what the conversation is doing and adds no row, so it
    // is delivered without loading a transcript.
    if (type.startsWith(QStringLiteral("item.")) &&
        remote::transcript_visibility::statusOnly(data.value(QStringLiteral("item")).toObject())) {
        emit notificationReceived(type == QStringLiteral("item.started")
                                      ? QStringLiteral("item/started")
                                      : QStringLiteral("item/completed"),
                                  {{QStringLiteral("threadId"), sessionId},
                                   {QStringLiteral("item"), data.value(QStringLiteral("item"))}});
        return;
    }
    // Inactive conversations retain metadata, not a continuously growing copy of
    // their transcript. The next selection catches up the retained journal window.
    if (daemonHasTranscriptWindow_ &&
        (!found->windowReady || sessionId != daemonRestorePrioritySession_) &&
        (type == "assistant.delta" || type == "item.started" || type == "item.completed" ||
         type == "user.message" || type == "command.output_delta" || type == "approval.requested" ||
         type == "activity.group.summary" || type == "decision.dismissed" ||
         (type == "turn.completed" && data.contains("decision_request")))) {
        if (found->windowReady) {
            found->windowReady = false;
            emit daemonTranscriptInvalidated(sessionId);
        }
        if (type != "turn.completed")
            return;
    }
    if (found->windowReady && sessionId == daemonRestorePrioritySession_)
        found->windowCursor = cursor;
    // FaifoCode's own agents tools are team plumbing, not transcript rows (TranscriptVisibility.h).
    // The background task snapshot has its own notification above.
    if (type.startsWith(QStringLiteral("item.")) &&
        remote::transcript_visibility::hidden(type, data))
        return;
    const QJsonObject largeEvent = data.value(QStringLiteral("large_event")).toObject();
    if (!largeEvent.isEmpty()) {
        const quint64 epoch = found->windowEpoch;
        QJsonObject event{
            {QStringLiteral("session_id"), sessionId},
            {QStringLiteral("session_generation"), generation},
            {QStringLiteral("cursor"), cursor},
            {QStringLiteral("turn_sequence"), envelope.value(QStringLiteral("turn_sequence"))},
            {QStringLiteral("event_type"), type},
            {QStringLiteral("payload"), data}};
        resolveDaemonLargeEvents(
            sessionId, generation, epoch,
            {{QStringLiteral("events"), QJsonArray{event}},
             {QStringLiteral("partial_items"), QJsonArray{}}},
            [this, sessionId, type, cursor](const QJsonObject& page, const QString& failure) {
                if (!failure.isEmpty()) {
                    emit notificationReceived(QStringLiteral("error"),
                                              {{QStringLiteral("threadId"), sessionId},
                                               {QStringLiteral("error"), failure}});
                    return;
                }
                const QJsonObject resolved = page.value(QStringLiteral("events"))
                                                 .toArray()
                                                 .first()
                                                 .toObject()
                                                 .value(QStringLiteral("payload"))
                                                 .toObject();
                const QJsonObject item = resolved.value(QStringLiteral("item")).toObject();
                // A large internal call is known only once its item is whole.
                if (remote::transcript_visibility::internalTool(item))
                    return;
                if (item.isEmpty()) {
                    emit notificationReceived(
                        QStringLiteral("error"),
                        {{QStringLiteral("threadId"), sessionId},
                         {QStringLiteral("error"),
                          QStringLiteral("Reassembled transcript item is missing its item.")}});
                    return;
                }
                emit notificationReceived(type == QStringLiteral("item.started")
                                              ? QStringLiteral("item/started")
                                              : QStringLiteral("item/completed"),
                                          {{QStringLiteral("threadId"), sessionId},
                                           {QStringLiteral("item"), item},
                                           {QStringLiteral("resourceEventCursor"), cursor}});
            });
        return;
    }
    if (type == QStringLiteral("user.message")) {
        QJsonObject receipt = data.value("decision_reply").toObject();
        if (receipt.isEmpty() && data.value("origin") != "agent" && !data.contains("schedule_id") &&
            !data.contains("compaction") && !data.contains("background_task_id"))
            receipt = {{"source", "composer"}};
        if (!receipt.isEmpty())
            receipt.insert("sent_at", envelope.value("sent_at"));
        emit notificationReceived(
            "daemon/decisionSettled",
            {{"threadId", sessionId}, {"receipt", receipt}, {"followingTurn", sequence}});
        const auto itemId = agent_message::daemonUserItemId(cursor);
        if (data.value("compaction") == "manual" && !found->replaying)
            emit notificationReceived("daemon/manualCompaction", {{"threadId", sessionId}});
        if (auto wake = agent_message::backgroundTaskWakeNotice(data, itemId); !wake.isEmpty()) {
            wake.insert("timestamp", envelope.value("sent_at").toString());
            emit notificationReceived(
                QStringLiteral("daemon/providerNotice"),
                {{QStringLiteral("threadId"), sessionId},
                 {QStringLiteral("itemId"), itemId},
                 {QStringLiteral("presentation"), QJsonObject::fromVariantMap(wake)}});
            return;
        }
        // The session manager pairs the echo with the prompt it already shows by client message
        // id. A per-session "locally submitted" flag was cleared by unrelated events, and the
        // echo was then appended as a second copy of the same prompt.
        emit notificationReceived(
            QStringLiteral("daemon/userMessage"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), itemId},
             {QStringLiteral("clientMessageId"), data.value(QStringLiteral("client_message_id"))},
             {QStringLiteral("timestamp"), envelope.value(QStringLiteral("sent_at"))},
             {QStringLiteral("text"), data.value(QStringLiteral("text"))},
             {QStringLiteral("images"), data.value(QStringLiteral("images"))},
             {QStringLiteral("agentMessages"), data.value(QStringLiteral("agent_messages"))}});
        return;
    }
    if (type == QStringLiteral("turn.steered") &&
        data.value(QStringLiteral("origin")).toString() == QStringLiteral("agent")) {
        // ADR 0027: an urgent agent message steered the running turn; show it as it arrives.
        emit notificationReceived(
            QStringLiteral("daemon/userMessage"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), QStringLiteral("steer:%1").arg(cursor)},
             {QStringLiteral("eventType"), QStringLiteral("turn.steered")},
             {QStringLiteral("text"), data.value(QStringLiteral("text"))},
             {QStringLiteral("agentMessages"), data.value(QStringLiteral("agent_messages"))}});
        return;
    }
    if (type == QStringLiteral("agent_message.state")) {
        // A sent message is one note, as the journal projects it; each state updates it.
        const QString itemId = agent_message::daemonNoticeItemId(cursor);
        auto presentation = agent_message::agentNote(data, agent_message::agentNoteItemId(data));
        if (presentation.isEmpty())
            presentation = agent_message::agentMessageNotice(data, itemId);
        const auto kind = data.value("kind");
        const auto title = kind == "background_task_attention" ||
                                   kind == "background_wake_failed" ||
                                   kind == "background_wake_held" || kind == "worktree_setup"
                               ? presentation.value("title").toString()
                               : agent_message::agentMessageNoticeTitle();
        emit notificationReceived(
            QStringLiteral("daemon/providerNotice"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), itemId},
             {QStringLiteral("title"), title},
             {QStringLiteral("text"), agent_message::agentMessageStateText(data)},
             {QStringLiteral("presentation"), QJsonObject::fromVariantMap(presentation)}});
        return;
    }
    if (type == QStringLiteral("turn.started")) {
        found->turnId = data.value(QStringLiteral("turn_id")).toString();
        emit notificationReceived(
            QStringLiteral("turn/started"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("turn"), QJsonObject{{QStringLiteral("id"), found->turnId}}}});
        return;
    }
    if (type == "activity.group.summary") {
        emit notificationReceived("daemon/activityGroup",
                                  {{"threadId", sessionId},
                                   {"turnSequence", envelope.value("turn_sequence")},
                                   {"summary", data}});
        return;
    }
    // A step that left its group when it returned images: the group's line drops it first,
    // then the step shows on its own.
    if (const auto left = data.value("left_activity_group").toObject(); !left.isEmpty())
        emit notificationReceived("daemon/activityGroup",
                                  {{"threadId", sessionId},
                                   {"turnSequence", envelope.value("turn_sequence")},
                                   {"summary", left}});
    if (type == QStringLiteral("assistant.delta")) {
        emit notificationReceived(
            QStringLiteral("item/agentMessage/delta"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), data.value(QStringLiteral("item_id"))},
             {QStringLiteral("delta"), data.value(QStringLiteral("delta"))}});
        return;
    }
    if (type == QStringLiteral("command.output_delta")) {
        emit notificationReceived(
            QStringLiteral("item/commandExecution/outputDelta"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), data.value(QStringLiteral("item_id"))},
             {QStringLiteral("delta"), data.value(QStringLiteral("delta"))}});
        return;
    }
    if (type == QStringLiteral("item.started") || type == QStringLiteral("item.completed")) {
        QJsonObject item = data.value(QStringLiteral("item")).toObject();
        if (item.isEmpty()) {
            item = {{QStringLiteral("id"), data.value(QStringLiteral("item_id"))},
                    {QStringLiteral("type"), data.value(QStringLiteral("item_type"))},
                    {QStringLiteral("text"), data.value(QStringLiteral("text"))},
                    {QStringLiteral("command"), data.value(QStringLiteral("command"))},
                    {QStringLiteral("status"), data.value(QStringLiteral("status"))}};
        }
        emit notificationReceived(type == QStringLiteral("item.started")
                                      ? QStringLiteral("item/started")
                                      : QStringLiteral("item/completed"),
                                  {{QStringLiteral("threadId"), sessionId},
                                   {QStringLiteral("item"), item},
                                   {QStringLiteral("resourceEventCursor"), cursor}});
        return;
    }
    if (type == QStringLiteral("turn.completed")) {
        const auto request = data.value("decision_request").toObject();
        // A team decision is answered as on the board, whatever checkout its card was made in.
        const bool active = (request.contains("team_decision_id") ||
                             request.value("context_revision") == found->contextRevision) &&
                            request.value("session_generation") == generation &&
                            request.value("turn_sequence") == sequence &&
                            sequence >= found->turnSequence;
        // An engine without it lists no question either: only that something was asked.
        const bool listsQuestions = daemon_ && daemon_->hasFeature("session.open_question/1");
        const QJsonObject openQuestion =
            listsQuestions
                ? openQuestionOf(data, sequence,
                                 envelope.value(QStringLiteral("sent_at")).toString(), active)
                : QJsonObject{};
        emit notificationReceived(
            QStringLiteral("turn/completed"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("turn"),
              QJsonObject{{QStringLiteral("id"), found->turnId},
                          {QStringLiteral("status"), data.value(QStringLiteral("status"))},
                          // #125: the answer asks the user to decide.
                          {QStringLiteral("awaitingReply"),
                           data.value(QStringLiteral("awaiting_reply")).toBool()},
                          {QStringLiteral("openQuestion"), openQuestion},
                          // ADR 0139: the daemon compacted a resting conversation.
                          {QStringLiteral("compaction"),
                           data.value(QStringLiteral("compaction")).toString()}}}});
        if ((!daemonHasTranscriptWindow_ ||
             (found->windowReady && sessionId == daemonRestorePrioritySession_)) &&
            daemon_ && daemon_->hasFeature("session.decision_reply/1")) {
            if (!request.isEmpty()) {
                emit notificationReceived(
                    "daemon/decisionRequested",
                    {{"threadId", sessionId}, {"decision", request}, {"active", active}});
            }
        }
        emitNotice();
        found->turnId.clear();
        return;
    }
    if (type == "decision.dismissed") {
        emit notificationReceived(
            "daemon/decisionSettled",
            {{"threadId", sessionId}, {"requestId", data.value("request_id")}});
        return;
    }
    if (type == QStringLiteral("turn.steer_failed") ||
        type == QStringLiteral("turn.interrupt_failed")) {
        // The turn is still running; record the failure without ending it.
        emit notificationReceived(
            QStringLiteral("error"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("nonFatal"), true},
             {QStringLiteral("replayed"), found->replaying},
             {QStringLiteral("error"),
              QJsonObject{{QStringLiteral("message"), data.value(QStringLiteral("message"))}}}});
        return;
    }
    if (type == QStringLiteral("runtime.reloaded"))
        return; // a planned provider reload is not a failure
    if (type == QStringLiteral("provider.request_declined")) {
        // Informational: the turn keeps running, so this must not become an "error".
        emit notificationReceived(
            QStringLiteral("daemon/providerNotice"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), agent_message::daemonNoticeItemId(cursor)},
             {QStringLiteral("text"), agent_message::providerRequestDeclinedText(data)}});
        return;
    }
    if (type == QStringLiteral("provider.protocol_error")) {
        // ADR 0015 §5: a malformed message was skipped; the turn keeps running.
        emit notificationReceived(
            QStringLiteral("daemon/providerNotice"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), agent_message::daemonNoticeItemId(cursor)},
             {QStringLiteral("title"), agent_message::providerProtocolErrorTitle()},
             {QStringLiteral("text"), agent_message::providerProtocolErrorText(data)}});
        return;
    }
    if (type == QStringLiteral("provider.runtime")) {
        // ADR 0015: the CLI runs, but its version is untested or could not be read.
        emit notificationReceived(
            QStringLiteral("daemon/providerNotice"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("itemId"), agent_message::daemonNoticeItemId(cursor)},
             {QStringLiteral("title"), agent_message::providerRuntimeNoticeTitle()},
             {QStringLiteral("text"), data.value(QStringLiteral("message"))}});
        return;
    }
    if (type == QStringLiteral("runtime.error") || type == QStringLiteral("runtime.stopped")) {
        if (data.value("will_retry").toBool() || data.value("willRetry").toBool())
            return;
        // A compaction the user asked for leaves the conversation usable when it fails: its
        // error is a row, and its end (which these two events have no turn.completed for) is
        // Ready, not a failed conversation.
        const bool manualCompaction = data.value("compaction") == "manual";
        const auto endCompaction = qScopeGuard([&] {
            auto current = daemonSessions_.find(sessionId);
            if (!manualCompaction || current == daemonSessions_.end() || current->replaying ||
                (type == "runtime.error" && !data.value("turn_start_failed").toBool()))
                return;
            const QString turnId = std::exchange(current->turnId, {});
            emit notificationReceived(
                "turn/completed",
                {{"threadId", sessionId},
                 {"turn",
                  QJsonObject{{"id", turnId}, {"status", "ready"}, {"compaction", "manual"}}}});
        });
        emit notificationReceived(
            QStringLiteral("error"),
            {{QStringLiteral("threadId"), sessionId},
             // Replayed history must not raise old errors again as new failures.
             {QStringLiteral("replayed"), found->replaying},
             {QStringLiteral("nonFatal"), manualCompaction},
             {QStringLiteral("error"),
              QJsonObject{{QStringLiteral("code"), data.value(QStringLiteral("code"))},
                          {QStringLiteral("message"), data.value(QStringLiteral("message"))},
                          {QStringLiteral("model"), data.value(QStringLiteral("model"))}}}});
        return;
    }
    if (type == QStringLiteral("approval.requested")) {
        dispatchDaemonApproval(sessionId, data);
    }
    if (type == "approval.resolved" || type == "approval.expired" || type == "question.answered" ||
        type == "question.expired") {
        QString approvalId = data.value("approval_id").toString();
        if (approvalId.isEmpty())
            approvalId = data.value("request_id").toString();
        if (found->approvalSyncInFlight)
            found->settledApprovals.insert(approvalId);
        daemonApprovals_.remove(approvalId);
        emit notificationReceived(
            QStringLiteral("userInput/resolved"),
            {{QStringLiteral("threadId"), sessionId},
             {QStringLiteral("requestId"), approvalId},
             {QStringLiteral("expired"), type.endsWith(QStringLiteral("expired"))},
             {QStringLiteral("outcome"), type.startsWith(QStringLiteral("approval."))
                                             ? agent_message::approvalOutcome(type, data)
                                             : QString()}});
        emit notificationReceived("daemon/approvalEnded",
                                  {{"threadId", sessionId}, {"approvalId", approvalId}});
    }
}

void CodexAppServer::dispatchDaemonApproval(const QString& sessionId, const QJsonObject& data) {
    const auto found = daemonSessions_.constFind(sessionId);
    if (found == daemonSessions_.cend())
        return;
    if (daemonHasTranscriptWindow_ &&
        (!found->windowReady || sessionId != daemonRestorePrioritySession_))
        return;
    const QString approvalId = data.value(QStringLiteral("approval_id")).toString();
    if (found->settledApprovals.contains(approvalId))
        return;
    if (approvalId.isEmpty() || daemonApprovals_.contains(approvalId))
        return;
    const QString kind = data.value(QStringLiteral("kind")).toString();
    QJsonArray questions = data.value(QStringLiteral("questions")).toArray();
    if (kind != QStringLiteral("input")) {
        // Only the question: the card shows the command itself, whatever its length.
        const QString question = data.value(QStringLiteral("reason")).toString().left(4096);
        questions = QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("decision")},
            {QStringLiteral("header"), QStringLiteral("Approval")},
            {QStringLiteral("question"),
             question.isEmpty() ? QStringLiteral("Allow this Codex action?") : question},
            {QStringLiteral("options"),
             QJsonArray{
                 QJsonObject{{QStringLiteral("label"), QStringLiteral("Accept")},
                             {QStringLiteral("description"), QStringLiteral("Allow this action")}},
                 QJsonObject{
                     {QStringLiteral("label"), QStringLiteral("Decline")},
                     {QStringLiteral("description"), QStringLiteral("Block this action")}}}}}};
    }
    const auto details = agent_message::approvalCardData(data);
    daemonApprovals_.insert(
        approvalId, {sessionId, kind, data.value(QStringLiteral("revision")).toInt(1), questions});
    emit userInputRequested(
        approvalId,
        {{QStringLiteral("threadId"), sessionId},
         {QStringLiteral("turnId"), found->turnId},
         {QStringLiteral("itemId"), QStringLiteral("approval:%1").arg(approvalId)},
         {QStringLiteral("approvalKind"),
          kind == QStringLiteral("input") ? QString{} : QStringLiteral("approval")},
         {QStringLiteral("approvalReason"), data.value(QStringLiteral("reason"))},
         {QStringLiteral("approvalCommand"), details.value(QStringLiteral("command")).toString()},
         {QStringLiteral("approvalData"), QJsonObject::fromVariantMap(details)},
         {QStringLiteral("approvalTool"), agent_message::approvalToolLabel(data)},
         {QStringLiteral("isBlocking"), data.value(QStringLiteral("is_blocking")).toBool(true)},
         {QStringLiteral("questions"), questions}});
}

} // namespace faifocode
