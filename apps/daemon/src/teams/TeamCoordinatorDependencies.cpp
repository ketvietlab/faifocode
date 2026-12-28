#include "teams/TeamCoordinator.h"

#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {

bool TeamCoordinator::enqueueDependencyResumes(Team& team, const Team& before,
                                               QList<Update>& updates) {
    if (std::none_of(updates.cbegin(), updates.cend(), [](const Update& update) {
            return update.kind == "dependencies_changed" ||
                   (update.kind == "state" && update.data.value("to") == state::done);
        }))
        return false;

    bool queued = false;
    for (const Task& task : std::as_const(team.tasks)) {
        const auto* previous = before.task(task.id);
        if (!previous || before.dependenciesDone(*previous) || !team.dependenciesDone(task))
            continue;
        if (team.assignableTodo(task)) {
            updates.append({.kind = "assignment_ready",
                            .text = QStringLiteral("%1 can be assigned now that its dependencies "
                                                   "are complete.")
                                        .arg(task.id),
                            .taskId = task.id,
                            .actionable = true,
                            .actor = "daemon"});
            continue;
        }
        if (task.state != state::blocked || task.owner.isEmpty() || task.worktree.isEmpty() ||
            !task.reviewBlock.isEmpty() || !task.externalWaitQuestion.isEmpty() ||
            team.planningHolds(task) || team.planningRequiresRelease(task))
            continue;

        const auto pending = [this, &task](const QJsonValue& value) {
            const auto message = value.toObject();
            return (message.value("kind") == "dependency_resume" ||
                    message.value("kind") == "assignment") &&
                   message.value("task_id") == task.id && message.value("to") == task.owner &&
                   message.value("point_at") == task.worktree &&
                   messageAwaitsDelivery(message.value("id").toString(),
                                         message.value("planning_assignment").toBool());
        };
        if (std::any_of(team.outbox.cbegin(), team.outbox.cend(), pending) ||
            std::any_of(team.held.cbegin(), team.held.cend(), pending))
            continue;

        enqueuePlanningWake(
            team,
            {.teamId = team.id,
             .teamName = team.name,
             .toSession = task.owner,
             .kind = "dependency_resume",
             .taskId = task.id,
             .body = QStringLiteral(
                         "The task's dependencies are now clear. On the existing checkout, "
                         "verify its remaining blockers, then continue from its current step "
                         "once ready. Prior blocker: %1\n\n%2")
                         .arg(task.question.left(500),
                              assignmentText(team, task, QStringLiteral("FaifoCode"), false, {})),
             .id = QUuid::createUuid().toString(QUuid::WithoutBraces),
             .pointAt = task.worktree,
             .planningAssignment = true});
        updates.append(
            {.kind = "dependencies_ready",
             .text = QStringLiteral("%1 can recheck its blockers and continue.").arg(task.id),
             .taskId = task.id,
             .data = {{"session_id", task.owner}},
             .actor = "daemon"});
        queued = true;
    }
    return queued;
}

} // namespace faifocode::daemon::teams
