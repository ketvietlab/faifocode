#include "teams/TeamRules.h"

#include "agents/ReviewerPolicy.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>

namespace faifocode::daemon::teams::rules {
namespace {

TeamError refusal(const QString& code, const QString& message) { return {code, message}; }

} // namespace

std::optional<TeamError> validGoal(const QString& goal) {
    if (goal.size() > maximumGoalCharacters)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The goal has %1 characters; a team keeps at most %2.")
                           .arg(goal.size())
                           .arg(maximumGoalCharacters));
    if (const qsizetype bytes = goal.toUtf8().size(); bytes > maximumGoalBytes)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The goal takes %1 bytes as UTF-8; a team keeps at most %2, "
                                      "so it reaches the leader whole.")
                           .arg(bytes)
                           .arg(maximumGoalBytes));
    return std::nullopt;
}

QStringList goalMentions(const QString& goal) {
    static const QRegularExpression mention(
        QStringLiteral("(?:^|(?<=[\\s(\\[{'\"]))@agent/([A-Za-z0-9_-]+)"));
    QStringList numbers;
    for (auto it = mention.globalMatch(goal); it.hasNext();) {
        const QString number = it.next().captured(1);
        if (!numbers.contains(number))
            numbers.append(number);
    }
    return numbers;
}

std::optional<TeamError> validName(const QString& name, const QString& what) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("%1 needs a name.").arg(what));
    if (trimmed.toUtf8().size() > 120)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The name of %1 is longer than 120 bytes.").arg(what));
    for (const QChar character : trimmed)
        if (character.category() == QChar::Other_Control)
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("The name of %1 has a control character.").arg(what));
    return std::nullopt;
}

std::optional<TeamError> validTurnBudget(const QJsonValue& value, int* budget) {
    const double number = value.toDouble(-1);
    const bool inRange = number >= minimumTurnBudget && number <= maximumTurnBudget;
    if (!value.isDouble() || number != std::floor(number) ||
        (!inRange && number != unlimitedTurnBudget))
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("Automatic turns are a whole number from %1 to %2.")
                           .arg(minimumTurnBudget)
                           .arg(maximumTurnBudget));
    *budget = static_cast<int>(number);
    return std::nullopt;
}

std::optional<TeamError> validContextReset(const QJsonValue& value, QString* mode) {
    const QString text = value.toString();
    if (!value.isString() || (text != context_reset::taskAndThreshold &&
                              text != context_reset::threshold && text != context_reset::never))
        return refusal(
            QStringLiteral("invalid_payload"),
            QStringLiteral("A context reset is task_and_threshold, threshold or never."));
    *mode = text;
    return std::nullopt;
}

std::optional<TeamError> validContextResetTurns(const QJsonValue& value, int* turns) {
    const double number = value.toDouble(-1);
    if (!value.isDouble() || number != std::floor(number) ||
        (number != 0 &&
         (number < context_reset::minimumTurns || number > context_reset::maximumTurns)))
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The context reset threshold is 0 (off) or a whole number "
                                      "from %1 to %2 turns.")
                           .arg(context_reset::minimumTurns)
                           .arg(context_reset::maximumTurns));
    *turns = static_cast<int>(number);
    return std::nullopt;
}

std::optional<TeamError> validContextResetIdleMinutes(const QJsonValue& value, int* minutes) {
    const double number = value.toDouble(-1);
    if (!value.isDouble() || number != std::floor(number) ||
        (number != 0 && (number < context_reset::minimumIdleMinutes ||
                         number > context_reset::maximumIdleMinutes)))
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The context reset idle time is 0 (off) or a whole number "
                                      "of minutes from %1 to %2.")
                           .arg(context_reset::minimumIdleMinutes)
                           .arg(context_reset::maximumIdleMinutes));
    *minutes = static_cast<int>(number);
    return std::nullopt;
}

