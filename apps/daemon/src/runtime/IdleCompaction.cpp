#include "runtime/IdleCompaction.h"

namespace faifocode::daemon::idle_compaction {

bool compactsAfterTurn(const QString& provider) {
    return provider == "codex" || provider == "claude";
}

bool shouldCompactAfterTurn(const QString& provider, const QString& role, bool unfinishedReviewTask,
                            qint64 turnContextTokens, qint64 limit) {
    return compactsAfterTurn(provider) &&
           (role == "leader" || (role == "reviewer" && unfinishedReviewTask)) && limit > 0 &&
           turnContextTokens > limit;
}

bool eligibleRole(const QString& role, bool unfinishedReviewTask) {
    return role.isEmpty() || role == QStringLiteral("leader") ||
           (role == QStringLiteral("reviewer") && unfinishedReviewTask);
}

std::optional<QDateTime> dueAt(const Thread& thread) {
    if (!thread.enabled || thread.lastTurnCompacted || !thread.lastTurnEnded.isValid())
        return std::nullopt;
    if (!eligibleRole(thread.role, thread.unfinishedReviewTask))
        return std::nullopt;
    qint64 lifetime = 0;
    if (thread.provider == QStringLiteral("claude"))
        lifetime = thread.cacheTtl == QStringLiteral("1h") ? claudeOneHourMs : 0;
    else if (thread.provider == QStringLiteral("codex"))
        lifetime = codexAssumedLifetimeMs;
    if (lifetime <= 0)
        return std::nullopt;
    return thread.lastTurnEnded.addMSecs(static_cast<qint64>(lifetime * lifetimeShare));
}

QString refusal(const Moment& moment) {
    if (moment.now.msecsTo(moment.due) < -lateToleranceMs)
        return QStringLiteral("lapsed");
    if (!moment.hasThread)
        return QStringLiteral("no_thread");
    if (!moment.idle)
        return QStringLiteral("busy");
    if (moment.contextTokens < minimumContextTokens)
        return QStringLiteral("small");
    return {};
}

} // namespace faifocode::daemon::idle_compaction
