// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamCoordinator.h"

#include "teams/TeamCompletionPolicy.h"
#include "teams/sdd/ArtifactReader.h"

namespace faifocode::daemon::teams {

bool TeamCoordinator::sddChangeInUse(const Team& team, const QString& change,
                                     const QString& repositoryId) const {
    const auto reserved = [&](const QJsonObject& record) {
        const auto lifecycle = record.value("state").toString();
        return record.value("change_id") == change && lifecycle != "cancelled" &&
               lifecycle != "ended_manually" && lifecycle != "archived" &&
               ((!repositoryId.isEmpty() && record.value("repository_id") == repositoryId) ||
                record.value("repository") == team.repository);
    };
    for (const auto& owner : teams_) {
        if (owner.id != team.id && reserved(owner.planSdd))
            return true;
        for (const auto& prior : owner.planSddHistory)
            if (reserved(prior.toObject()))
                return true;
    }
    return false;
}

TeamResult TeamCoordinator::recordSddCheck(const Team& snapshot, const QString& actor,
                                           const QString& change, const QString& repositoryId,
                                           const QString& head, bool checked, bool valid,
                                           const QJsonObject& validation) {
    auto* live = mutableTeam(snapshot.id);
    if (!live || actorRole(*live, actor) != role::leader)
        return {.error = TeamError{"forbidden", "Only the Planning leader can select a change."}};
    if (!live->planningPullRequestOpen() || live->planSdd.isEmpty() ||
        live->planNumber != snapshot.planNumber || live->repository != snapshot.repository ||
        live->integrationBranch != snapshot.integrationBranch ||
        live->membersRevision != snapshot.membersRevision ||
        live->planSdd.value("revision") != snapshot.planSdd.value("revision"))
        return {.error = TeamError{"stale_revision", "The Spec-driven Planning round changed."}};
    const auto declared = live->planSdd.value("change_id").toString();
    const auto pinned = live->planSdd.value("repository_id").toString();
    if (!sdd::detail::validId(change) || (checked ? declared != change : !declared.isEmpty()) ||
        (!pinned.isEmpty() && repositoryId != pinned))
        return {.error = TeamError{"sdd_conflict", "Use the round's change and repository."}};
    if (sddChangeInUse(*live, change, repositoryId))
        return {.error = TeamError{"sdd_change_in_use", "This change is already active."}};
    const Team before = *live;
    auto& record = live->planSdd;
    record.insert("change_id", change);
    record.insert("repository", live->repository);
    if (!repositoryId.isEmpty())
        record.insert("repository_id", repositoryId);
    record.insert("head", head);
    record.insert("state", !checked ? "declared" : valid ? "checked" : "invalid");
    if (checked)
        record.insert("validation", validation);
    else
        record.remove("validation");
    record.remove("merge_problem");
    if (record == before.planSdd)
        return {.teamId = live->id};
    record.insert("revision", record.value("revision").toInteger() + 1);
    if (const auto error = commit(*live, before, actor,
                                  {{.kind = checked ? "sdd_checked" : "sdd_declared",
                                    .text = checked ? "Checked the Spec-driven snapshot."
                                                    : "Declared the Spec-driven change.",
                                    .data = {{"number", live->planNumber},
                                             {"revision", record.value("revision")},
                                             {"change_id", change},
                                             {"head", head}}}},
                                  true))
        return {.error = error};
    return {.teamId = live->id};
}

bool TeamCoordinator::applySddPlanFact(Team& team, const PullRequestFact& fact,
                                       QList<Update>& updates) {
    auto& sdd = team.planSdd;
    if (!team.planningPullRequestOpen() || team.planPullRequest.isEmpty() ||
        fact.sddRound != team.planNumber || fact.sddRevision != sdd.value("revision").toInteger() ||
        !fact.error.isEmpty() || !fact.originId)
        return false;
    QString problem;
    const auto pinned = sdd.value("repository_id").toString();
    if (fact.url != team.planPullRequest)
        problem = "wrong_pull_request";
    else if (fact.fromFork == std::optional(true))
        problem = "fork";
    else if (fact.originId->isEmpty() || fact.repositoryId != *fact.originId ||
             (!pinned.isEmpty() && pinned != *fact.originId) ||
             fact.originRepository != team.repository ||
             completion::repositoryId(fact.url) != fact.repositoryId)
        problem = "wrong_repository";
    else if (fact.headBranch != team.planBranch() || fact.baseBranch != team.integrationBranch)
        problem = "wrong_branch";
    else if (fact.state == "closed")
        problem = "closed";
    else if (fact.state == "merged") {
        const auto change = sdd.value("change_id").toString();
        if (fact.draft)
            problem = "draft";
        else if (sdd.value("state") != "checked" || pinned.isEmpty() ||
                 sdd.value("head") != fact.headCommit)
            problem = "wrong_head";
        else if (sddChangeInUse(team, change, pinned))
            problem = "change_in_use";
        else if (!fact.sddError.isEmpty())
            problem = fact.sddError;
        else if (fact.sddMerge.value("repository_id") != pinned ||
                 fact.sddMerge.value("change_id") != change ||
                 fact.sddMerge.value("pull_request") != fact.url ||
                 fact.sddMerge.value("head") != fact.headCommit ||
                 fact.sddMerge.value("merge_commit") != fact.mergeCommit ||
                 fact.sddMerge.value("branch") != fact.headBranch ||
                 fact.sddMerge.value("integration_branch") != fact.baseBranch ||
                 fact.sddMerge.value("artifacts").toObject().isEmpty() ||
                 fact.sddMerge.value("baselines").toObject().isEmpty())
            problem = "missing_snapshot";
    }
    if (problem.isEmpty()) {
        if (fact.state == "open" && sdd.contains("merge_problem")) {
            sdd.remove("merge_problem");
            updates.append({.kind = "sdd_merge_observed", .text = "The Planning PR is open."});
        }
        return true;
    }
    if (sdd.value("merge_problem") != problem) {
        sdd.insert("merge_problem", problem);
        updates.append(
            {.kind = "sdd_merge_observed",
             .text = QStringLiteral("Spec-driven Planning merge blocked (%1).").arg(problem),
             .data = {{"code", problem}, {"number", team.planNumber}}});
    }
    if (problem == "closed" || problem == "fork" || problem == "wrong_branch")
        return true; // The Standard Planning handler can release the old PR link.
    return false;
}

} // namespace faifocode::daemon::teams