std::optional<TeamError> readContextLimits(const QJsonObject& payload, Team& team) {
    const QJsonValue turns = payload.value(QStringLiteral("context_reset_turns"));
    if (!turns.isUndefined())
        if (auto invalid = validContextResetTurns(turns, &team.contextResetTurns))
            return invalid;
    const QJsonValue minutes = payload.value(QStringLiteral("context_reset_idle_minutes"));
    if (!minutes.isUndefined())
        if (auto invalid = validContextResetIdleMinutes(minutes, &team.contextResetIdleMinutes))
            return invalid;
    for (const auto& [key, tokens] :
         {std::pair{QStringLiteral("leader_compact_tokens"), &team.leaderCompactTokens},
          std::pair{QStringLiteral("context_reset_tokens"), &team.contextResetTokens},
          std::pair{QStringLiteral("reviewer_compact_tokens"), &team.reviewerCompactTokens}}) {
        const QJsonValue value = payload.value(key);
        if (value.isUndefined())
            continue;
        const double number = value.toDouble(-1);
        // The wider range context_reset_tokens once took: a client may send such a value back.
        const bool unchanged = value.isDouble() && number == *tokens;
        if (!unchanged && (!value.isDouble() || number != std::floor(number) ||
                           (number != 0 && (number < context_reset::minimumContextTokens ||
                                            number > context_reset::maximumContextTokens))))
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("%1 is 0 (Native) or a whole number from %2 to %3.")
                               .arg(key)
                               .arg(context_reset::minimumContextTokens)
                               .arg(context_reset::maximumContextTokens));
        *tokens = static_cast<int>(number);
    }
    const QJsonValue handover = payload.value(QStringLiteral("leader_handover_tokens"));
    if (!handover.isUndefined()) {
        const double number = handover.toDouble(-1);
        if (!handover.isDouble() || number != std::floor(number) ||
            (number != 0 && (number < context_reset::minimumHandoverTokens ||
                             number > context_reset::maximumHandoverTokens)))
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("leader_handover_tokens is 0 (off) or a whole number "
                                          "from %1 to %2.")
                               .arg(context_reset::minimumHandoverTokens)
                               .arg(context_reset::maximumHandoverTokens));
        // A new limit applies from the next compaction: what waits from before is dropped.
        if (team.leaderHandoverTokens != static_cast<int>(number))
            team.leaderCompaction = {};
        team.leaderHandoverTokens = static_cast<int>(number);
    }
    // Checked whichever of the two changed: the handover is looked at after a compaction.
    if ((!handover.isUndefined() ||
         !payload.value(QStringLiteral("leader_compact_tokens")).isUndefined()) &&
        team.leaderCompactTokens > 0 && team.leaderHandoverTokens >= team.leaderCompactTokens)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("The leader's handover limit must be below its context "
                                      "limit."));
    return std::nullopt;
}

std::optional<TeamError> validReviewRounds(const QJsonValue& value, int* rounds) {
    const double number = value.toDouble(-1);
    if (!value.isDouble() || number != std::floor(number) || number < unlimitedReviewRounds ||
        number > maximumReviewRounds)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("A team reviews a task in one to five passes before the "
                                      "leader decides, or with no limit (%1).")
                           .arg(unlimitedReviewRounds));
    *rounds = static_cast<int>(number);
    return std::nullopt;
}

std::optional<TeamError> validLanguage(const QString& language) {
    if (!::faifocode::remote::team_language::isSupported(language))
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("Choose a content preference: follow prompt (\"auto\"), "
                                      "English (\"en\") or Vietnamese (\"vi\")."));
    return std::nullopt;
}

std::optional<TeamError> validReviewPlace(const QJsonValue& value, QString* place) {
    const QString text = value.toString();
    if (text != place::board && text != place::pullRequest)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("A team reviews on the board (\"board\") or on the pull "
                                      "request (\"pull_request\")."));
    *place = text;
    return std::nullopt;
}

std::optional<TeamError> validDeveloperFixesMinor(const QJsonValue& value, bool* allowed) {
    if (!value.isBool())
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("developer_fixes_minor is true or false."));
    *allowed = value.toBool();
    return std::nullopt;
}

