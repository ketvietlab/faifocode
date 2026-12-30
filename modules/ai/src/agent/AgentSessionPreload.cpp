#include "agent/AgentSessionManager.h"
#include "agent/AgentSessionState.h"
#include "agent/AgentTranscriptPaging.h"
#include "agent/CodexAppServer.h"
#include "agent/TranscriptCacheBudget.h"

#include <algorithm>

namespace faifocode {
namespace {
constexpr int preloadTurns = 5;
constexpr int preloadRecentConversations = 20;
// Restored conversations arrive in a burst; wait for it, then read one at a time.
constexpr int preloadStartDelayMs = 3000;
constexpr int preloadStepMs = 200;
} // namespace

void AgentSessionManager::schedulePreload() {
    if (!preloading_)
        preloadTimer_.start(preloadStartDelayMs);
}

// Reads the newest turns of the conversations likely to be opened next: those
// running or waiting for an answer, and the most recent ones.
void AgentSessionManager::preloadNext() {
    if (!server_->hasDaemonTranscriptWindow() || !transcript_paging::pageCounts().readAhead) {
        preloading_.reset();
        return;
    }
    const SessionPtr active = sessions_.value(activePath_);
    if ((preloading_ && preloading_->historyLoading) || (active && active->historyLoading) ||
        transcriptScrolling_ || transcriptInputActive_) {
        preloadTimer_.start(preloadStepMs);
        return;
    }
    preloading_.reset();
    if (transcript_cache::totalBytes() >= transcript_cache::releaseTarget())
        return;
    QVector<SessionPtr> recent;
    for (const auto& session : sessionsByThread_)
        if (!session->archived && session->readyInProcess && !session->threadId.isEmpty())
            recent.append(session);
    std::sort(recent.begin(), recent.end(), [](const SessionPtr& a, const SessionPtr& b) {
        return a->lastTurnStartedAt > b->lastTurnStartedAt;
    });
    for (qsizetype index = 0; index < recent.size(); ++index) {
        const SessionPtr& session = recent.at(index);
        const bool wanted = index < preloadRecentConversations || session->running ||
                            !session->pendingInputIds.isEmpty();
        if (!wanted || session->historyLoaded || session->historyLoading ||
            preloaded_.contains(session->threadId))
            continue;
        preloaded_.insert(session->threadId);
        loadDaemonHistoryPage(session, false, preloadTurns);
        // Unopened rows are the first to go when the budget runs out.
        session->historyLastUsed = 0;
        preloading_ = session;
        preloadTimer_.start(preloadStepMs);
        return;
    }
}

} // namespace faifocode
