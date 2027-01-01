// SPDX-License-Identifier: MPL-2.0
// Planning by pull request (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the
// owner works with the leader alone, the leader commits the plan on its own branch and opens
// a pull request into the integration branch, and the owner's merge ends planning.
#include "teams/TeamCoordinator.h"

#include <QRegularExpression>

namespace faifocode::daemon::teams {
namespace {

bool isCommitId(const QString& text) {
    static const QRegularExpression commit(QStringLiteral("\\A[0-9a-f]{40}\\z"));
    return commit.match(text).hasMatch();
}

} // namespace

std::optional<TeamError> TeamCoordinator::changePullRequestPlanning(Team& team, const bool planning,
                                                                    const bool cancelled,
                                                                    QList<Update>& updates) const {
    if (!planning) {
        // The owner may end planning without a merged plan; the leader goes on from the
        // conversation, as with the earlier planning flag.
        team.planning = false;
        updates.append(
            {.kind = cancelled ? QStringLiteral("planning_cancelled")
                               : QStringLiteral("planning_ended"),
             .text = cancelled
                         ? say(team.language,
                               QT_TRANSLATE_NOOP("Team", "Spec-driven Planning was cancelled."))
                         : say(team.language,
                               QT_TRANSLATE_NOOP("Team", "Planning ended without a merged "
                                                         "plan."))});
        return std::nullopt;
    }
    if (team.repository.isEmpty() || team.integrationBranch.isEmpty())
        return TeamError{QStringLiteral("planning_conflict"),
                         QStringLiteral("Planning requires a repository and an integration "
                                        "branch.")};
    team.planningByPullRequest = true;
    team.planning = true;
    if (team.planNumber > 0 && team.planSdd.isEmpty()) {
        QJsonObject prior{{"number", team.planNumber}, {"standard", true}};
        if (team.tracksStandardPlan) {
            prior.insert("tracked", true);
            prior.insert("standard_tasks", QJsonArray::fromStringList(team.standardPlanTasks));
        }
        if (!team.planPullRequest.isEmpty())
            prior.insert("pull_request", team.planPullRequest);
        if (!team.planMergeCommit.isEmpty())
            prior.insert("merge_commit", team.planMergeCommit);
        team.standardPlanHistory.append(prior);
    }
    team.tracksStandardPlan = true;
    team.standardPlanTasks.clear();
    if (!team.planSdd.isEmpty()) {
        auto prior = team.planSdd;
        prior.insert("number", team.planNumber);
        if (!team.planPullRequest.isEmpty())
            prior.insert("pull_request", team.planPullRequest);
        team.planSddHistory.append(prior);
        team.planSdd = {};
    }
    ++team.planNumber;
    team.planPullRequest.clear();
    team.planHead.clear();
    team.planMergeCommit.clear();
    team.planSwitchWorktree.clear();
    team.planSwitchSource.clear();
    updates.append(
        {.kind = QStringLiteral("planning_started"),
         .text = say(team.language, QT_TRANSLATE_NOOP("Team", "Planning with the leader: the plan "
                                                              "goes in a pull request from %1."))
                     .arg(team.planBranch()),
         .data = {{QStringLiteral("branch"), team.planBranch()},
                  {QStringLiteral("number"), team.planNumber}}});
    return std::nullopt;
}

QString TeamCoordinator::planningInstructions(const Team& team) {
    auto instructions =
        QStringLiteral(
            "Planning is open: the user works out the plan with you alone, and no new task "
            "goes to the developers until it merges. Your checkout is on the plan branch %1, "
            "made from %2. Discuss the goal with the user, then write the plan there: "
            "documents, decision records (ADRs), mocks and images, whatever the plan needs, "
            "but no product code. When the plan is ready, commit it and call "
            "team_planning_pr_preflight with these arguments: number %3 (the integer "
            "plan_pull_request.number from team_get), repository (the full HTTPS URL of the "
            "repository the pull request goes to), head %1 and base %2 (branch names). After "
            "it succeeds, push to origin and open the pull request with those explicit "
            "repository, head and base values. Open it as soon as the plan is ready to read: "
            "opening it asks for nothing, and only the user's merge approves it. "
            "FaifoCode finds the pull "
            "request and tells you when it merges; then you split the merged plan into tasks. "
            "Until then team_task_create is refused.")
            .arg(team.planBranch(), team.integrationBranch, QString::number(team.planNumber));
    if (team.count(role::reviewer) > 0)
        instructions +=
            QStringLiteral(
                " The team has a reviewer. After the pull request is open, and after each new "
                "head you push, call team_planning_review_offer with number %1 "
                "(plan_pull_request.number) and head_commit (that head's 40 characters), then "
                "call request_user_decision with the team_decision_id it returns "
                "and end your turn. The user chooses: never answer it or ask it in your own "
                "words. FaifoCode sends the review and returns its verdict to you. With "
                "findings, fix them or say why not, commit, push, tell the user and offer "
                "again; with none, tell the user the plan is ready to merge. A review never "
                "blocks the merge.")
                .arg(team.planNumber);
    if (planning::sddVersion(team.planSdd) == 2)
        instructions += QStringLiteral(
            " This round uses Spec Kit V2. Supply planning_sdd_version=2 to the Spec-driven "
            "tools. Select one feature_id with team_planning_sdd_declare and commit the inputs "
            "under specs/<feature_id>/ with the project rules. Run team_planning_sdd_check "
            "at the exact head before the owner reviews and merges the pull request. "
            "If you change the head, check it again.");
    else if (!team.planSdd.isEmpty())
        instructions += QStringLiteral(
            " This round uses Spec-driven Planning. Declare one change with "
            "team_planning_sdd_declare. Commit the change artifacts on this branch, then "
            "call team_planning_sdd_check at that exact head before the owner reviews "
            "and merges the pull request. If you change the head, check it again.");
    return instructions;
}

QString TeamCoordinator::planningTurnNote(const Team& team) {
    return team.planningPullRequestOpen()
               ? QStringLiteral(
                     "Team planning: open. Plan on %1 (no product code). Run "
                     "team_planning_pr_preflight(number=%3, repository=full HTTPS URL, head=%1, "
                     "base=%2) before the PR; team_planning_review_offer takes number and "
                     "head_commit. team_task_create is refused until merge.")
                     .arg(team.planBranch(), team.integrationBranch,
                          QString::number(team.planNumber))
               : QStringLiteral("Team planning: closed. Plans are merged pull requests in %1; "
                                "tasks can be created.")
                     .arg(team.integrationBranch);
}

void TeamCoordinator::planningOpened(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader || !team->leaderStarted || !team->planningPullRequestOpen())
        return;
    wake(*team, {.teamId = teamId,
                 .teamName = team->name,
                 .toSession = leader->sessionId,
                 .kind = QStringLiteral("team"),
                 .body = planningInstructions(*team)});
}

