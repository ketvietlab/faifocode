// ADR 2026-12-30: a conversation outside a team hands over to a new context. A turn on the old
// context answers with a note; the old native thread is then left and the next turn opens a new
// one that reads the note. A team's leader has its own handover (ADR 2026-12-29).
#include "RetiredProviders.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QJsonDocument>
#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumNoteBytes = 16 * 1024;
constexpr int finishRetryMs = 2000;

const auto instruction = QStringLiteral(
    "FaifoCode hands this conversation over to a new context. The chat stays, but the new "
    "context remembers nothing of this one. Answer with the handover note only and use no "
    "tools: the user's goals and constraints, decisions and their reasons, what is done, work "
    "half done with the files and commands it needs, anything still running or left to clean "
    "up, and the next step. Write it in the user's language, as short headings and lines that "
    "start with \"- \". Never put passwords, tokens or other secrets in it.");

const auto opening = QStringLiteral(
    "FaifoCode handed this conversation over to a new context. You do not remember the earlier "
    "chat; this is the note you left:\n\n");

QJsonObject refused(const char* code, const QString& reason) {
    return {{"ok", false}, {"error_code", code}, {"error_message", reason}};
}

QString bounded(QString note) {
    note.truncate(maximumNoteBytes);
    while (note.toUtf8().size() > maximumNoteBytes)
        note.chop(256);
    if (!note.isEmpty() && note.back().isHighSurrogate())
        note.chop(1);
    return note;
}

} // namespace

QJsonObject SessionHost::handoverRefusal(const Session& session) const {
    const auto& stored = session.stored;
    if (const auto restricted = repositoryPrefixDelivery_.checkTransfer(stored.id);
        !restricted.isEmpty())
        return refused("restricted_repository_history", restricted);
    if (teams_ && teams_->teamOf(stored.id))
        return refused("team_member",
                       QStringLiteral("A team manages the context of its members. Use the team's "
                                      "own handover for its leader."));
    if (session.handoverTurn > 0 || session.startingTurn || session.interruptPending ||
        !stored.turnId.isEmpty() || stored.state == "running" || stored.state == "starting" ||
        stored.state == "recovering")
        return refused("session_busy", QStringLiteral("The agent is working. Hand over when its "
                                                      "turn ends."));
    if (!stored.archivedAt.isEmpty())
        return refused("session_archived",
                       QStringLiteral("Unarchive this conversation before handing it over."));
    if (stored.threadId.isEmpty() || !session.handoffFrom.isEmpty() ||
        !session.contextResetNote.isEmpty() || !session.deferredJournal.isEmpty())
        return refused("nothing_to_hand_over",
                       QStringLiteral("The next message already starts a fresh context."));
    if (!activeUserDecision(session).isEmpty() || stored.awaitingReply)
        return refused("decision_pending",
                       QStringLiteral("Answer or dismiss the agent's question first."));
    if (compactionHasPendingMessage(stored))
        return refused("agent_message_pending",
                       QStringLiteral("An agent message is waiting to start a turn here. Hand "
                                      "over after it."));
    if (hasLiveBackgroundTasks(session) ||
        (managedTasks_ && managedTasks_->ownsJobsOrPendingWake({stored.id, stored.generation, {}})))
        return refused("background_work",
                       QStringLiteral("Background work of this conversation has not ended. Hand "
                                      "over after it."));
    return {};
}

QJsonObject SessionHost::handoverSession(const QJsonObject& request) {
    Session* session = nullptr;
    if (const auto failure = checkedSession(request, &session); !failure.isEmpty())
        return failure;
    if (retired_providers::contains(session->stored.adapter))
        return retired_providers::refusal(session->stored.adapter, true);
    if (!request.value("payload").toObject().isEmpty())
        return refused("invalid_payload",
                       QStringLiteral("/handover does not accept arguments or attachments."));
    if (const auto refusal = handoverRefusal(*session); !refusal.isEmpty())
        return refusal;
    return startSessionHandover(*session, request.value("message_id").toString());
}

QJsonObject SessionHost::startSessionHandover(Session& session, const QString& messageId) {
    const QString sessionId = session.stored.id;
    session.handoverTurn = session.stored.currentTurnSequence + 1;
    session.handoverNote.clear();
    session.idleCompactionDue = {};
    const QJsonObject result = startTurn(
        {{QStringLiteral("protocol_version"), protocol::currentVersion},
         {QStringLiteral("message_id"), messageId},
         {QStringLiteral("message_type"), QStringLiteral("session.start_turn")},
         {QStringLiteral("sent_at"), protocol::timestamp()},
         {QStringLiteral("session_id"), sessionId},
         {QStringLiteral("session_generation"), session.stored.generation},
         {QStringLiteral("payload"),
          QJsonObject{
              {QStringLiteral("prompt"), instruction},
              {QStringLiteral("display_text"), QStringLiteral("Hand over to a new context.")},
              {QStringLiteral("expected_context_revision"), session.stored.contextRevision}}}},
        true, {{QStringLiteral("kind"), QStringLiteral("session_handover")}});
    if (auto it = sessions_.find(sessionId);
        it != sessions_.end() && !result.value(QStringLiteral("ok")).toBool())
        it->handoverTurn = 0;
    return result;
}

