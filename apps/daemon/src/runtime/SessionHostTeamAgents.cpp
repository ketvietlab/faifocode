// ADR 0114: the team_* tools of the faifocode_agents server. The daemon checks the caller's
// role for every call; a role that may not act is refused with the role that may.
#include "runtime/SessionHost.h"

#include "agents/AgentInstructions.h"
#include "teams/TeamAgentTasks.h"
#include "teams/TeamWorkplaces.h"

namespace faifocode::daemon {
namespace {

QJsonObject refusal(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QJsonObject onlyFor(const QString& role, const QString& tool) {
    return refusal(QStringLiteral("role_forbidden"),
                   QStringLiteral("%1 is for the team's %2.").arg(tool, role));
}

QStringList strings(const QJsonValue& value) {
    QStringList result;
    for (const auto& item : value.toArray())
        result.append(item.toString());
    return result;
}

} // namespace

QJsonObject SessionHost::teamMembership(const QString& sessionId) const {
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (!team)
        return {};
    const teams::Member* member = team->member(sessionId);
    QJsonObject json{{QStringLiteral("team_id"), QString::number(team->id)},
                     {QStringLiteral("name"), team->name},
                     {QStringLiteral("role"), member->role},
                     {QStringLiteral("planning_document_mode"), team->planningDocument},
                     {QStringLiteral("planning_by_pull_request"), team->planningByPullRequest}};
    if (team->planningPullRequestOpen() && !team->planSdd.isEmpty())
        json.insert("spec_driven_planning", true);
    if (!team->planning && teams::planning::sddVersion(team->planSdd) > 0 &&
        team->planSdd.value("state") == "approved")
        json.insert("spec_driven_handoff", true);
    if (member->role == teams::role::developer)
        json.insert(QStringLiteral("lane"), member->lane);
    for (const QString& role : {teams::role::leader, teams::role::reviewer})
        if (const QString number = teamRoleNumber(sessionId, role); !number.isEmpty())
            json.insert(role + QStringLiteral("_number"), number);
    // T-23: every reviewer, by number and name, so a member can address either.
    QJsonArray reviewers;
    for (const teams::Member& entry : team->members)
        if (entry.role == teams::role::reviewer)
            reviewers.append(QJsonObject{{QStringLiteral("number"), memberNumber(entry.sessionId)},
                                         {QStringLiteral("name"), entry.name}});
    json.insert(QStringLiteral("reviewers"), reviewers);
    return json;
}

QString SessionHost::memberNumber(const QString& sessionId) const {
    const auto it = sessions_.constFind(sessionId);
    return it == sessions_.cend()
               ? QString{}
               : journal_->conversationNumber(it->stored.id, it->stored.generation);
}

QString SessionHost::teamRoleNumber(const QString& sessionId, const QString& role) const {
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (!team)
        return {};
    // T-23: "reviewer" is the reviewer of the caller's work; empty when that is not one.
    if (role == teams::role::reviewer) {
        const QString reviewer = teams::TeamCoordinator::reviewerFor(*team, sessionId);
        return reviewer.isEmpty() ? QString{} : memberNumber(reviewer);
    }
    const teams::Member* member = team->memberWithRole(role);
    return member ? memberNumber(member->sessionId) : QString{};
}

agent_messaging::TeamRoleContext SessionHost::teamContextFor(const QString& sessionId) const {
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (!team)
        return {};
    const teams::Member* member = team->member(sessionId);
    return {.team = team->name,
            .goal = team->goal,
            .role = member->role,
            .lane = member->lane,
            .mergePolicy = team->mergePolicy,
            .integrationBranch = team->integrationBranch.isEmpty() ? QStringLiteral("HEAD")
                                                                   : team->integrationBranch,
            .leaderWritesRequirements = team->leaderWritesRequirements,
            .planning = team->planning,
            .planBranch = team->planningPullRequestOpen() ? team->planBranch() : QString{},
            .planInGit = team->planningDocument,
            .language = team->language};
}

QString SessionHost::teamMemberByNumber(const teams::Team& team, const QString& number) const {
    const QString wanted = agent_messaging::bareNumber(number);
    for (const teams::Member& member : team.members) {
        const auto it = sessions_.constFind(member.sessionId);
        if (it != sessions_.cend() &&
            journal_->conversationNumber(it->stored.id, it->stored.generation) == wanted)
            return member.sessionId;
    }
    return {};
}

// The tools that reach git, as teamOperation below reads them: a developer hands its task to
// review, the leader assigns a task or hands it over.
void SessionHost::prepareTeamOperation(const QString& sessionId, const QString& operation,
                                       const QJsonObject& payload, std::function<void()> then) {
    if (operation == QStringLiteral("team_task_route_verify")) {
        prepareTeamRouting(sessionId, payload, std::move(then));
        return;
    }
    if (operation == QStringLiteral("team_task_cleanup")) {
        prepareTeamCleanup(sessionId, payload, std::move(then));
        return;
    }
    using Kind = teams::TeamCoordinator::TaskRequest::Kind;
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const QString role = team ? team->member(sessionId)->role : QString{};
    std::optional<Kind> kind;
    if (operation == QStringLiteral("team_task_update") && role == teams::role::developer)
        kind = Kind::Move;
    else if (operation == QStringLiteral("team_task_assign") && role == teams::role::leader)
        kind = Kind::Assign;
    else if (operation == QStringLiteral("team_task_handover") && role == teams::role::leader)
        kind = Kind::Handover;
    if (!kind) {
        then();
        return;
    }
    teams_->prepare({.kind = *kind,
                     .teamId = team->id,
                     .taskId = payload.value(QStringLiteral("task_id")).toString(),
                     .actor = sessionId,
                     .owner = *kind == Kind::Move
                                  ? QString{}
                                  : teamMemberByNumber(
                                        *team, payload.value(QStringLiteral("owner")).toString()),
                     .reason = payload.value(QStringLiteral("reason")).toString(),
                     .to = payload.value(QStringLiteral("state")).toString()},
                    std::move(then));
}

// The removals run off the event loop; the broker reads the answer inside `then`.
void SessionHost::prepareTeamCleanup(const QString& sessionId, const QJsonObject& payload,
                                     std::function<void()> then) {
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (!team || team->member(sessionId)->role != teams::role::leader) {
        then();
        return;
    }
    QStringList tasks;
    for (const QJsonValue& id : payload.value(QStringLiteral("task_ids")).toArray())
        tasks.append(id.toString());
    teams_->cleanupMerged(
        team->id, tasks, payload.value(QStringLiteral("all_merged")).toBool(), sessionId,
        [guard = QPointer<SessionHost>(this),
         then = std::move(then)](const std::optional<teams::TeamError>& error, QJsonObject answer) {
            if (!guard)
                return;
            answer.insert(QStringLiteral("ok"), true);
            guard->cleanupReply_ = error ? refusal(error->code, error->message) : answer;
            then();
            // A caller that left meanwhile must not leave its answer to the next one.
            if (guard)
                guard->cleanupReply_ = {};
        });
}

QJsonObject SessionHost::teamOperation(const QString& sessionId, const QString& operation,
                                       const QJsonObject& payload) {
    const teams::Team* team = teams_->teamOf(sessionId);
    if (!team)
        return refusal(QStringLiteral("not_on_team"),
                       QStringLiteral("This conversation is on no team."));
    const qint64 teamId = team->id;
    const QString role = team->member(sessionId)->role;
    const QString taskId = payload.value(QStringLiteral("task_id")).toString();
    // T-69: a turn still ending changes nothing of a team that is being deleted.
    if (teams_->isDeleting(teamId))
        return refusal(QStringLiteral("team_deleting"),
                       QStringLiteral("This team is being deleted."));
    // ADR 2026-12-28: a tool that would change an archived task says so. team_tasks reads it
    // and team_task_cleanup still removes its logs.
    if (operation != QStringLiteral("team_tasks") &&
        operation != QStringLiteral("team_task_cleanup")) {
        QStringList named{taskId};
        for (const QJsonValue& id : payload.value(QStringLiteral("depends_on")).toArray())
            named.append(id.toString());
        if (const auto archived = teams_->archivedRefusal(teamId, named))
            return refusal(archived->code, archived->message);
    }
    if (operation == QStringLiteral("team_task_route_verify") ||
        operation == QStringLiteral("team_task_route_decide"))
        return teamRoutingOperation(sessionId, operation, payload);
    if (operation == QStringLiteral("team_task_cleanup")) {
        if (role != teams::role::leader)
            return onlyFor(teams::role::leader, operation);
        const QJsonObject reply = std::exchange(cleanupReply_, {});
        return reply.isEmpty() ? refusal(QStringLiteral("cleanup_unavailable"),
                                         QStringLiteral("Use the deferred agent tool transport."))
                               : reply;
    }
    const auto answer = [&](const teams::TeamResult& result, const QString& id) {
        if (!result.ok())
            return refusal(result.error->code, result.error->message);
        const teams::Team* current = teams_->team(teamId);
        const teams::Task* task = current && !id.isEmpty() ? current->task(id) : nullptr;
        return task ? QJsonObject{{QStringLiteral("ok"), true},
                                  {QStringLiteral("task"), teams::toJson(*task, false)}}
                    : QJsonObject{{QStringLiteral("ok"), true}};
    };
    if (operation == QStringLiteral("team_status") &&
        payload.contains(QStringLiteral("updates_before"))) {
        // The digest is the leader's, and so is the way back to what it summed up.
        if (role != teams::role::leader)
            return onlyFor(teams::role::leader, QStringLiteral("updates_before"));
        return teams_->agentUpdates(*team,
                                    payload.value(QStringLiteral("updates_before")).toInteger(),
                                    payload.value(QStringLiteral("limit")).toInt(15));
    }
    if (operation == QStringLiteral("team_status"))
        return teams_->agentStatus(*team, payload.value(QStringLiteral("offset")).toInteger(),
                                   payload.value(QStringLiteral("limit")).toInt(15));
    if (operation == QStringLiteral("team_get")) {
        QJsonObject json = teams_->teamJson(*team);
        // Members read the team, not its bookkeeping.
        json.remove(QStringLiteral("tasks"));
        json.remove(QStringLiteral("decisions"));
        json.remove(QStringLiteral("contexts"));
        json.remove(QStringLiteral("leader_waiting"));
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("team"), json},
                {QStringLiteral("you"), teamMembership(sessionId)}};
    }
    if (operation == QStringLiteral("team_tasks")) {
        // T-36: compact rows for the list; one task with a page of its history; one entry
        // uncut. The desktop and paired devices read tasks through other commands.
        if (taskId.isEmpty()) {
            const auto members = [&](const QString& session) {
                const teams::Member* member = team->member(session);
                return teams::AgentMember{.number = memberNumber(session),
                                          .name = member ? member->name : QString{}};
            };
            const teams::AgentTaskFilter filter{
                .open = payload.value(QStringLiteral("open")).toBool(),
                .mine = payload.value(QStringLiteral("mine")).toBool() ? sessionId : QString{}};
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("tasks"), teams::agentTaskRows(*team, filter, members)}};
        }
        const teams::Task* task = team->task(taskId);
        // ADR 2026-12-28: an archived task reads from its round, read only.
        const auto archived = task ? std::nullopt : teams_->archivedTask(teamId, taskId);
        if (archived)
            task = &archived->first;
        if (!task)
            return refusal(QStringLiteral("task_not_found"),
                           QStringLiteral("There is no task %1.").arg(taskId));
        const auto shown = [&archived](QJsonObject json) {
            if (archived) {
                json.insert(QStringLiteral("archived_round"), archived->second);
                json.insert(QStringLiteral("read_only"), true);
            }
            return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("task"), json}};
        };
        if (payload.contains(QStringLiteral("entry"))) {
            const qsizetype entry = payload.value(QStringLiteral("entry")).toInteger(-1);
            if (entry < 0 || entry >= task->history.size())
                return refusal(QStringLiteral("entry_not_found"),
                               QStringLiteral("%1 has history entries 0 to %2.")
                                   .arg(taskId)
                                   .arg(task->history.size() - 1));
            return shown(teams::agentTaskEntry(*task, entry,
                                               teams_->wholeHistoryText(teamId, taskId, entry)));
        }
        return shown(teams::agentTaskPage(
            *task, payload.value(QStringLiteral("history_start")).toInteger(-1),
            payload.value(QStringLiteral("history_limit")).toInt(teams::agentHistoryPage),
            teams_->wholeHistoryEntries(teamId, taskId)));
    }
    if (operation == QStringLiteral("team_task_places"))
        return answer(teams_->reportPlaces(teamId, taskId, payload, sessionId), taskId);
    if (operation == QStringLiteral("team_wait")) {
        if (role == teams::role::reviewer)
            return onlyFor(QStringLiteral("the leader and developers"), operation);
        const int minutes = payload.value(QStringLiteral("minutes")).toInt();
        const auto result = teams_->wait(
            teamId, sessionId, minutes, payload.value(QStringLiteral("reason")).toString(), taskId,
            payload.value(QStringLiteral("waiting_on")).isUndefined()
                ? QStringLiteral("external")
                : payload.value(QStringLiteral("waiting_on")).toString());
        if (!result.ok())
            return refusal(result.error->code, result.error->message);
        return {{QStringLiteral("ok"), true}, {QStringLiteral("wakes_in_minutes"), minutes}};
    }
    if (operation == QStringLiteral("team_task_update")) {
        // The leader edits any task of the team: its text, dependencies, notes and pull
        // request, and the branch of a task not started yet (T-93). Moving a task and marking
        // its criteria stay its owner's.
        if (role == teams::role::leader) {
            if (payload.contains(QStringLiteral("state")) ||
                payload.contains(QStringLiteral("met")))
                return refusal(QStringLiteral("role_forbidden"),
                               QStringLiteral("Only the task's owner moves it or marks its "
                                              "criteria."));
            QJsonObject changes;
            for (const QString& key :
                 {QStringLiteral("branch_type"), QStringLiteral("branch_slug"),
                  QStringLiteral("title"), QStringLiteral("description"),
                  QStringLiteral("depends_on"), QStringLiteral("note"),
                  QStringLiteral("pull_request"), QStringLiteral("planning_round_id"),
                  QStringLiteral("planning_revision")})
                if (payload.contains(key))
                    changes.insert(key, payload.value(key));
            if (changes.isEmpty())
                return refusal(QStringLiteral("role_forbidden"),
                               QStringLiteral("Give the leader's change: title, description, "
                                              "depends_on, note, pull_request or the branch."));
            return answer(teams_->updateTask(teamId, taskId, changes, sessionId), taskId);
        }
        if (role != teams::role::developer)
            return onlyFor(QStringLiteral("developers, on their own task"), operation);
        const teams::Task* task = team->task(taskId);
        if (!task)
            return refusal(QStringLiteral("task_not_found"),
                           QStringLiteral("There is no task %1.").arg(taskId));
        if (task->owner != sessionId)
            return refusal(QStringLiteral("not_owner"),
                           QStringLiteral("%1 is not your task.").arg(taskId));
        QJsonObject changes;
        // A branch rename reaches the rules, which keep it for the leader.
        for (const QString& key :
             {QStringLiteral("note"), QStringLiteral("pull_request"), QStringLiteral("met"),
              QStringLiteral("branch_type"), QStringLiteral("branch_slug")})
            if (payload.contains(key))
                changes.insert(key, payload.value(key));
        if (!changes.isEmpty())
            if (const auto result = teams_->updateTask(teamId, taskId, changes, sessionId);
                !result.ok())
                return answer(result, taskId);
        const QString state = payload.value(QStringLiteral("state")).toString();
        if (!state.isEmpty() && state != team->task(taskId)->state) {
            QJsonObject moved =
                answer(teams_->moveTask(teamId, taskId, state, sessionId,
                                        payload.value(QStringLiteral("question")).toString(),
                                        payload.value(QStringLiteral("head_commit")).toString()),
                       taskId);
            // Said, not refused: a handoff does not wait for a list.
            if (moved.value(QStringLiteral("ok")).toBool() && state == teams::state::inReview &&
                teams::workplaces::unconfirmed(*teams_->team(teamId)->task(taskId))
                    .contains(sessionId))
                moved.insert(QStringLiteral("reminder"),
                             QStringLiteral("You have not said where you worked. Call "
                                            "team_task_places with every folder and simulator you "
                                            "made for %1 and confirm true, also when there is "
                                            "none.")
                                 .arg(taskId));
            return moved;
        }
        return answer({.teamId = teamId}, taskId);
    }
    if (role != teams::role::leader)
        return onlyFor(QStringLiteral("leader"), operation);
    if (operation == QStringLiteral("team_leader_handover")) {
        const auto result =
            teams_->writeHandoverNote(sessionId, payload.value(QStringLiteral("note")).toString());
        return answer(result, QString());
    }
    if (operation == QStringLiteral("team_task_create")) {
        QString created;
        const auto result = teams_->createTask(
            teamId,
            {.title = payload.value(QStringLiteral("title")).toString(),
             .description = payload.value(QStringLiteral("description")).toString(),
             .lane = payload.value(QStringLiteral("lane")).toString(),
             .dependsOn = strings(payload.value(QStringLiteral("depends_on"))),
             .criteria = strings(payload.value(QStringLiteral("criteria"))),
             .steps = teams::steps::draftsFromJson(payload.value(QStringLiteral("steps"))),
             .repository = payload.value(QStringLiteral("repository")).toString(),
             .integrationBranch = payload.value(QStringLiteral("integration_branch")).toString(),
             .branchType = payload.value(QStringLiteral("branch_type")).toString(),
             .branchSlug = payload.value(QStringLiteral("branch_slug")).toString(),
             .sddFollowUp = payload.value("sdd_follow_up")},
            sessionId, &created);
        return answer(result, created);
    }
    const auto memberByNumber = [&](const QString& number) {
        return teamMemberByNumber(*team, number);
    };
    if (operation == QStringLiteral("team_task_assign"))
        return answer(
            teams_->assignTask(teamId, taskId,
                               memberByNumber(payload.value(QStringLiteral("owner")).toString()),
                               sessionId),
            taskId);
    if (operation == QStringLiteral("team_task_handover"))
        return answer(
            teams_->handoverTask(teamId, taskId,
                                 memberByNumber(payload.value(QStringLiteral("owner")).toString()),
                                 payload.value(QStringLiteral("reason")).toString(), sessionId),
            taskId);
    if (operation == QStringLiteral("team_task_criteria"))
        return answer(teams_->setCriteria(teamId, taskId,
                                          strings(payload.value(QStringLiteral("criteria"))),
                                          sessionId),
                      taskId);
    if (operation == QStringLiteral("team_task_step_add"))
        return answer(
            teams_->addStep(teamId, taskId, teams::steps::draftFromJson(payload), sessionId),
            taskId);
    if (operation == QStringLiteral("team_task_step_remove")) {
        // The tool counts steps from 1, as team_tasks and the assignment show them.
        const QJsonValue step = payload.value(QStringLiteral("step"));
        return answer(
            teams_->removeStep(teamId, taskId, step.isDouble() ? step.toInt() - 1 : -1, sessionId),
            taskId);
    }
    if (operation == QStringLiteral("team_task_fold"))
        return answer(teams_->foldTask(teamId, taskId,
                                       payload.value(QStringLiteral("into")).toString().trimmed(),
                                       sessionId),
                      payload.value(QStringLiteral("into")).toString().trimmed());
    if (operation == QStringLiteral("team_task_close"))
        return answer(
            teams_->closeTask(teamId, taskId, payload.value(QStringLiteral("evidence")).toString(),
                              payload.value(QStringLiteral("note")).toString(), sessionId),
            taskId);
    if (operation == QStringLiteral("team_review_void"))
        return answer(teams_->voidReview(teamId, taskId,
                                         payload.value(QStringLiteral("reason")).toString(),
                                         sessionId),
                      taskId);
    if (operation == QStringLiteral("team_review_decide"))
        return answer(teams_->acceptReview(
                          teamId, taskId, payload.value(QStringLiteral("evidence")).toString(),
                          payload.value(QStringLiteral("reason")).toString(), sessionId),
                      taskId);
    if (operation == QStringLiteral("team_lane_set")) {
        const QString developer =
            memberByNumber(payload.value(QStringLiteral("developer")).toString());
        if (payload.value(QStringLiteral("reason")).toString().trimmed().isEmpty())
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("Give the reason for the lane change."));
        return answer(teams_->updateMember(
                          teamId, developer, payload.value(QStringLiteral("lane")).toString(),
                          sessionId, payload.value(QStringLiteral("reason")).toString()),
                      {});
    }
    if (operation == QStringLiteral("team_repository_set")) {
        // T-90 (ADR 0123): the leader names why, as for a lane change.
        if (payload.value(QStringLiteral("reason")).toString().trimmed().isEmpty())
            return refusal(QStringLiteral("invalid_payload"),
                           QStringLiteral("Give the reason the repository changes."));
        QJsonObject changes{
            {QStringLiteral("repository"), payload.value(QStringLiteral("repository")).toString()},
            {QStringLiteral("reason"), payload.value(QStringLiteral("reason")).toString()}};
        if (payload.contains(QStringLiteral("integration_branch")))
            changes.insert(QStringLiteral("integration_branch"),
                           payload.value(QStringLiteral("integration_branch")).toString());
        if (payload.value("planning_switch") == true)
            return refusal("team_checkout_blocked",
                           "Use the deferred agent tool transport for a Planning switch.");
        return answer(teams_->update(teamId, changes, sessionId), {});
    }
    if (operation == QStringLiteral("team_member_interrupt"))
        return teamMemberInterrupt(sessionId, payload);
    return teamDecisionOperation(sessionId, operation, payload);
}