void TeamCoordinator::notePlanProblem(const Team& team, const QString& problem,
                                      const bool actionable, QList<Update>& updates) {
    const QString last = planNotes_.value(team.id);
    // What only a remote that does not answer would say never hides or repeats a real reason.
    if (last == problem || (!actionable && !last.isEmpty()))
        return;
    planNotes_.insert(team.id, problem);
    updates.append({.kind = QStringLiteral("planning_pull_request"),
                    .text = problem,
                    .actionable = actionable,
                    .actor = QStringLiteral("daemon")});
}

void TeamCoordinator::linkPlanPullRequest(Team& team, const PullRequestLink& link,
                                          QList<Update>& updates) {
    if (!team.planningPullRequestOpen() || !team.planPullRequest.isEmpty() ||
        !linkIsFor(team, Task{.id = QStringLiteral("plan"), .branch = team.planBranch()}, link))
        return;
    if (link.unanswered) {
        notePlanProblem(team,
                        QStringLiteral("GitHub did not answer whether branch %1 has a pull "
                                       "request. It is asked again at each check.")
                            .arg(link.branch),
                        false, updates);
        return;
    }
    if (!link.url.startsWith(QStringLiteral("https://"))) {
        if (!link.problem.isEmpty())
            notePlanProblem(team,
                            QStringLiteral("The plan has no linked pull request. ") + link.problem,
                            !link.quiet, updates);
        return;
    }
    planNotes_.remove(team.id);
    team.planPullRequest = link.url;
    updates.append(
        {.kind = QStringLiteral("planning_pull_request"),
         .text = say(team.language, QT_TRANSLATE_NOOP("Team", "The plan's pull request %1 is open "
                                                              "from %2."))
                     .arg(team.planPullRequest, team.planBranch()),
         .actionable = true,
         .data = {{QStringLiteral("pull_request"), team.planPullRequest}},
         .actor = QStringLiteral("daemon")});
}