std::optional<TeamError> validBranch(const QString& branch) {
    if (branch.isEmpty())
        return std::nullopt;
    const auto invalid = [&branch] {
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("\"%1\" is not a branch name.").arg(branch));
    };
    if (branch.startsWith(QLatin1Char('-')) || branch == QStringLiteral("@") ||
        branch.endsWith(QLatin1Char('.')) || branch.contains(QStringLiteral("..")) ||
        branch.contains(QStringLiteral("@{")) || branch.toUtf8().size() > 255)
        return invalid();
    for (const QChar character : branch)
        if (character.category() == QChar::Other_Control || character == QLatin1Char(' ') ||
            QStringLiteral("~^:?*[\\").contains(character))
            return invalid();
    for (const QString& component : branch.split(QLatin1Char('/')))
        if (component.isEmpty() || component.startsWith(QLatin1Char('.')) ||
            component.endsWith(QStringLiteral(".lock")))
            return invalid();
    return std::nullopt;
}

std::optional<TeamError> canCreate(const Team& team, const QList<Candidate>& candidates) {
    if (auto invalid = validName(team.name, QStringLiteral("The team")))
        return invalid;
    if (team.count(role::leader) == 0)
        return refusal(QStringLiteral("role_required"), QStringLiteral("A team needs a leader."));
    if (team.count(role::leader) > 1)
        return refusal(QStringLiteral("role_taken"), QStringLiteral("A team has one leader."));
    if (team.count(role::reviewer) > maximumReviewers)
        return refusal(QStringLiteral("role_taken"),
                       QStringLiteral("A team has at most three reviewers."));
    const int developers = team.count(role::developer);
    if (developers < 1)
        return refusal(QStringLiteral("last_developer"),
                       QStringLiteral("A team needs at least one developer."));
    if (developers > maximumDevelopers)
        return refusal(QStringLiteral("team_full"),
                       QStringLiteral("A team has at most ten developers."));
    if (team.mergePolicy != role::leader && team.mergePolicy != QStringLiteral("user"))
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("Who merges tasks is \"leader\" or \"user\"."));
    int rounds = 0;
    if (auto invalid = validReviewRounds(team.maxRounds, &rounds))
        return invalid;
    QString place;
    if (auto invalid = validReviewPlace(team.reviewPlace, &place))
        return invalid;
    QSet<QString> seen;
    Team growing = team;
    growing.members.clear();
    for (const Member& member : team.members) {
        if (member.role != role::leader && member.role != role::developer &&
            member.role != role::reviewer)
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("Unknown role %1.").arg(member.role));
        if (seen.contains(member.sessionId))
            return refusal(QStringLiteral("already_member"),
                           QStringLiteral("A conversation has one role on a team."));
        seen.insert(member.sessionId);
        Candidate candidate;
        for (const Candidate& entry : candidates)
            if (entry.sessionId == member.sessionId)
                candidate = entry;
        if (candidate.sessionId.isEmpty())
            return refusal(
                QStringLiteral("invalid_payload"),
                QStringLiteral("The conversation of %1 does not exist.").arg(member.name));
        if (auto refused = canAddMember(growing, member, candidate))
            return refused;
        if (member.role == role::leader && team.count(role::reviewer) == 0)
            if (auto refused = leaderCanReview(team, candidate.provider))
                return refused;
        growing.members.append(member);
    }
    return std::nullopt;
}

std::optional<TeamError> leaderCanReview(const Team& team, const QString& provider) {
    if (reviewer::supported(provider, team.executionPolicy))
        return std::nullopt;
    return refusal(QStringLiteral("reviewer_unsupported"),
                   QStringLiteral("With no reviewer the leader reviews the tasks. %1")
                       .arg(reviewer::unsupportedMessage(provider)));
}

