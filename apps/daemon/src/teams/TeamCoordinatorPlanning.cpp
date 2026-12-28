#include "teams/TeamCoordinator.h"

#include <QUuid>

#include <utility>

namespace faifocode::daemon::teams {

void TeamCoordinator::enqueuePlanningAssignment(Team& team, const Task& task, const QString& actor,
                                                const bool handover, const QString& reason) {
    enqueuePlanningWake(
        team, {.teamId = team.id,
               .teamName = team.name,
               .toSession = task.owner,
               .fromSession = team.member(actor) ? actor : QString{},
               .kind = QStringLiteral("assignment"),
               .taskId = task.id,
               .body = assignmentText(team, task, actorName(team, actor), handover, reason),
               .id = QUuid::createUuid().toString(QUuid::WithoutBraces),
               .pointAt = task.worktree,
               .planningAssignment = true});
}

TeamResult TeamCoordinator::releasePlanningTask(const qint64 teamId, const QJsonObject& payload,
                                                const QString& actor) {
    auto* team = mutableTeam(teamId);
    if (!team || actorRole(*team, actor) != QStringLiteral("user"))
        return {.error = TeamError{"forbidden",
                                   "Only the authenticated owner releases a Planning task."}};
    if (team->planningDocument)
        return {.error = TeamError{"planning_retired", "Team tasks can be assigned directly."}};
    const auto* merged = team->lastMergedPlan();
    if (!merged || team->planning || merged->id != payload.value("round_id").toString() ||
        merged->revision != payload.value("expected_revision").toInteger(-1))
        return {.error =
                    TeamError{"stale_revision", "Release a task against the latest merged plan."}};
    const auto id = payload.value("task_id").toString();
    const Team before = *team;
    auto* task = team->task(id);
    if (!task || task->state != state::todo || task->hasStarted())
        return {.error = TeamError{"planning_conflict", "Release one unstarted To do task."}};
    if (task->planningRelease == merged->id)
        return {.teamId = teamId};
    task->planningRelease = merged->id;
    task->assignmentHeld = false;
    if (!task->owner.isEmpty())
        enqueuePlanningAssignment(*team, *task, actor);
    if (const auto failed =
            commit(*team, before, actor,
                   {{.kind = "planning_task_released",
                     .text = "The owner released this task for the merged plan.",
                     .taskId = id,
                     .data = {{"round_id", merged->id}, {"revision", merged->revision}}}},
                   true))
        return {.error = failed};
    scheduleOutbox();
    return {.teamId = teamId};
}

std::optional<TeamError> TeamCoordinator::planningScopeEdit(const Team& team, const Task& task,
                                                            const QString& requestedPlan) const {
    if (!team.hasManagedPlanning())
        return std::nullopt;
    if (team.planning)
        return TeamError{"team_planning",
                         "Task scope is fixed during Planning. Propose changes in the plan."};
    const auto* merged = team.lastMergedPlan();
    if (!merged || !task.hasStarted() || task.planningRound == merged->id)
        return std::nullopt;
    const auto impact = merged->impacts.value(task.id).toString();
    if (impact == "apply") {
        if (requestedPlan == merged->id)
            return std::nullopt;
        return TeamError{"planning_impact_required",
                         "The owner approved the scope change. Specify the latest merged round "
                         "and revision when updating the task."};
    }
    if (impact == "keep")
        return TeamError{"planning_impact_required",
                         "The owner kept this task's scope for the merged plan."};
    if (team.canDecideMergedImpact(task, *merged))
        return TeamError{"planning_impact_required",
                         "The owner can record this task's impact in Planning on the team board. "
                         "After approval, update the task with the latest merged plan reference."};
    return TeamError{"planning_impact_required",
                     "The latest merged plan does not authorize changing this task's scope."};
}

TeamResult TeamCoordinator::startPlanning(const qint64 teamId, const QJsonObject& input,
                                          const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = TeamError{QStringLiteral("team_not_found"),
                                   QStringLiteral("The team no longer exists.")}};
    if (actorRole(*team, actor) != QStringLiteral("user"))
        return {.error = TeamError{QStringLiteral("forbidden"),
                                   QStringLiteral("Only the user starts a Planning round.")}};
    if (team->planningDocument)
        return {.error =
                    TeamError{"planning_retired", "Open the team's Markdown plan on the board."}};
    if (input.contains(planning::workflowKey) || input.contains(planning::sddVersionKey))
        return {.error = TeamError{"planning_mode_unsupported",
                                   "Choose the workflow when opening PR Planning."}};
    const auto expected = input.value(QStringLiteral("expected_team_revision")).toInteger(-1);
    const auto requestId = input.value(QStringLiteral("request_id")).toString();
    if (expected < 0 || requestId.isEmpty() || requestId.size() > 128 ||
        requestId.trimmed() != requestId)
        return {.error = TeamError{QStringLiteral("invalid_payload"),
                                   QStringLiteral("Supply the team revision and a request ID.")}};
    for (const auto& round : std::as_const(team->planningRounds)) {
        if (round.startRequestId != requestId)
            continue;
        if (round.startTeamRevision != expected)
            return {.error = TeamError{QStringLiteral("planning_conflict"),
                                       QStringLiteral("The request ID was already used.")}};
        return {.teamId = teamId};
    }
    if (expected != team->revision)
        return {.error = TeamError{QStringLiteral("stale_revision"),
                                   QStringLiteral("The team changed. Refresh to start Planning.")}};
    if (team->activePlanningRound() || !team->unreadablePlanningRounds.isUndefined())
        return {.error = TeamError{QStringLiteral("planning_conflict"),
                                   QStringLiteral("The team already has a Planning round.")}};
    if (team->repository.isEmpty() || team->integrationBranch.isEmpty())
        return {.error = TeamError{
                    QStringLiteral("planning_conflict"),
                    QStringLiteral("Planning requires a repository and an integration branch.")}};
    const Team before = *team;
    auto round = planning::create(team->planningRounds.size() + 1, team->integrationBranch);
    round.repository = team->repository;
    for (const Task& task : team->tasks) {
        if (task.state == state::done)
            continue;
        const auto owner =
            task.owner.isEmpty() ? std::nullopt : host_->teamConversation(task.owner);
        if (task.hasStarted() ||
            (owner && !owner->idle && !task.worktree.isEmpty() && owner->worktree == task.worktree))
            round.continuingTasks.append(task.id);
    }
    round.startRequestId = requestId;
    round.startTeamRevision = expected;
    team->planningRounds.append(round);
    team->planning = true;
    if (const auto failed =
            commit(*team, before, actor,
                   {{.kind = QStringLiteral("planning_started"),
                     .text = QStringLiteral("Planning round %1 started.").arg(round.number),
                     .data = {{QStringLiteral("round_id"), round.id}}}},
                   true))
        return {.error = failed};
    if (const Member* leader = team->memberWithRole(role::leader))
        emit leaderIntegrationChanged(leader->sessionId);
    return {.teamId = teamId};
}

