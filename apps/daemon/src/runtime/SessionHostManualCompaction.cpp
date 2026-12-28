// ADR 2026-12-21-manual-compaction: the user compacts a conversation's native context. It is
// the compaction of ADR 0139 with the source "manual": the same turn, its own admission.
#include "RetiredProviders.h"
#include "providers/compat/ProviderCapabilities.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const char* code, const QString& reason) {
    return {{"ok", false}, {"error_code", code}, {"error_message", reason}};
}

} // namespace

bool SessionHost::compactionHasPendingMessage(const StoredSession& stored) const {
    const auto* team = teams_ ? teams_->teamOf(stored.id) : nullptr;
    if (team &&
        std::any_of(team->outbox.cbegin(), team->outbox.cend(), [&](const QJsonValue& value) {
            const auto entry = value.toObject();
            const QString id = entry.value("id").toString();
            // The outbox can retain an acknowledged assignment until its next retry.
            // An assignment waiting for a dependency or another task also cannot start a turn.
            return entry.value("to") == stored.id &&
                   (!teamMessagePosted(id) || teamMessagePending(id)) &&
                   !teams_->assignmentWaitsForLaneTask(stored.id, id);
        }))
        return true;

    const auto pending =
        journal_->agentMessagesTo(stored.id, stored.generation, {"queued", "releasing"});
    return std::any_of(pending.cbegin(), pending.cend(), [this](const AgentMessageRecord& message) {
        return message.state == "releasing" || !teamAssignmentWaitsForLane(message);
    });
}

QJsonObject SessionHost::manualCompactionRefusal(const Session& session,
                                                 const QJsonObject& payload) const {
    const auto& stored = session.stored;
    if (const auto revision = payload.value("expected_context_revision");
        (stored.contextRevision > 1 || !revision.isUndefined()) &&
        revision.toInteger(-1) != stored.contextRevision)
        return refused("stale_context",
                       QStringLiteral("Refresh the conversation's execution context."));
    const QString label = provider_handoff::providerName(stored.adapter);
    if (const QString expected = payload.value("provider").toString();
        !expected.isEmpty() && expected != stored.adapter)
        return refused("provider_changed",
                       QStringLiteral("This conversation's history is still with %1. The new "
                                      "provider takes over with your next message.")
                           .arg(label));
    if (session.startingTurn || session.interruptPending || !stored.turnId.isEmpty() ||
        stored.state == "running" || stored.state == "starting" || stored.state == "recovering")
        return refused("session_busy", QStringLiteral("The agent is working. Compact the context "
                                                      "when its turn ends."));
    if (!stored.archivedAt.isEmpty())
        return refused("session_archived",
                       QStringLiteral("Unarchive this conversation before compacting it."));
    if (!session.deferredJournal.isEmpty())
        return refused("journal_recovering",
                       QStringLiteral("FaifoEngine is still saving the last turn. Try again."));
    if (stored.threadId.isEmpty() || !session.handoffFrom.isEmpty() ||
        !session.contextResetNote.isEmpty() || session.contextWorktreePending)
        return refused("nothing_to_compact",
                       QStringLiteral("The next message starts a fresh context, so there is no "
                                      "history to compact yet."));
    if (!activeUserDecision(session).isEmpty())
        return refused("decision_pending",
                       QStringLiteral("Answer or dismiss the agent's question first."));

    const auto* team = teams_ ? teams_->teamOf(stored.id) : nullptr;
    if (team &&
        (teams_->pendingSwitch(stored.id) || !team->member(stored.id)->pendingPolicy.isEmpty()))
        return refused("team_change_pending",
                       QStringLiteral("A provider or permission change takes effect with the next "
                                      "message. Compact the context after it."));
    if (compactionHasPendingMessage(stored))
        return refused("agent_message_pending",
                       QStringLiteral("An agent message is waiting to start a turn here. Compact "
                                      "the context after it."));
    if (hasLiveBackgroundTasks(session) ||
        (managedTasks_ && managedTasks_->ownsJobsOrPendingWake({stored.id, stored.generation, {}})))
        return refused("background_work",
                       QStringLiteral("Background work of this conversation has not ended. Compact "
                                      "the context after it."));

    const auto* target = provider(stored.adapter);
    if (!target || !target->compactSupported(stored.id, stored.threadId))
        return refused("compact_unsupported",
                       sessionCompactSupport(stored)
                           ? QStringLiteral("%1 does not offer /compact in this conversation now. "
                                            "It names its commands once a turn has run.")
                                 .arg(label)
                           : QStringLiteral("%1 does not support /compact.").arg(label));
    return {};
}

QJsonObject SessionHost::compactSession(const QJsonObject& request) {
    Session* session = nullptr;
    if (const auto failure = checkedSession(request, &session); !failure.isEmpty())
        return failure;
    if (retired_providers::contains(session->stored.adapter))
        return retired_providers::refusal(session->stored.adapter, true);
    const auto payload = request.value("payload").toObject();
    // Text or files here would be dropped without a word, so nothing is compacted instead.
    for (auto field = payload.constBegin(); field != payload.constEnd(); ++field)
        if (field.key() != u"expected_context_revision" && field.key() != u"provider")
            return refused("invalid_payload",
                           QStringLiteral("/compact does not accept arguments or attachments."));
    if (const auto refusal = manualCompactionRefusal(*session, payload); !refusal.isEmpty())
        return refusal;
    return requestCompaction(*session, QStringLiteral("manual"),
                             request.value("message_id").toString(),
                             QStringLiteral("Compacting the context"));
}

// Setup can take seconds. What the user asked to compact is this thread of this provider, so
// the command is written only while the conversation is still exactly that.
ProviderAdapter::DispatchGuard SessionHost::manualCompactionGuard(const Session& session) {
    return [host = QPointer<SessionHost>(this), pinned = session.stored]() -> QString {
        const auto stale =
            QStringLiteral("The conversation changed before the compaction started.");
        if (!host)
            return stale;
        const auto current = host->sessions_.constFind(pinned.id);
        if (current == host->sessions_.cend() || !current->startingTurn ||
            current->compactionSource != QStringLiteral("manual") ||
            current->stored.generation != pinned.generation ||
            current->stored.currentTurnSequence != pinned.currentTurnSequence ||
            current->stored.contextRevision != pinned.contextRevision ||
            current->stored.adapter != pinned.adapter ||
            current->stored.threadId != pinned.threadId)
            return stale;
        if (current->stopRequested)
            return QStringLiteral("The compaction was stopped.");
        return {};
    };
}

std::optional<bool> SessionHost::sessionCompactSupport(const StoredSession& stored) const {
    const auto* target = provider(stored.adapter);
    if (!target || target->supports(compat::capability::threadCompact))
        return std::nullopt;
    if (stored.adapter != "copilot" && stored.adapter != "antigravity" && stored.adapter != "grok")
        return std::nullopt;
    return target->compactSupported(stored.id, stored.threadId);
}

void SessionHost::announceCompactSupport(const QString& sessionId) {
    const auto it = sessions_.find(sessionId);
    if (it == sessions_.end())
        return;
    const bool supported = sessionCompactSupport(it->stored).value_or(false);
    if (std::exchange(it->announcedCompactSupport, supported) == supported)
        return;
    emit noticeReady(QStringLiteral("session.compact_support"),
                     {{"session_id", sessionId},
                      {"session_generation", it->stored.generation},
                      {"provider", it->stored.adapter},
                      {"supported", supported}});
}

} // namespace faifocode::daemon
