#pragma once

#include <QDateTime>
#include <QString>

#include <optional>

// ADR 0139: a resting conversation compacts its native context while the provider's prompt
// cache is still warm, so the next turn does not rewrite the whole history into a cold cache.
// This is the policy alone; SessionHostIdleCompaction.cpp times it and starts the turn.
namespace faifocode::daemon::idle_compaction {

// The cache lifetime share after which the thread compacts, from the end of its last turn.
inline constexpr double lifetimeShare = 0.9;
// Smaller contexts cost less to rewrite than to summarise.
inline constexpr qint64 minimumContextTokens = 200'000;
// A timer this late (the computer slept) finds the cache gone, and compacting then saves nothing.
inline constexpr qint64 lateToleranceMs = 60'000;
// Claude reports the lifetime of the cache its requests wrote; only the 1-hour one is used.
inline constexpr qint64 claudeOneHourMs = 60LL * 60 * 1000;
// Codex reports none. OpenAI documents a lifetime of at least 30 minutes, refreshed on reuse.
inline constexpr qint64 codexAssumedLifetimeMs = 30LL * 60 * 1000;

struct Thread final {
    QString provider;
    // Empty outside a team. Reviewers retain their context for an unfinished task.
    QString role;
    // Claude only: "1h" or "5m", the lifetime of the cache its last writing request wrote.
    QString cacheTtl;
    QDateTime lastTurnEnded;
    // The last turn was this compaction: its end must not schedule another.
    bool lastTurnCompacted{false};
    bool enabled{true};
    bool unfinishedReviewTask{false};
};

[[nodiscard]] bool eligibleRole(const QString& role, bool unfinishedReviewTask);

// The providers whose native context the daemon can compact after a turn.
[[nodiscard]] bool compactsAfterTurn(const QString& provider);

// Uses occupancy of the successful turn itself. Idle cache settings do not enter this rule.
// `limit` is the team's for the role (Team::compactTokens); 0 is Native, which never compacts.
[[nodiscard]] bool shouldCompactAfterTurn(const QString& provider, const QString& role,
                                          bool unfinishedReviewTask, qint64 turnContextTokens,
                                          qint64 limit);

// When the thread compacts, or nullopt when it never does while it rests.
[[nodiscard]] std::optional<QDateTime> dueAt(const Thread& thread);

struct Moment final {
    QDateTime due;
    QDateTime now;
    // The context size the provider last reported (-1 when unknown).
    qint64 contextTokens{-1};
    // No turn starting or running, no live background task, no pending handoff or reset note.
    bool idle{false};
    bool hasThread{false};
};

// Why the due compaction does not run now ("lapsed", "small", "busy", "no_thread"), or empty.
[[nodiscard]] QString refusal(const Moment& moment);

} // namespace faifocode::daemon::idle_compaction
