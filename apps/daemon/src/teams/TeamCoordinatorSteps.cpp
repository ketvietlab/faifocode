// ADR 2026-12-09: the steps of a task. A follow-up or a check is a step of the task it
// belongs to, and a To do task that never started can be folded into the task it follows.
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <QSet>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

TeamError refusal(const QString& code, const QString& message) { return {code, message}; }

TeamError notFound() {
    return refusal(QStringLiteral("team_not_found"), QStringLiteral("The team no longer exists."));
}

TeamError taskNotFound(const QString& id) {
    return refusal(QStringLiteral("task_not_found"),
                   QStringLiteral("There is no task %1.").arg(id));
}

bool leaderOrUser(const QString& role) {
    return role == role::leader || role == QStringLiteral("user");
}

// The task never started: nobody owns it and git has nothing of it.
bool untouched(const Task& task) {
    return task.state == state::todo && task.owner.isEmpty() && task.worktree.isEmpty() &&
           task.branch.isEmpty() && task.headCommit.isEmpty() && task.pullRequest.isEmpty() &&
           task.round == 0;
}

// `from` waits, directly or through others, for `to`.
bool waitsFor(const Team& team, const QString& from, const QString& to) {
    QStringList open{from};
    QSet<QString> seen;
    while (!open.isEmpty()) {
        const QString next = open.takeLast();
        if (seen.contains(next))
            continue;
        seen.insert(next);
        const Task* task = team.task(next);
        if (!task)
            continue;
        if (task->dependsOn.contains(to))
            return true;
        open.append(task->dependsOn);
    }
    return false;
}

} // namespace