std::optional<TeamError> canAddMember(const Team& team, const Member& member,
                                      const Candidate& candidate) {
    if (auto invalid = validName(member.name, QStringLiteral("a member")))
        return invalid;
    if (candidate.teamId != 0 || team.member(candidate.sessionId))
        return refusal(QStringLiteral("already_member"),
                       QStringLiteral("This conversation is already on a team."));
    if (candidate.repository != team.repository)
        return refusal(QStringLiteral("other_repository"),
                       QStringLiteral("A member works in the team's repository."));
    if (member.role == role::leader && team.count(role::leader) > 0)
        return refusal(QStringLiteral("role_taken"), QStringLiteral("The team has a leader."));
    if (member.role == role::reviewer && team.count(role::reviewer) >= maximumReviewers)
        return refusal(QStringLiteral("role_taken"),
                       QStringLiteral("The team has three reviewers, the most a team has."));
    if (member.role == role::reviewer &&
        !reviewer::supported(candidate.provider, candidate.executionPolicy))
        return refusal(QStringLiteral("reviewer_unsupported"),
                       reviewer::unsupportedMessage(candidate.provider));
    if (member.role == role::developer) {
        if (team.count(role::developer) >= maximumDevelopers)
            return refusal(QStringLiteral("team_full"),
                           QStringLiteral("The team has ten developers."));
    }
    return std::nullopt;
}

std::optional<TeamError> canRemoveMember(const Team& team, const QString& sessionId) {
    const Member* member = team.member(sessionId);
    if (!member)
        return refusal(QStringLiteral("not_member"),
                       QStringLiteral("This conversation is not on the team."));
    // The last reviewer may leave: the leader reviews then (checked by the coordinator, which
    // knows the leader's agent).
    if (member->role == role::reviewer)
        return std::nullopt;
    if (member->role != role::developer)
        return refusal(
            QStringLiteral("role_required"),
            QStringLiteral("A team keeps its %1; delete the team instead.").arg(member->role));
    if (team.count(role::developer) <= 1)
        return refusal(QStringLiteral("last_developer"),
                       QStringLiteral("A team keeps at least one developer."));
    return std::nullopt;
}

std::optional<TeamError> fence(const Team& team, const QString& type, const QJsonObject& payload) {
    const QJsonValue expected = payload.value(QStringLiteral("expected_revision"));
    if (!expected.isDouble())
        return std::nullopt;
    const qint64 seen = expected.toInteger();
    qint64 changed = 0;
    if (type == QStringLiteral("team.decision.answer")) {
        const Decision* decision =
            team.decision(payload.value(QStringLiteral("decision_id")).toString());
        changed = decision ? decision->changedRevision : 0;
    } else if (type == QStringLiteral("team.decisions.answer_batch")) {
        for (const auto value : payload.value("answers").toArray()) {
            const auto id = value.toObject().value("decision_id").toString();
            if (const auto* decision = team.decision(id))
                changed = std::max(changed, decision->changedRevision);
        }
    } else if (type == QStringLiteral("team.update")) {
        changed = team.settingsRevision;
    } else if (type == QStringLiteral("team.delete") ||
               type == QStringLiteral("team.provider.set")) {
        changed = std::max(team.settingsRevision, team.membersRevision);
    } else if (type == QStringLiteral("team.member.add") ||
               type == QStringLiteral("team.member.remove") ||
               type == QStringLiteral("team.member.join")) {
        changed = team.membersRevision;
    } else if (type == QStringLiteral("team.task.handover") ||
               type == QStringLiteral("team.task.update") ||
               type == QStringLiteral("team.task.close") ||
               type == QStringLiteral("team.task.step.add") ||
               type == QStringLiteral("team.task.step.remove") ||
               type == QStringLiteral("team.review.decide")) {
        const Task* task = team.task(payload.value(QStringLiteral("task_id")).toString());
        changed = task ? task->changedRevision : 0;
    }
    if (changed <= seen)
        return std::nullopt;
    return TeamError{QStringLiteral("stale_team"),
                     QStringLiteral("The team changed after you looked at it. Look again.")};
}

} // namespace faifocode::daemon::teams::rules
