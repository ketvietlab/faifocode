// ADR 2026-12-29: the runtime half of a leader's handover: the turn that writes the note, what
// waits meanwhile, and leaving the old native thread.
#include "protocol/DaemonProtocol.h"
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QJsonDocument>
#include <QUuid>

namespace faifocode::daemon {
namespace {

constexpr int handoverRetryMs = 2000;

const auto instruction = QStringLiteral(
    "FaifoCode hands this conversation over to a new context %1. Your chat, "
    "team and tasks stay, but the new context remembers nothing of this one. Call "
    "team_leader_handover once with what it needs: the user's goals and constraints, decisions "
    "and their reasons, work half done, who or what you are waiting for, and the next step. Do "
    "not copy the board; the new context reads it with the team tools. Do nothing else, then "
    "end your turn.");

// A draft is read by the user, so it asks for a form both can read.
const auto draftForm = QStringLiteral(
    " The user reads and may edit the note before it is used: write it in the user's language, "
    "as short headings, each followed by lines that start with \"- \". Start with what waits "
    "for the user, then the rules they set, agreements with others, and what is left to clean "
    "up.");

// Refusals that pass by themselves: the handover is asked again.
bool passes(const QString& code) {
    return code == QStringLiteral("session_busy") ||
           code == QStringLiteral("team_checkout_preparing") ||
           code == QStringLiteral("team_checkout_blocked") ||
           code == QStringLiteral("worktree_being_removed") ||
           code == QStringLiteral("repository_busy");
}

} // namespace

bool SessionHost::holdsContext(const QString& sessionId) const {
    const auto it = sessions_.constFind(sessionId);
    return it != sessions_.cend() && !it->stored.threadId.isEmpty();
}

bool SessionHost::conversationHandingOver(const QString& sessionId) const {
    if (const auto own = sessions_.constFind(sessionId);
        own != sessions_.cend() && own->handoverTurn > 0)
        return true;
    // A team that waits for its draft to be read takes no work (ADR 2026-12-29).
    if (teams_ && teams_->heldForDraft(sessionId))
        return true;
    const QString state = teams_ ? teams_->handoverState(sessionId) : QString();
    if (state == teams::handover::writing || state == teams::handover::ready)
        return true;
    if (state != teams::handover::requested || updateHeld_)
        return false;
    // A free leader hands over first. One that is busy, or waits for the user's answer, takes
    // messages as before: the note is written after it has read them.
    const auto it = sessions_.constFind(sessionId);
    return it != sessions_.cend() && !it->stored.awaitingReply && agentConversationOf(*it).idle;
}

QJsonObject SessionHost::requestLeaderHandover(const qint64 teamId) {
    const auto result = teams_->requestLeaderHandover(teamId, teams::handover::fromUser);
    if (!result.ok())
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error_code"), result.error->code},
                {QStringLiteral("error_message"), result.error->message}};
    scheduleLeaderHandover();
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("team"), teams_->teamJson(*teams_->team(teamId))}};
}

void SessionHost::scheduleLeaderHandover(const int delayMs) {
    if (!handoverTimer_.isActive() || delayMs < handoverTimer_.remainingTime())
        handoverTimer_.start(delayMs);
}