// ADR 0114 §3: the leader's decisions. The caller's role was checked by teamOperation.
QJsonObject SessionHost::teamDecisionOperation(const QString& sessionId, const QString& operation,
                                               const QJsonObject& payload) {
    const teams::Team* team = teams_->teamOf(sessionId);
    if (!team)
        return refusal(QStringLiteral("not_on_team"),
                       QStringLiteral("This conversation is on no team."));
    const qint64 teamId = team->id;
    const QString decisionId = payload.value(QStringLiteral("decision_id")).toString();
    const auto decisionJson = [&](const QString& id) -> QJsonObject {
        const teams::Team* current = teams_->team(teamId);
        const teams::Decision* decision = current ? current->decision(id) : nullptr;
        return decision ? QJsonObject{{QStringLiteral("ok"), true},
                                      {QStringLiteral("decision"), teams::toJson(*decision)}}
                        : QJsonObject{{QStringLiteral("ok"), true}};
    };
    if (operation == QStringLiteral("team_decision_raise")) {
        QString raised;
        const auto result = teams_->raiseQuestion(teamId, payload, sessionId, &raised);
        return result.ok() ? decisionJson(raised)
                           : refusal(result.error->code, result.error->message);
    }
    if (operation == QStringLiteral("team_decision_withdraw")) {
        const auto result = teams_->withdrawDecision(
            teamId, decisionId, payload.value(QStringLiteral("reason")).toString(), sessionId);
        return result.ok() ? decisionJson(decisionId)
                           : refusal(result.error->code, result.error->message);
    }
    return refusal(QStringLiteral("unsupported_operation"),
                   QStringLiteral("Unknown team tool %1.").arg(operation));
}

} // namespace faifocode::daemon