std::optional<TeamError> TeamCoordinator::recordPlanningCheckout(const qint64 teamId,
                                                                 const QString& roundId,
                                                                 const QString& worktree,
                                                                 const QString& base,
                                                                 const QString& repositoryId) {
    Team* team = mutableTeam(teamId);
    const auto* round = team ? team->activePlanningRound() : nullptr;
    if (!round || round->id != roundId)
        return TeamError{QStringLiteral("stale_revision"),
                         QStringLiteral("The Planning round changed while Git was preparing it.")};
    if (round->worktree == worktree && round->baseCommit == base &&
        round->repositoryId == repositoryId)
        return std::nullopt;
    const bool lateOrigin = !round->worktree.isEmpty() && round->worktree == worktree &&
                            round->baseCommit == base && round->repositoryId.isEmpty() &&
                            !repositoryId.isEmpty();
    if ((!round->worktree.isEmpty() && !lateOrigin) || worktree.isEmpty() || base.isEmpty())
        return TeamError{
            QStringLiteral("planning_conflict"),
            QStringLiteral("The Planning checkout no longer matches its registration.")};
    const Team before = *team;
    auto& stored = team->planningRounds.last();
    stored.worktree = worktree;
    stored.baseCommit = base;
    stored.repositoryId = repositoryId;
    return commit(*team, before, QStringLiteral("daemon"), {});
}

std::optional<TeamError>
TeamCoordinator::recordPlanningWrite(const qint64 teamId, const QString& actor,
                                     const QString& roundId, const qint64 revision,
                                     const QString& head, QJsonObject receipt) {
    Team* team = mutableTeam(teamId);
    if (!team || actorRole(*team, actor) != role::leader)
        return TeamError{QStringLiteral("forbidden"), QStringLiteral("The leader changed.")};
    const auto* active = team->activePlanningRound();
    if (!active || active->id != roundId || active->revision != revision)
        return TeamError{QStringLiteral("stale_revision"),
                         QStringLiteral("The Planning round or revision changed.")};
    if (head.isEmpty() || active->state == planning::State::merging)
        return TeamError{QStringLiteral("planning_conflict"),
                         QStringLiteral("The Planning artifact cannot be recorded now.")};
    const Team before = *team;
    auto& round = team->planningRounds.last();
    QList<Update> updates;
    if (round.commit != head) {
        planning::invalidateReview(round);
        round.commit = head;
        round.author = actor;
        ++round.revision;
        round.state = planning::State::draft;
        updates.append(
            {.kind = QStringLiteral("planning_draft"),
             .text = QStringLiteral("Planning revision %1 drafted.").arg(round.revision),
             .data = {{QStringLiteral("round_id"), roundId}, {QStringLiteral("commit"), head}}});
    }
    receipt.insert(QStringLiteral("commit"), head);
    receipt.insert(QStringLiteral("revision"), round.revision);
    round.writeReceipts.append(receipt);
    constexpr qsizetype maximumReceipts = 64;
    while (round.writeReceipts.size() > maximumReceipts)
        round.writeReceipts.removeFirst();
    return commit(*team, before, actor, updates, true);
}