void SessionHost::advanceLeaderHandovers() {
    if (!teams_ || !teams_->isLoaded())
        return;
    QStringList leaders;
    for (const teams::Team* team : teams_->teams())
        if (const teams::Member* leader = team->memberWithRole(teams::role::leader);
            leader && (teams::handover::underWay(teams_->handoverState(leader->sessionId)) ||
                       teams_->handoverAfterCompactionDue(leader->sessionId)))
            leaders.append(leader->sessionId);
    bool waiting = false;
    for (const QString& sessionId : std::as_const(leaders)) {
        const auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) {
            teams_->handoverFailed(sessionId,
                                   QStringLiteral("The leader's conversation no longer exists."));
            waiting = waiting || teams_->handoverUnstored(sessionId);
            continue;
        }
        if (teams_->handoverUnstored(sessionId)) {
            if (teams_->storePendingHandover(sessionId))
                agents_->resume();
            waiting = true; // The next look acts on what is now stored.
            continue;
        }
        // A compaction left too much: asked for only when the turn could start at once.
        if (teams_->handoverAfterCompactionDue(sessionId)) {
            if (updateHeld_ || conversationClosing(sessionId) || it->stored.awaitingReply ||
                !agentConversationOf(*it).idle ||
                !teams_->requestHandoverAfterCompaction(sessionId, it->stored.threadId)) {
                waiting = true;
                continue;
            }
        }
        const QString state = teams_->handoverState(sessionId);
        if (!teams::handover::underWay(state))
            continue;
        if (state == teams::handover::ready) {
            if (finishLeaderHandover(*it))
                agents_->resume();
            else
                waiting = true;
            continue;
        }
        if (state == teams::handover::writing || state == teams::handover::drafted)
            continue; // Its turn's end, or the user's refresh, moves it on.
        if (updateHeld_ || conversationClosing(sessionId) || it->stored.awaitingReply ||
            !agentConversationOf(*it).idle || !prepareAgentTurnCheckout(sessionId)) {
            waiting = true;
            continue;
        }
        const QString why =
            teams_->teamOf(sessionId)->leaderHandover.value(QStringLiteral("source")).toString() ==
                    teams::handover::fromCompaction
                ? QStringLiteral("because compaction left it above the handover limit the user set")
                : QStringLiteral("at the user's request");
        const qint64 generation = it->stored.generation;
        const qint64 revision = it->stored.contextRevision;
        const teams::Team* asked = teams_->teamOf(sessionId);
        const QString prompt = asked && teams::handover::isDraft(asked->leaderHandover)
                                   ? instruction.arg(why) + draftForm
                                   : instruction.arg(why);
        if (!teams_->handoverStarting(sessionId, it->stored.currentTurnSequence + 1)) {
            waiting = true;
            continue;
        }
        const QJsonObject result = startTurn(
            {{QStringLiteral("protocol_version"), protocol::currentVersion},
             {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
             {QStringLiteral("message_type"), QStringLiteral("session.start_turn")},
             {QStringLiteral("sent_at"), protocol::timestamp()},
             {QStringLiteral("session_id"), sessionId},
             {QStringLiteral("session_generation"), generation},
             {QStringLiteral("payload"),
              QJsonObject{
                  {QStringLiteral("prompt"), prompt},
                  {QStringLiteral("display_text"), QStringLiteral("Hand over to a new context.")},
                  {QStringLiteral("expected_context_revision"), revision}}}},
            true, {{QStringLiteral("kind"), QStringLiteral("leader_handover")}});
        if (result.value(QStringLiteral("ok")).toBool())
            continue;
        if (passes(result.value(QStringLiteral("error_code")).toString())) {
            teams_->handoverDeferred(sessionId);
            waiting = true;
        } else {
            teams_->handoverFailed(sessionId,
                                   result.value(QStringLiteral("error_message")).toString());
            waiting = waiting || teams_->handoverUnstored(sessionId);
            agents_->resume();
        }
    }
    if (waiting)
        scheduleLeaderHandover(handoverRetryMs);
}

// The old thread, the context floor and the handover's next step are stored together: a
// restart finds either the old context and a note to apply, or the new one.
bool SessionHost::finishLeaderHandover(Session& session) {
    if (!agentConversationOf(session).idle)
        return false;
    const QString sessionId = session.stored.id;
    const auto writes = [&](QString* error) {
        StoredSession stored = session.stored;
        QJsonObject threads = QJsonDocument::fromJson(stored.providerThreads.toUtf8()).object();
        provider_handoff::rememberThread(threads, stored.adapter, stored.threadId);
        stored.providerThreads =
            QString::fromUtf8(QJsonDocument(threads).toJson(QJsonDocument::Compact));
        stored.threadId.clear();
        // A later change of provider or worktree does not bring the old context back.
        if (!journal_->writeContextFloor(sessionId, stored.generation,
                                         {.cursor = stored.lastCursor, .adapter = stored.adapter},
                                         error))
            return false;
        if (journal_->upsertSession(stored))
            return true;
        *error = journal_->errorString();
        return false;
    };
    if (!teams_->completeHandover(sessionId, writes))
        return false;
    const teams::Team* team = teams_->teamOf(sessionId);
    closeMemberContext(sessionId, false, QStringLiteral("leader_handover"),
                       team ? team->leaderHandover.value(QStringLiteral("round")).toInteger() : 0);
    return true;
}

