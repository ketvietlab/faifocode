#include "teams/TeamCoordinator.h"

#include "runtime/TeamGit.h"

#include <algorithm>
#include <limits>

namespace faifocode::daemon::teams {

TeamResult TeamCoordinator::savePlanDocument(qint64 teamId, qint64 expectedRevision,
                                             const QString& markdown, const QString& actor) {
    auto* team = mutableTeam(teamId);
    if (!team || !team->planningDocument)
        return {.error = TeamError{"plan_unavailable", "This team has no Markdown plan."}};
    const auto role = actorRole(*team, actor);
    if (role != "user" && role != role::leader)
        return {.error =
                    TeamError{"forbidden", "Only the owner and the leader can edit the plan."}};
    if (expectedRevision < 0)
        return {.error = TeamError{"invalid_payload", "Supply the current plan revision."}};
    if (team->planRevision != expectedRevision)
        return {.error =
                    TeamError{"stale_revision", "The plan changed. Read it before saving again."}};
    if (team->planRevision == std::numeric_limits<qint64>::max())
        return {.error = TeamError{"plan_unavailable", "The plan revision limit was reached."}};
    if (const auto error = team_git::planningMarkdownError(markdown); !error.isEmpty())
        return {.error = TeamError{"invalid_payload", error}};
    if (team->planMarkdown == markdown)
        return {.teamId = teamId};

    const Team before = *team;
    team->planMarkdown = markdown;
    ++team->planRevision;
    // A document edit keeps the team's activity and dispatch state as it was.
    if (const auto failed = commit(*team, before, actor, {}))
        return {.error = failed};
    return {.teamId = teamId};
}

void TeamCoordinator::restoreDocumentPlanning(qint64 teamId) {
    auto* team = mutableTeam(teamId);
    if (!team || !team->planningDocument)
        return;
    const Team before = *team;
    bool changed = !team->planApproved;
    team->planApproved = true;
    for (Decision& decision : team->decisions) {
        if (decision.kind == "first_plan" && decision.state == "open") {
            decision.state = "withdrawn";
            decision.reason = QStringLiteral("The team now uses a shared Markdown plan.");
            changed = true;
        }
    }
    for (Task& task : team->tasks) {
        if (!task.assignmentHeld)
            continue;
        task.assignmentHeld = false;
        changed = true;
        if (task.state != state::todo || task.owner.isEmpty() || task.worktree.isEmpty())
            continue;
        const auto alreadyQueued = [&task](const QJsonValue& value) {
            const auto message = value.toObject();
            return message.value("kind") == "assignment" && message.value("task_id") == task.id &&
                   message.value("to") == task.owner;
        };
        if (!std::any_of(team->held.cbegin(), team->held.cend(), alreadyQueued) &&
            !std::any_of(team->outbox.cbegin(), team->outbox.cend(), alreadyQueued))
            enqueuePlanningAssignment(*team, task, "daemon");
    }
    if (changed && commit(*team, before, "daemon", {}, true))
        qWarning("Unable to restore assignments for a team using a Markdown plan.");
}

} // namespace faifocode::daemon::teams
