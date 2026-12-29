// ADR 2026-12-29: the team's handover limit. It is looked at only after a compaction of the
// leader's context, and asks for the handover of TeamCoordinatorHandover.cpp.
#include "teams/LeaderHandover.h"
#include "teams/TeamCoordinator.h"

namespace faifocode::daemon::teams {
namespace {

// The record is about the leader the team has now, on the thread that was compacted.
bool isAbout(const Team* team, const QString& sessionId, const QString& thread) {
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    return leader && leader->sessionId == sessionId &&
           team->leaderCompaction.value(QStringLiteral("session_id")).toString() == sessionId &&
           team->leaderCompaction.value(QStringLiteral("thread")).toString() == thread;
}

} // namespace

void TeamCoordinator::leaderCompacted(const QString& sessionId, const QString& thread) {
    Team* team = mutableTeamOf(sessionId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    // The turn that writes a handover may compact the context it is leaving.
    if (!leader || leader->sessionId != sessionId || team->leaderHandoverTokens <= 0 ||
        handover::underWay(team->leaderHandover.value(QStringLiteral("state")).toString()))
        return;
    // A newer compaction replaces what was measured after an earlier one.
    const QJsonObject next{{QStringLiteral("session_id"), sessionId},
                           {QStringLiteral("thread"), thread}};
    if (team->leaderCompaction == next)
        return;
    const Team before = *team;
    team->leaderCompaction = next;
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to store a compaction of a team leader.");
}

bool TeamCoordinator::leaderContextMeasured(const QString& sessionId, const QString& thread,
                                            const qint64 tokens) {
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId, thread) || tokens < 0 ||
        team->leaderCompaction.contains(QStringLiteral("tokens")))
        return false;
    const Team before = *team;
    const bool above = team->leaderHandoverTokens > 0 && tokens > team->leaderHandoverTokens;
    if (above)
        team->leaderCompaction.insert(QStringLiteral("tokens"), tokens);
    else
        team->leaderCompaction = {};
    if (commit(*team, before, QStringLiteral("daemon"), {})) {
        qWarning("Unable to store a team leader's size after compaction.");
        return false;
    }
    return above;
}

bool TeamCoordinator::handoverAfterCompactionDue(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    return leader && leader->sessionId == sessionId &&
           team->leaderCompaction.value(QStringLiteral("session_id")).toString() == sessionId &&
           team->leaderCompaction.contains(QStringLiteral("tokens"));
}

bool TeamCoordinator::requestHandoverAfterCompaction(const QString& sessionId,
                                                     const QString& thread) {
    Team* team = mutableTeamOf(sessionId);
    if (!team || !handoverAfterCompactionDue(sessionId))
        return true;
    // A draft the user has yet to read or drop holds the team, also one that failed and could be
    // written over. The compaction waits for it: a refresh answers it, a discard does not.
    if (handover::isDraft(team->leaderHandover))
        return true;
    const Team before = *team;
    const qint64 tokens = team->leaderCompaction.value(QStringLiteral("tokens")).toInteger();
    // The thread was left since; a change of the limit drops the record itself.
    const bool wanted = isAbout(team, sessionId, thread) && team->leaderHandoverTokens > 0 &&
                        tokens > team->leaderHandoverTokens;
    if (wanted && (team->planning || team->paused || !team->quiescedReason.isEmpty()))
        return false;
    // Refused when a handover is already under way: that one answers this compaction too.
    if (wanted)
        stageLeaderHandover(*team, handover::fromCompaction);
    team->leaderCompaction = {};
    return !commit(*team, before, QStringLiteral("daemon"), {});
}

} // namespace faifocode::daemon::teams