bool TeamCoordinator::isOpenPlanPullRequest(const Team& team, const PullRequestFact& fact) const {
    const Task plan{.id = QStringLiteral("plan"), .branch = team.planBranch()};
    return team.planningPullRequestOpen() && !team.planPullRequest.isEmpty() &&
           fact.error.isEmpty() && fact.originId && !fact.originId->isEmpty() &&
           fact.originRepository == taskScope(team, plan).repository &&
           fact.fromFork != std::optional(true) && fact.repositoryId == *fact.originId &&
           fact.headBranch == team.planBranch() && fact.baseBranch == team.integrationBranch;
}

bool TeamCoordinator::applyPlanFact(Team& team, const PullRequestFact& fact,
                                    QList<Update>& updates) {
    // A new head ends the review of the old one whatever Spec-driven Planning says of it.
    if (fact.state == QStringLiteral("open") && isCommitId(fact.headCommit) &&
        isOpenPlanPullRequest(team, fact))
        planHeadMoved(team, fact.headCommit, updates);
    if (!team.planSdd.isEmpty() && !applySddPlanFact(team, fact, updates))
        return false;
    // `fact` is the answer for the plan's pull request URL.
    if (!team.planningPullRequestOpen() || team.planPullRequest.isEmpty() || !fact.error.isEmpty())
        return false;
    // Git did not answer, or the team changed repository meanwhile; the next check asks again.
    const auto& origin = fact.originId;
    const Task plan{.id = QStringLiteral("plan"), .branch = team.planBranch()};
    if (!origin || fact.originRepository != taskScope(team, plan).repository)
        return false;
    // A plan is never a fork's, whatever its branch is called.
    if (fact.fromFork == std::optional(true) || origin->isEmpty() || fact.repositoryId != *origin) {
        updates.append({.kind = QStringLiteral("planning_pull_request"),
                        .text = QStringLiteral("%1 is not from a branch of this team's repository, "
                                               "so it is not the plan.")
                                    .arg(team.planPullRequest),
                        .actionable = true,
                        .actor = QStringLiteral("daemon")});
        team.planPullRequest.clear();
        return false;
    }
    // Only the plan branch's pull request into the integration branch is the plan.
    if (fact.headBranch != team.planBranch() || fact.baseBranch != team.integrationBranch) {
        updates.append(
            {.kind = QStringLiteral("planning_pull_request"),
             .text =
                 say(team.language, QT_TRANSLATE_NOOP("Team", "%1 is not from %2 into %3, so it "
                                                              "is not the plan."))
                     .arg(team.planPullRequest, team.planBranch(), team.integrationBranch),
             .actor = QStringLiteral("daemon")});
        team.planPullRequest.clear();
        return false;
    }
    if (fact.state == QStringLiteral("closed")) {
        updates.append(
            {.kind = QStringLiteral("planning_pull_request"),
             .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 was closed without merging. "
                                                                  "Planning stays open."))
                         .arg(team.planPullRequest),
             .actor = QStringLiteral("daemon")});
        team.planPullRequest.clear();
        return false;
    }
    if (fact.state != QStringLiteral("merged"))
        return false;
    if (!fact.fromFork || !isCommitId(fact.mergeCommit) || !isCommitId(fact.headCommit)) {
        notePlanProblem(team,
                        QStringLiteral("%1 is merged, but GitHub did not say which commit or from "
                                       "which repository, so planning stays open. It is asked "
                                       "again at each check; the user can end planning by hand.")
                            .arg(team.planPullRequest),
                        true, updates);
        return false;
    }
    team.planning = false;
    team.planHead = fact.headCommit;
    team.planMergeCommit = fact.mergeCommit;
    if (!team.planSdd.isEmpty()) {
        for (auto field = fact.sddMerge.constBegin(); field != fact.sddMerge.constEnd(); ++field)
            team.planSdd.insert(field.key(), field.value());
        team.planSdd.insert("state", "approved");
        team.planSdd.remove("merge_problem");
        if (planning::sddVersion(team.planSdd) == 2) {
            team.planSdd.insert(
                "handoff_request",
                QJsonObject{
                    {"number", team.planNumber},
                    {"expected_revision", team.planSdd.value("revision")},
                    {"merge_commit", team.planMergeCommit},
                    {"repository_id", team.planSdd.value("repository_id")},
                    {"integration_branch", team.integrationBranch},
                    {planning::sddVersionKey, 2},
                    {"state", team.leaderWritesRequirements ? "pending" : "owner_required"}});
        }
    }
    updates.append(
        {.kind = QStringLiteral("planning_ended"),
         .text = say(team.language, QT_TRANSLATE_NOOP("Team", "The plan merged into %1 (%2). The "
                                                              "leader splits it into tasks."))
                     .arg(team.integrationBranch, team.planPullRequest),
         .data = {{QStringLiteral("pull_request"), team.planPullRequest},
                  {QStringLiteral("merge_commit"), team.planMergeCommit}},
         .actor = QStringLiteral("daemon")});
    return true;
}

