#include "teams/TeamCoordinator.h"

#include <algorithm>

namespace faifocode::daemon::teams {

TeamResult TeamCoordinator::savePlanDocument(qint64 teamId, qint64 /*expectedRevision*/,
                                             const QString& /*markdown*/,
                                             const QString& /*actor*/) {
    const auto* team = this->team(teamId);
    if (!team || !team->planningDocument)
        return {.error = TeamError{"plan_unavailable", "This team has no Markdown plan."}};
    // Plans are merged pull requests now (ADR 2026-12-14): an older team's document stays
    // readable as it was, and nothing writes it.
    return {.error = TeamError{"plan_read_only",
                               "The Markdown plan is read-only. Plans are pull requests now: "
                               "the owner opens planning and the leader commits the plan."}};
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
