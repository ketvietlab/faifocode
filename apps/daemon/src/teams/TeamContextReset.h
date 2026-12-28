#pragma once

// T-1: when a turn the team starts gets a fresh native context, and the short briefing that
// turn begins with instead of the context it no longer has. Pure functions of the team.
#include "teams/Team.h"

namespace faifocode::daemon::teams::context_reset {

inline const QString taskChanged = QStringLiteral("task_changed");
inline const QString thresholdReached = QStringLiteral("threshold");
inline const QString contextSize = QStringLiteral("context_size");
inline const QString cacheCold = QStringLiteral("cache_cold");
// ADR 0142: not a reset. The member returns to a task it left for another, and the turn
// resumes the context it had for that task (session.context_resumed).
inline const QString taskReturned = QStringLiteral("task_returned");
// The most contexts a developer keeps for tasks it left; the oldest is let go past it.
inline constexpr qsizetype maximumParkedContexts = 4;
// ADR 2026-12-09 (reviewer contexts): a reviewer keeps one context per open task, its pull
// request's, bounded only so the team document stays small.
inline constexpr qsizetype maximumReviewerContexts = 32;

// A reviewer's context belongs to the task it reviews: it ends only when the reviewer turns to
// another task (and is parked), never at the turn, size or cold-cache thresholds; the
// provider's own compaction bounds it, as for the leader.
[[nodiscard]] bool contextPerTask(const Member& member);
// A context this large (input, cache read and cache write of the last request) is dearer to
// write back into a cold cache than the briefing that replaces it. Measured over three days of
// local transcripts: after an idle of more than 60 minutes, 184 of 243 Claude requests rewrote
// a cache of about 190 thousand tokens on average, and Codex's cached share of input fell from
// 99.3% (under 5 minutes) to 48.2% (over 60).
inline constexpr qint64 minimumColdContextTokens = 50000;
// The most a briefing takes of the first prompt after a reset.
inline constexpr qsizetype maximumBriefingBytes = 4096;
inline constexpr qsizetype briefingHistory = 5;

// The task a turn the team starts for `member` is about: `hint` (what the team's message
// named) when it is one of the team's, else the developer's task in progress or the task the
// reviewer reviews now. Empty for the leader, who works across tasks and is never reset.
[[nodiscard]] QString memberTask(const Team& team, const Member& member, const QString& hint);

// Whether that turn starts a fresh context: the reason (taskChanged, thresholdReached,
// contextSize, cacheCold, the first that holds in that order), or empty. `mark` is the member's
// current context, or nullopt when the team has none; it is updated to what the team keeps when no
// reset happens: a context the team has not seen yet (a new member, a provider handoff) is adopted
// as it is, never reset.
[[nodiscard]] QString decide(const Team& team, const Member& member,
                             std::optional<ContextMark>& mark, const QString& task,
                             const QString& thread, qint64 turnSequence,
                             const ThreadActivity& activity = {});
// Whether the provider's cache of the thread has gone cold and its context is large: the
// thread rested `team.contextResetIdleMinutes` since its last turn ended, and its known
// context holds minimumColdContextTokens or more.
[[nodiscard]] bool cacheWentCold(const Team& team, const ThreadActivity& activity);

// ADR 0142: whether the context a member left for its task can be resumed by `adapter` at
// `now`: the same provider, and none of the reset rules would end it (the turn threshold
// counted in its own turns, the size threshold, a cold cache).
// A reviewer's context needs only the same provider (contextPerTask).
[[nodiscard]] bool resumable(const Team& team, const Member& member, const ParkedContext& parked,
                             const QString& adapter, const QDateTime& now);
// The parked contexts a member may still return to: those of the team's tasks that are not
// done, at most maximumParkedContexts (maximumReviewerContexts for a reviewer), the most
// recently left kept.
void keepParked(const Team& team, const Member& member, QHash<QString, ParkedContext>& parked);
// The context limit that applies to the member `sessionId`, whose conversation runs `provider`
// on `thread`; 0 for none. A developer's starts a new context on any provider, except under
// `never`. A leader and a reviewer compact after a turn above theirs, on the providers that can;
// under `never` a reviewer's applies only while its context is that of an unfinished task.
[[nodiscard]] int appliedContextLimit(const Team& team, const QString& sessionId,
                                      const QString& provider, const QString& thread);
// ADR 0139: the unfinished task the reviewer `sessionId` still has the context of on `thread`,
// under every `context_reset` rule: only then does its limit apply. Empty for anything else.
[[nodiscard]] QString unfinishedReviewTask(const Team& team, const QString& sessionId,
                                           const QString& thread);
// The note a resumed context begins with, at most maximumBriefingBytes of UTF-8: the task it
// returns to as it is now, its last review and the changes since, and the last history
// entries.
[[nodiscard]] QString resumeNote(const Team& team, const Member& member, const QString& task);

// The briefing, at most maximumBriefingBytes of UTF-8: the goal, the member's role and lane,
// its task (state, round, criteria, its last review with the command for the changes since,
// and the last history entries), and where to read more.
// Only for developers and reviewers: the leader is never reset.
[[nodiscard]] QString briefing(const Team& team, const Member& member, const QString& task);

} // namespace faifocode::daemon::teams::context_reset