void TeamCoordinator::planMerged(const qint64 teamId) {
    const Team* team = this->team(teamId);
    if (!team)
        return;
    if (team->planSdd.value("handoff_request").toObject().value("state") == "pending")
        emit approvedSddHandoffReady(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader)
        return;
    // The leader's next turn runs in its copy of the integration branch again, which now has
    // the plan.
    emit leaderIntegrationChanged(leader->sessionId);
    if (planning::sddVersion(team->planSdd) == 2) {
        return;
    } else if (team->leaderStarted && !team->planSdd.isEmpty()) {
        wake(*team, {.teamId = teamId,
                     .teamName = team->name,
                     .toSession = leader->sessionId,
                     .kind = QStringLiteral("team"),
                     .body = QStringLiteral("Spec-driven Planning merged. The verified "
                                            "snapshot for %1 is recorded at %2. Use "
                                            "team_planning_sdd_handoff when empowered to write "
                                            "requirements; otherwise wait for owner confirmation.")
                                 .arg(team->planSdd.value("change_id").toString(),
                                      team->planMergeCommit)});
    } else if (team->leaderStarted)
        wake(*team,
             {.teamId = teamId,
              .teamName = team->name,
              .toSession = leader->sessionId,
              .kind = QStringLiteral("team"),
              .body = QStringLiteral(
                          "The plan's pull request %1 merged into %2 as %3, and your checkout "
                          "now has it. Read what it added (git show --stat %3), then split the "
                          "work into tasks: one per deliverable, with its steps, criteria and "
                          "lane (team_task_create), each citing %1 and the plan files it "
                          "implements, and assign them (team_task_assign).")
                          .arg(team->planPullRequest, team->integrationBranch,
                               team->planMergeCommit.left(12))});
    scheduleOutbox();
}

} // namespace faifocode::daemon::teams
