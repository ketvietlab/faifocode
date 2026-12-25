#pragma once

// ADR 0067 and ADR 0114 §2 (faifocode#295): which conversations may review. Claude enforces the
// read-only review guard on every tool call. Codex, Cursor, Antigravity and Grok Build review
// only under the conversation's own Full access, and the daemon checks the reviewed branch after
// each of their review turns (ReviewIntegrity). Copilot never reviews.
#include <QString>

namespace faifocode::daemon::reviewer {

// A Codex, Cursor, Antigravity or Grok Build reviewer's turns run with Full access; the branch
// check stands in for the guard. (Antigravity's plan mode still edits, and Grok Build runs `mkdir`
// and `touch` without asking, so neither has a read-only review.)
[[nodiscard]] inline bool checksBranch(const QString& provider) {
    return provider == QStringLiteral("codex") || provider == QStringLiteral("cursor") ||
           provider == QStringLiteral("antigravity") || provider == QStringLiteral("grok");
}

[[nodiscard]] inline bool supported(const QString& provider, const QString& executionPolicy) {
    if (provider == QStringLiteral("claude"))
        return true;
    return checksBranch(provider) && executionPolicy == QStringLiteral("full");
}

// A team reviewer's own policy: a Codex, Cursor, Antigravity or Grok Build one takes the team's
// Full access, so it may review (faifocode#295); any other keeps a conversation's default (empty).
[[nodiscard]] inline QString teamReviewerPolicy(const QString& provider,
                                                const QString& teamPolicy) {
    return checksBranch(provider) && teamPolicy == QStringLiteral("full") ? teamPolicy : QString{};
}

// Why a conversation cannot review, in the words the clients show.
[[nodiscard]] inline QString unsupportedMessage(const QString& provider) {
    if (provider == QStringLiteral("codex"))
        return QStringLiteral("Codex can review only with Full access.");
    if (provider == QStringLiteral("cursor"))
        return QStringLiteral("Cursor can review only with Full access.");
    if (provider == QStringLiteral("antigravity"))
        return QStringLiteral("Antigravity can review only with Full access.");
    if (provider == QStringLiteral("grok"))
        return QStringLiteral("Grok Build can review only with Full access.");
    return QStringLiteral(
        "A reviewer must be a Claude conversation, or Codex, Cursor, Antigravity or Grok Build "
        "with Full access.");
}

} // namespace faifocode::daemon::reviewer