// Planning is the user's: the leader proposes the plan in its conversation, and the user
// decides when it is agreed. Only the user turns it on or off.
std::optional<TeamError> TeamCoordinator::changePlanning(Team& team, const QJsonObject& changes,
                                                         const QString& actor,
                                                         QList<Update>& updates) const {
    const auto workflow = changes.value(planning::workflowKey);
    const auto cancel = changes.value("planning_cancel");
    const auto sddVersion = changes.value(planning::sddVersionKey);
    if (!planning::validWorkflow(workflow) || !planning::validSddVersion(workflow, sddVersion) ||
        (!workflow.isUndefined() &&
         (changes.value("planning") != true || team.planning || !team.planningDocument)) ||
        (!cancel.isUndefined() && (cancel != true || changes.value("planning") != false ||
                                   !team.planningPullRequestOpen() || team.planSdd.isEmpty())))
        return TeamError{"invalid_payload", "Choose the workflow when opening PR Planning."};
    if (!changes.contains(QStringLiteral("planning")))
        return std::nullopt;
    const auto value = changes.value(QStringLiteral("planning"));
    if (!value.isBool())
        return TeamError{QStringLiteral("invalid_payload"),
                         QStringLiteral("Planning must be a boolean.")};
    if (actorRole(team, actor) != QStringLiteral("user"))
        return TeamError{QStringLiteral("forbidden"),
                         QStringLiteral("Only the user starts or ends planning.")};
    if (!planning::canStartSddVersion(sddVersion))
        return TeamError{"sdd_version_unavailable", "This daemon cannot open a V2 Planning round."};
    const bool planning = value.toBool();
    if (planning == team.planning)
        return std::nullopt;
    if (team.planningDocument) {
        if (auto error = changePullRequestPlanning(team, planning, cancel.toBool(), updates))
            return error;
        if (planning) {
            if (!workflow.isUndefined())
                team.planningWorkflowPreference = workflow.toString();
            if (workflow == teams::planning::specDrivenWorkflow)
                team.planSdd = teams::planning::newSpecDrivenRound(sddVersion);
        } else if (!team.planSdd.isEmpty()) {
            if (!cancel.toBool() && team.planSdd.value("state") == "checked") {
                team.planSdd.insert("manual_end_source",
                                    QJsonObject{{"integration_branch", team.integrationBranch},
                                                {"branch", team.planBranch()},
                                                {"pull_request", team.planPullRequest}});
            }
            team.planSdd.insert("state", cancel.toBool() ? "cancelled" : "ended_manually");
        }
        return std::nullopt;
    }
    if (team.hasManagedPlanning())
        return TeamError{QStringLiteral("planning_conflict"),
                         QStringLiteral("Use the Planning commands. An active round ends only "
                                        "when the plan pull request merge is verified.")};
    team.planning = planning;
    updates.append(
        {.kind = planning ? QStringLiteral("planning_started") : QStringLiteral("planning_ended"),
         .text = planning
                     ? say(team.language, QT_TRANSLATE_NOOP("Team", "Planning with the leader."))
                     : say(team.language, QT_TRANSLATE_NOOP("Team", "Planning ended."))});
    return std::nullopt;
}

// An owner can end Planning by hand or abandon a Spec-driven draft.
void TeamCoordinator::planningEnded(const qint64 teamId) {
    const Team* team = this->team(teamId);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader || !team->leaderStarted || team->planSdd.value("state") == "cancelled")
        return;
    const auto manualPr = team->planningByPullRequest && team->planNumber > 0;
    wake(*team,
         {.teamId = teamId,
          .teamName = team->name,
          .toSession = leader->sessionId,
          .kind = QStringLiteral("team"),
          .body = (manualPr ? QStringLiteral("The Planning draft remains unapproved. "
                                             "Automatic handoff for this draft is closed. ")
                            : QString{}) +
                  QStringLiteral(
                      "The user ended planning. Create the tasks you agreed on, one per "
                      "deliverable with its steps, criteria and lane (team_task_create), then "
                      "assign them (team_task_assign).")});
}

} // namespace faifocode::daemon::teams