// Kept in memory: a restart during the handover turn keeps the old context.
void SessionHost::noteSessionHandover(const QString& sessionId, const QString& type,
                                      const QJsonObject& payload) {
    const auto it = sessions_.find(sessionId);
    if (it == sessions_.end())
        return;
    Session& session = *it;
    const bool writing = session.handoverTurn > 0 && !session.handoverReady &&
                         session.stored.currentTurnSequence == session.handoverTurn;
    if (writing && type == QStringLiteral("item.completed")) {
        const auto item = payload.value(QStringLiteral("item")).toObject();
        const QString text = item.value(QStringLiteral("text")).toString().trimmed();
        if (item.value(QStringLiteral("type")) == QStringLiteral("agentMessage") && !text.isEmpty())
            session.handoverNote = bounded(text);
        return;
    }
    const bool completed = type == QStringLiteral("turn.completed");
    const bool ended = completed || type == QStringLiteral("runtime.stopped") ||
                       (type == QStringLiteral("runtime.error") &&
                        payload.value(QStringLiteral("turn_start_failed")).toBool());
    if (!ended)
        return;
    const QString status = payload.value(QStringLiteral("status")).toString();
    const bool succeeded = completed &&
                           payload.value(QStringLiteral("reason")) != QStringLiteral("user") &&
                           (status.isEmpty() || status == QStringLiteral("completed") ||
                            status == QStringLiteral("ready"));
    if (writing) {
        if (!succeeded || session.handoverNote.isEmpty()) {
            session.handoverTurn = 0;
            session.handoverNote.clear();
            return;
        }
        session.handoverReady = true;
        QTimer::singleShot(0, this, [this, sessionId] { (void)finishSessionHandover(sessionId); });
        return;
    }
    // The user's limit: a finished turn that left more context than it allows.
    if (!succeeded || session.handoverTurn > 0 || !session.compactionSource.isEmpty())
        return;
    const auto options = journal_->agentOptions();
    if (!options || options->handoverTokens <= 0 ||
        session.contextTokens <= options->handoverTokens)
        return;
    const qint64 turn = session.stored.currentTurnSequence;
    // Once the turn has settled; a message that starts first keeps the conversation as it is.
    QTimer::singleShot(0, this, [this, sessionId, turn] {
        auto current = sessions_.find(sessionId);
        if (current == sessions_.end() || current->stored.currentTurnSequence != turn ||
            !handoverRefusal(*current).isEmpty())
            return;
        const auto result =
            startSessionHandover(*current, QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (!result.value(QStringLiteral("ok")).toBool())
            qInfo("session_handover_skipped code=%s",
                  qUtf8Printable(result.value("error_code").toString()));
    });
}

bool SessionHost::finishSessionHandover(const QString& sessionId) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || !it->handoverReady)
        return true;
    const auto retry = [this, sessionId] {
        QTimer::singleShot(finishRetryMs, this,
                           [this, sessionId] { (void)finishSessionHandover(sessionId); });
        return false;
    };
    if (!agentConversationOf(*it).idle)
        return retry();
    StoredSession stored = it->stored;
    QString failure;
    QJsonObject threads = QJsonDocument::fromJson(stored.providerThreads.toUtf8()).object();
    provider_handoff::rememberThread(threads, stored.adapter, stored.threadId);
    stored.providerThreads =
        QString::fromUtf8(QJsonDocument(threads).toJson(QJsonDocument::Compact));
    stored.threadId.clear();
    // The note first: a stop between these writes leaves the old context with a spare note.
    // The floor keeps a later change of provider or worktree from bringing the old context back.
    if (!journal_->writeTeamRoundNote(0, sessionId, opening + it->handoverNote, &failure) ||
        !journal_->writeContextFloor(sessionId, stored.generation,
                                     {.cursor = stored.lastCursor, .adapter = stored.adapter},
                                     &failure) ||
        !journal_->upsertSession(stored)) {
        qWarning("Unable to hand %s over: %s", qUtf8Printable(sessionId), qUtf8Printable(failure));
        return retry();
    }
    it->handoverTurn = 0;
    it->handoverReady = false;
    it->handoverNote.clear();
    closeMemberContext(sessionId, false, QStringLiteral("handover"), 0);
    agents_->resume();
    return true;
}

} // namespace faifocode::daemon
