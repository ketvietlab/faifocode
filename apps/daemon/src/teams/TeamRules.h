#pragma once

#include "teams/Team.h"

#include <QJsonValue>

#include <optional>

namespace faifocode::daemon::teams {

// A refusal with its protocol error code (ADR 0114, "Protocol").
struct TeamError final {
    QString code;
    QString message;
};

// What the rules need to know about a conversation that is, or would become, a member.
struct Candidate final {
    QString sessionId;
    QString repository;
    QString provider;
    // A Codex reviewer needs "full" (faifocode#295).
    QString executionPolicy;
    // The team it is on already, 0 for none.
    qint64 teamId{0};
};

// Membership rules, without side effects. Each returns the first rule the change breaks.
namespace rules {

// The agents a team member may run on (team.create, team.member.add, team.provider.set).
[[nodiscard]] inline bool knownProvider(const QString& provider) {
    return provider == QStringLiteral("codex") || provider == QStringLiteral("claude") ||
           provider == QStringLiteral("cursor") || provider == QStringLiteral("copilot") ||
           provider == QStringLiteral("antigravity") || provider == QStringLiteral("grok");
}

// A new team: exactly one leader, up to three reviewers (T-23), one to ten developers, all distinct
// conversations of `repository` on no team, each reviewer an agent that can review. With no
// reviewer the leader reviews, so its agent has to be one that can.
[[nodiscard]] std::optional<TeamError> canCreate(const Team& team,
                                                 const QList<Candidate>& candidates);
// Whether the leader on `provider` can review the team's tasks itself, under the team's policy.
[[nodiscard]] std::optional<TeamError> leaderCanReview(const Team& team, const QString& provider);
[[nodiscard]] std::optional<TeamError> canAddMember(const Team& team, const Member& member,
                                                    const Candidate& candidate);
[[nodiscard]] std::optional<TeamError> canRemoveMember(const Team& team, const QString& sessionId);
[[nodiscard]] std::optional<TeamError> validName(const QString& name, const QString& what);
// The longest goal a team keeps, in UTF-16 characters (ADR 0114): long enough for an issue
// with its context and links. A longer goal is refused, never cut.
inline constexpr qsizetype maximumGoalCharacters = 16000;
// The goal also fits in UTF-8 bytes: the leader's first turn is one team message, which the
// broker cuts at AgentBroker::maximumBodyBytes (32 KiB). The goal keeps 24 KiB of it, so the
// rest of that turn (members, the mentioned conversations) fits too. Accented letters, other
// scripts and emoji take more than one byte each, so such a goal reaches this limit first.
inline constexpr qsizetype maximumGoalBytes = 24 * 1024;
// The mentioned conversations the leader's first turn lists, and the longest title it shows.
inline constexpr qsizetype maximumListedMentions = 20;
inline constexpr qsizetype maximumMentionTitleCharacters = 80;
[[nodiscard]] std::optional<TeamError> validGoal(const QString& goal);
// The conversation numbers a goal mentions as `@agent/<number>`, each once, in order. The `@`
// follows the start, a space or an opening bracket or quote, as the app's editor draws them.
[[nodiscard]] QStringList goalMentions(const QString& goal);
// A branch a team names (its integration branch): empty for none, or a name git accepts
// (`git check-ref-format --branch`) that cannot be read as an option.
[[nodiscard]] std::optional<TeamError> validBranch(const QString& branch);
// A team's automatic-turn budget: a whole number from minimumTurnBudget to maximumTurnBudget, or
// unlimitedTurnBudget.
// Sets `budget` when it is one.
[[nodiscard]] std::optional<TeamError> validTurnBudget(const QJsonValue& value, int* budget);
// T-40: a team's review rounds (1 or 2) and review place ("board" or "pull_request").
[[nodiscard]] std::optional<TeamError> validReviewRounds(const QJsonValue& value, int* rounds);
[[nodiscard]] std::optional<TeamError> validReviewPlace(const QJsonValue& value, QString* place);
// Whether a developer closes a pass with only minor findings: true or false, nothing else.
[[nodiscard]] std::optional<TeamError> validDeveloperFixesMinor(const QJsonValue& value,
                                                                bool* allowed);
// T-1: a team's context reset policy (context_reset::taskAndThreshold, threshold or never),
// and its turn threshold: 0 (off) or a whole number from context_reset::minimumTurns to
// maximumTurns.
[[nodiscard]] std::optional<TeamError> validContextReset(const QJsonValue& value, QString* mode);
[[nodiscard]] std::optional<TeamError> validContextResetTurns(const QJsonValue& value, int* turns);
// The minutes a thread rests before a woken member may start fresh: 0 (off) or a whole number
// from context_reset::minimumIdleMinutes to maximumIdleMinutes.
[[nodiscard]] std::optional<TeamError> validContextResetIdleMinutes(const QJsonValue& value,
                                                                    int* minutes);
// The context settings team.create and team.update share: context_reset_turns,
// context_reset_idle_minutes, and the size limit of each role (context_reset_tokens for the
// developers, leader_compact_tokens, reviewer_compact_tokens), which is 0 (Native), a whole
// number from context_reset::minimumContextTokens to maximumContextTokens, or the value the
// team already has; and leader_handover_tokens, 0 (off) or a whole number in the handover
// range that is below the leader's limit. Sets those present on `team`; after a refusal some
// may be set.
[[nodiscard]] std::optional<TeamError> readContextLimits(const QJsonObject& payload, Team& team);
// T-56: a team's language is one team_language supports.
[[nodiscard]] std::optional<TeamError> validLanguage(const QString& language);
// ADR 0116 §4: a change that carries `expected_revision` is refused with stale_team when the
// part it acts on changed after that revision: a decision answer its decision, team.update
// the settings, team.delete the settings and the members, a member change the members, a
// handover its task. A change without it, or a part that does not exist, is left to the
// command's own rules.
[[nodiscard]] std::optional<TeamError> fence(const Team& team, const QString& type,
                                             const QJsonObject& payload);

} // namespace rules
} // namespace faifocode::daemon::teams
