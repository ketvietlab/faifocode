// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

namespace faifocode::daemon::teams {
qsizetype TeamCoordinator::sddHistoricalIndex(const Team& team, qint64 number) {
    for (qsizetype index = 0; index < team.planSddHistory.size(); ++index)
        if (team.planSddHistory.at(index).toObject().value("number").toInteger() == number)
            return index;
    return -1;
}

std::optional<Team> TeamCoordinator::sddHandoffRound(const Team& team, qint64 number) {
    if (team.planning || number <= 0)
        return std::nullopt;
    auto scope = team;
    if (number != team.planNumber) {
        const auto index = sddHistoricalIndex(team, number);
        if (index < 0)
            return std::nullopt;
        scope.planSdd = team.planSddHistory.at(index).toObject();
        const bool recovered = scope.planSdd.value("recovered_from") == "ended_manually";
        if (!recovered && planning::sddVersion(scope.planSdd) != 2)
            return std::nullopt;
        scope.planNumber = number;
        scope.repository = scope.planSdd.value("repository").toString();
        scope.integrationBranch = scope.planSdd.value("integration_branch").toString();
        // Ordinary historical retries use the current team's execution scope.
        // Recovery has its own checks and can explicitly use a different scope.
        if (!recovered && (scope.repository != team.repository ||
                           scope.integrationBranch != team.integrationBranch))
            return std::nullopt;
    }
    if (scope.planSdd.value("state") != "approved" || scope.repository.isEmpty() ||
        scope.integrationBranch.isEmpty())
        return std::nullopt;
    return scope;
}

std::optional<Team> TeamCoordinator::sddRecoveryRound(const Team& team, qint64 number) {
    if (number <= 0 || (number == team.planNumber && team.planning))
        return std::nullopt;
    const auto index = sddHistoricalIndex(team, number);
    if (number != team.planNumber && index < 0)
        return std::nullopt;
    auto record =
        number == team.planNumber ? team.planSdd : team.planSddHistory.at(index).toObject();
    if (record.value("state") != "ended_manually" || planning::sddVersion(record) == 0)
        return std::nullopt;
    const auto source = record.value("manual_end_source").toObject();
    const auto repository = record.value("repository").toString();
    const auto base = source.value("integration_branch").toString();
    if (repository.isEmpty() || base.isEmpty() ||
        (number == team.planNumber &&
         (repository != team.repository || base != team.integrationBranch)))
        return std::nullopt;
    auto scope = team;
    scope.planning = false;
    scope.planNumber = number;
    scope.planSdd = std::move(record);
    scope.repository = repository;
    scope.integrationBranch = base;
    scope.planPullRequest = source.value("pull_request").toString();
    return scope;
}

TeamResult TeamCoordinator::recoverSddApproval(const Team& snapshot, qint64 number,
                                               const PullRequestFact& fact,
                                               const QJsonObject& links,
                                               const QJsonObject& confirmation) {
    auto* live = mutableTeam(snapshot.id);
    if (!live || live->revision != snapshot.revision)
        return {.error =
                    TeamError{"stale_revision", "Planning or its tasks changed. Preview again."}};
    const auto scope = sddRecoveryRound(*live, number);
    if (!scope)
        return {.error = TeamError{"round_not_recoverable", "That round cannot be recovered."}};

    auto record = scope->planSdd;
    const auto version = planning::sddVersion(record);
    const auto identityKey = version == 2 ? "feature_id" : "change_id";
    const auto feature = record.value(identityKey).toString();
    const auto repositoryId = record.value("repository_id").toString();
    const auto& receipt = fact.sddMerge;
    if (receipt.isEmpty() || fact.sddRound != number ||
        fact.sddRevision != record.value("revision").toInteger(-1) ||
        receipt.value("repository_id") != repositoryId || receipt.value(identityKey) != feature ||
        receipt.value("integration_branch") != scope->integrationBranch ||
        receipt.value("head") != record.value("head") ||
        receipt.value("pull_request") != fact.url ||
        receipt.value("merge_commit") != fact.mergeCommit ||
        completion::repositoryId(fact.url) != repositoryId)
        return {.error =
                    TeamError{"unverified_pull_request", "Preview a verified host merge first."}};
    const auto currentState = live->planSdd.value("state").toString();
    const bool currentUsesFeature = number != live->planNumber &&
                                    live->planSdd.value(identityKey) == feature &&
                                    live->planSdd.value("repository_id") == repositoryId &&
                                    (live->planning || currentState == "approved");
    if (currentUsesFeature || sddChangeInUse(*scope, feature, repositoryId))
        return {.error =
                    TeamError{"sdd_change_in_use", "This change already has an active round."}};

    const Team before = *live;
    for (auto field = receipt.constBegin(); field != receipt.constEnd(); ++field)
        record.insert(field.key(), field.value());
    record.insert("state", "approved");
    record.insert("recovered_from", "ended_manually");
    record.insert("recovery_confirmation", confirmation);
    record.remove("merge_problem");
    record.insert("task_links", links);
    if (number == live->planNumber) {
        live->planSdd = record;
        live->planPullRequest = fact.url;
        live->planHead = fact.headCommit;
        live->planMergeCommit = fact.mergeCommit;
    } else {
        live->planSddHistory.replace(sddHistoricalIndex(*live, number), record);
    }
    if (const auto failure = commit(*live, before, "user",
                                    {{.kind = "planning_recovered",
                                      .text = "Recovered a manually ended Planning round.",
                                      .data = {{"number", number},
                                               {"pull_request", fact.url},
                                               {"merge_commit", fact.mergeCommit}}}},
                                    true))
        return {.error = failure};
    return {.teamId = live->id};
}

} // namespace faifocode::daemon::teams