// A restart can find a handover turn that ended while what it decided could not be stored. The
// journal has that end: it counts as it did then, so a note never outlives a failed or stopped
// turn. A turn the restart itself cut short decided nothing, and its note stands.
void SessionHost::replayHandoverEnds() {
    for (const teams::Team* team : teams_->teams()) {
        const teams::Member* leader = team->memberWithRole(teams::role::leader);
        if (!leader || teams_->handoverState(leader->sessionId) != teams::handover::writing)
            continue;
        const QString sessionId = leader->sessionId;
        const auto it = sessions_.constFind(sessionId);
        if (it == sessions_.cend())
            continue;
        const qint64 turn = teams_->handoverTurn(sessionId);
        for (const QString& type :
             {QStringLiteral("turn.completed"), QStringLiteral("runtime.stopped"),
              QStringLiteral("runtime.error")}) {
            const QJsonObject event =
                journal_->decisionTurnEvent(sessionId, it->stored.generation, turn, type);
            const QJsonObject payload = event.value(QStringLiteral("payload")).toObject();
            if (event.isEmpty() || payload.value(QStringLiteral("engine_restart")).toBool() ||
                (type == QStringLiteral("runtime.error") &&
                 !payload.value(QStringLiteral("turn_start_failed")).toBool()))
                continue;
            noteHandoverEvent(sessionId, type, payload);
            break;
        }
    }
}

void SessionHost::noteHandoverEvent(const QString& sessionId, const QString& type,
                                    const QJsonObject& payload) {
    const bool completed = type == QStringLiteral("turn.completed");
    const bool refused = type == QStringLiteral("runtime.error") &&
                         payload.value(QStringLiteral("turn_start_failed")).toBool();
    if (!completed && !refused && type != QStringLiteral("runtime.stopped"))
        return;
    const QString state = teams_->handoverState(sessionId);
    if (!teams::handover::underWay(state))
        return;
    if (state == teams::handover::writing) {
        const QString status = payload.value(QStringLiteral("status")).toString();
        const bool stopped =
            payload.value(QStringLiteral("reason")).toString() == QStringLiteral("user") ||
            status == QStringLiteral("interrupted") || status == QStringLiteral("stopped");
        const QString message = payload.value(QStringLiteral("message")).toString();
        teams_->handoverTurnEnded(sessionId,
                                  completed && !stopped && status != QStringLiteral("failed"),
                                  stopped ? QStringLiteral("The handover turn was stopped.")
                                  : message.isEmpty() ? QStringLiteral("The handover turn failed.")
                                                      : message,
                                  stopped ? QStringLiteral("turn_stopped") : QString());
        // What waited for the handover is delivered whichever way it ended.
        QTimer::singleShot(0, agents_, &AgentBroker::resume);
    }
    scheduleLeaderHandover();
}

void SessionHost::noteTurnContextAccepted(Session& session) {
    session.handoffFrom.clear();
    session.contextResetNote.clear();
    // The turn that writes a handover read neither: both are for the new context.
    if (teams_ && teams_->handoverTurn(session.stored.id) == session.stored.currentTurnSequence)
        return;
    journal_->forgetTeamRoundNote(session.stored.id);
    if (teams_)
        teams_->handoverDelivered(session.stored.id);
}

} // namespace faifocode::daemon