TeamResult TeamCoordinator::addStep(const qint64 teamId, const QString& taskId,
                                    const steps::Draft& draft, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    const QString role = actorRole(*team, actor);
    if (!leaderOrUser(role))
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Only the leader may add a step to a task."))};
    if (role == role::leader && !team->leaderWritesRequirements)
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Only the user may add a step to a task of this "
                                                "team, whose requirements are written "
                                                "elsewhere."))};
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    if (const auto invalid = planningScopeEdit(*team, *task))
        return {.error = invalid};
    if (task->state == state::done)
        return {.error = refusal(QStringLiteral("invalid_transition"),
                                 QStringLiteral("%1 is done already.").arg(taskId))};
    const qsizetype stepsBefore = task->steps.isEmpty() ? 1 : task->steps.size();
    if (auto invalid = steps::check({draft}, task->criteria.size(), stepsBefore))
        return {.error = invalid};
    steps::ensure(*task);
    QList<Criterion> criteria;
    for (const QString& criterion : draft.criteria)
        criteria.append({.text = criterion.trimmed()});
    steps::append(*task, {.title = draft.title.trimmed(), .kind = draft.kind}, criteria);
    const int number = static_cast<int>(task->steps.size());
    addHistory(*task, actor, QStringLiteral("step"),
               say(team->language, QT_TRANSLATE_NOOP("Team", "Step %1 \"%2\" added by %3."))
                   .arg(number)
                   .arg(task->steps.last().title, actorName(*team, actor)),
               {{QStringLiteral("step"), number - 1}, {QStringLiteral("kind"), draft.kind}});
    if (auto failed = commit(
            *team, before, actor,
            {{.kind = QStringLiteral("step"),
              .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 step %2 \"%3\" added."))
                          .arg(task->id)
                          .arg(number)
                          .arg(task->steps.last().title),
              .taskId = task->id}}))
        return {.error = failed};
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::removeStep(const qint64 teamId, const QString& taskId, const int step,
                                       const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    const Team before = *team;
    const QString role = actorRole(*team, actor);
    if (!leaderOrUser(role))
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Only the leader may remove a step from a task."))};
    if (role == role::leader && !team->leaderWritesRequirements)
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Only the user may remove a step from a task of "
                                                "this team, whose requirements are written "
                                                "elsewhere."))};
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    if (const auto invalid = planningScopeEdit(*team, *task))
        return {.error = invalid};
    if (task->state == state::done)
        return {.error = refusal(QStringLiteral("invalid_transition"),
                                 QStringLiteral("%1 is done already.").arg(taskId))};
    if (step < 0 || step >= task->steps.size())
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("%1 has no step %2.").arg(taskId).arg(step + 1))};
    if (task->steps.size() == 1)
        return {.error = refusal(
                    QStringLiteral("invalid_payload"),
                    QStringLiteral("%1 has one step; change its criteria instead.").arg(taskId))};
    const Step removed = task->steps.at(step);
    QStringList criteria;
    for (const Criterion& criterion : task->criteria)
        if (criterion.step == step)
            criteria.append(criterion.text);
    steps::remove(*task, step);
    QJsonObject details{{QStringLiteral("step"), step},
                        {QStringLiteral("kind"), removed.kind},
                        {QStringLiteral("criteria"), QJsonArray::fromStringList(criteria)}};
    if (!removed.origin.isEmpty())
        details.insert(QStringLiteral("folded"), removed.origin);
    addHistory(*task, actor, QStringLiteral("step"),
               say(team->language, QT_TRANSLATE_NOOP("Team", "Step %1 \"%2\" removed by %3."))
                   .arg(step + 1)
                   .arg(removed.title, actorName(*team, actor)),
               details);
    if (auto failed = commit(
            *team, before, actor,
            {{.kind = QStringLiteral("step"),
              .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 step %2 \"%3\" removed."))
                          .arg(task->id)
                          .arg(step + 1)
                          .arg(removed.title),
              .taskId = task->id}}))
        return {.error = failed};
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::foldTask(const qint64 teamId, const QString& taskId,
                                     const QString& intoId, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    const Team before = *team;
    const QString role = actorRole(*team, actor);
    if (!leaderOrUser(role))
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Only the leader may fold a task into another."))};
    const Task* source = std::as_const(*team).task(taskId);
    if (!source)
        return {.error = taskNotFound(taskId)};
    const Task* target = std::as_const(*team).task(intoId);
    if (!target)
        return {.error = taskNotFound(intoId)};
    if (const auto invalid = planningScopeEdit(*team, *source))
        return {.error = invalid};
    if (const auto invalid = planningScopeEdit(*team, *target))
        return {.error = invalid};
    if (source->id == target->id)
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("A task cannot be folded into itself."))};
    if (!untouched(*source))
        return {.error = refusal(
                    QStringLiteral("invalid_transition"),
                    QStringLiteral("Only a To do task that was never assigned can be folded; %1 "
                                   "keeps its own branch and review.")
                        .arg(taskId))};
    if (target->state == state::done || target->state == state::ready)
        return {.error = refusal(QStringLiteral("invalid_transition"),
                                 QStringLiteral("%1 is %2; fold into a task still being worked.")
                                     .arg(intoId, target->state))};
    if (std::any_of(team->decisions.cbegin(), team->decisions.cend(), [&](const Decision& d) {
            return d.taskId == taskId && d.state == QStringLiteral("open");
        }))
        return {.error = refusal(QStringLiteral("invalid_transition"),
                                 QStringLiteral("A decision about %1 is still open.").arg(taskId))};
    const auto targetScope = taskScope(*team, *target);
    const auto sourceScope = taskScope(*team, *source);
    if (targetScope.repository != sourceScope.repository ||
        targetScope.integrationBranch != sourceScope.integrationBranch)
        return {
            .error = refusal(
                QStringLiteral("invalid_payload"),
                QStringLiteral("%1 and %2 work in different repositories.").arg(taskId, intoId))};
    // The target takes over what the folded task waited for, without waiting for itself.
    QStringList dependencies = target->dependsOn;
    for (const QString& dependency : source->dependsOn)
        if (dependency != intoId && !dependencies.contains(dependency))
            dependencies.append(dependency);
    dependencies.removeAll(taskId);
    for (const QString& dependency : dependencies)
        if (dependency == intoId || waitsFor(*team, dependency, intoId))
            return {.error = refusal(
                        QStringLiteral("dependency_cycle"),
                        QStringLiteral("%1 waits for %2, which waits for %3; folding would make "
                                       "%3 wait for itself.")
                            .arg(taskId, dependency, intoId))};
    const qsizetype targetSteps = target->steps.isEmpty() ? 1 : target->steps.size();
    if (targetSteps + 1 > maximumSteps)
        return {.error = refusal(
                    QStringLiteral("invalid_payload"),
                    QStringLiteral("%1 has %2 steps already.").arg(intoId).arg(maximumSteps))};
    if (target->criteria.size() + source->criteria.size() > maximumCriteria)
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("%1 would have more than %2 criteria.")
                                     .arg(intoId)
                                     .arg(maximumCriteria))};

    const Task folded = *source;
    team->tasks.removeIf([&](const Task& task) { return task.id == taskId; });
    for (Task& other : team->tasks)
        if (other.id != intoId && other.dependsOn.contains(taskId)) {
            other.dependsOn.removeAll(taskId);
            if (!other.dependsOn.contains(intoId))
                other.dependsOn.append(intoId);
        }
    Task* into = team->task(intoId);
    into->dependsOn = dependencies;
    if (!folded.sddFollowUp.isEmpty() || !folded.foldedSddFollowUps.isEmpty()) {
        into->repository = targetScope.repository;
        into->integrationBranch = targetScope.integrationBranch;
    }
    if (!folded.sddFollowUp.isEmpty()) {
        auto provenance = folded.sddFollowUp;
        provenance.insert("folded_task", folded.id);
        into->foldedSddFollowUps.append(provenance);
    }
    for (const auto& provenance : folded.foldedSddFollowUps)
        into->foldedSddFollowUps.append(provenance);
    steps::ensure(*into);
    QList<Criterion> criteria = folded.criteria;
    steps::append(*into, {.title = folded.title, .origin = folded.id}, criteria);
    const int number = static_cast<int>(into->steps.size());
    addHistory(
        *into, actor, QStringLiteral("step"),
        say(team->language, QT_TRANSLATE_NOOP("Team", "%1 \"%2\" folded in as step %3 by %4."))
            .arg(folded.id, folded.title)
            .arg(number)
            .arg(actorName(*team, actor)),
        {{QStringLiteral("step"), number - 1},
         {QStringLiteral("folded"), folded.id},
         {QStringLiteral("description"), folded.description.left(maximumHistoryText)}});
    if (auto failed =
            commit(*team, before, actor,
                   {{.kind = QStringLiteral("task_folded"),
                     .text = say(team->language,
                                 QT_TRANSLATE_NOOP("Team", "%1 folded into %2 as step %3."))
                                 .arg(folded.id, intoId)
                                 .arg(number),
                     .taskId = intoId}}))
        return {.error = failed};
    return {.teamId = teamId};
}

} // namespace faifocode::daemon::teams
