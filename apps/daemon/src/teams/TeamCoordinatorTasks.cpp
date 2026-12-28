// ADR 0114 §6: tasks with one owner, states, criteria and an append-only history.
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"
#include "teams/TeamBranchNames.h"

#include <QCryptographicHash>
#include <QDir>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

// T-93 (ADR 0123 §9, review L1): the repository's branches were not listed yet.
QString uncheckedBranchText(const QString& language) {
    return say(language,
               QT_TRANSLATE_NOOP(
                   "Team", " The repository's branches were not listed yet; the name is checked "
                           "against them when the worktree is made."));
}

TeamError refusal(const QString& code, const QString& message) { return {code, message}; }

TeamError notFound() {
    return refusal(QStringLiteral("team_not_found"), QStringLiteral("The team no longer exists."));
}

TeamError taskNotFound(const QString& id) {
    return refusal(QStringLiteral("task_not_found"),
                   QStringLiteral("There is no task %1.").arg(id));
}

TeamError forbidden(const QString& action, const QString& who) {
    return refusal(QStringLiteral("role_forbidden"),
                   QStringLiteral("Only %1 may %2.").arg(who, action));
}

bool leaderOrUser(const QString& role) {
    return role == role::leader || role == QStringLiteral("user");
}

std::optional<TeamError> validText(const QString& text, const QString& what, int maximumBytes) {
    if (text.trimmed().isEmpty())
        return refusal(QStringLiteral("invalid_payload"), QStringLiteral("%1 is empty.").arg(what));
    if (text.toUtf8().size() > maximumBytes)
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("%1 is longer than %2 bytes.").arg(what).arg(maximumBytes));
    return std::nullopt;
}

} // namespace

QString TeamCoordinator::actorRole(const Team& team, const QString& actor) const {
    if (actor == QStringLiteral("user") || actor == QStringLiteral("daemon"))
        return actor;
    const Member* member = team.member(actor);
    return member ? member->role : QString{};
}

QString TeamCoordinator::actorName(const Team& team, const QString& actor) const {
    if (actor == QStringLiteral("user"))
        return QStringLiteral("the user");
    if (actor == QStringLiteral("daemon"))
        return QStringLiteral("FaifoCode");
    const Member* member = team.member(actor);
    return member ? member->name : actor;
}

TeamResult TeamCoordinator::createTask(const qint64 teamId, const TaskDraft& draft,
                                       const QString& actor, QString* taskId) {
    return createTaskWithSddLink(teamId, draft, actor, taskId, {}, {});
}

TeamResult TeamCoordinator::createTaskWithSddLink(const qint64 teamId, const TaskDraft& draft,
                                                  const QString& actor, QString* taskId,
                                                  const QString& deliverable, QJsonObject link,
                                                  std::optional<qsizetype> archiveRound,
                                                  qsizetype handoffHistoryIndex) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    const QString role = actorRole(*team, actor);
    if (!leaderOrUser(role))
        return {.error = forbidden(QStringLiteral("create tasks"), QStringLiteral("the leader"))};
    if (team->planning && team->hasManagedPlanning())
        return {.error = refusal(
                    QStringLiteral("team_planning"),
                    QStringLiteral("Implementation tasks wait for the verified plan merge."))};
    if (role == role::leader && team->planningPullRequestOpen())
        return {.error = TeamError{
                    QStringLiteral("team_planning"),
                    QStringLiteral("Planning is open. Commit the plan on %1 and open its pull "
                                   "request into %2; you create tasks once the user merges it.")
                        .arg(team->planBranch(), team->integrationBranch)}};
    if (role == role::leader && team->planning)
        return {.error = TeamError{
                    QStringLiteral("team_planning"),
                    QStringLiteral("The user is still planning with you. Agree on the plan "
                                   "in the conversation; you can create tasks once the "
                                   "user ends planning.")}};
    if (auto invalid = validText(draft.title, QStringLiteral("The title"), 300))
        return {.error = invalid};
    if (draft.description.toUtf8().size() > 16 * 1024)
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("The description is longer than 16 KiB."))};
    if (draft.criteria.size() > maximumCriteria)
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("A task has at most 20 criteria."))};
    if (!draft.steps.isEmpty() && !draft.criteria.isEmpty())
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("Give the criteria inside the steps, or give "
                                                "criteria without steps, not both."))};
    if (auto invalid = steps::check(draft.steps, 0, 0))
        return {.error = invalid};
    if ((!draft.criteria.isEmpty() || !draft.steps.isEmpty()) && role == role::leader &&
        !team->leaderWritesRequirements)
        return {.error = forbidden(QStringLiteral("write the criteria of this team"),
                                   QStringLiteral("the user"))};
    for (const QString& criterion : draft.criteria)
        if (auto invalid = validText(criterion, QStringLiteral("A criterion"), 2000))
            return {.error = invalid};
    for (const QString& dependency : draft.dependsOn)
        if (!team->task(dependency) &&
            (deliverable.isEmpty() || archivedTaskState(teamId, dependency) != state::done))
            return {.error = taskNotFound(dependency)};
    Task task;
    if (const auto* plan = team->lastMergedPlan(); plan && !team->planningDocument) {
        task.planningRound = plan->id;
        task.planningRevision = plan->revision;
        // This task was created after the merge and was never held by this round.
        task.planningRelease = plan->id;
    }
    task.id = QStringLiteral("T-%1").arg(team->nextTask++);
    task.title = draft.title.trimmed();
    task.description = draft.description.trimmed();
    task.lane = draft.lane.trimmed();
    task.dependsOn = draft.dependsOn;
    for (const QString& criterion : draft.criteria)
        task.criteria.append({.text = criterion.trimmed()});
    for (const steps::Draft& step : draft.steps) {
        QList<Criterion> criteria;
        for (const QString& criterion : step.criteria)
            criteria.append({.text = criterion.trimmed()});
        steps::append(task, {.title = step.title.trimmed(), .kind = step.kind}, criteria);
    }
    if (auto invalid = taskRepository(*team, draft, task)) {
        --team->nextTask;
        return {.error = invalid};
    }
    if (auto invalid = setSddFollowUp(*team, draft.sddFollowUp, task)) {
        --team->nextTask;
        return {.error = invalid};
    }
    // T-93: after the repository, whose branches the name must not take.
    bool unchecked = false;
    if (auto invalid = nameTaskBranch(*team, task, draft.branchType.trimmed(),
                                      draft.branchSlug.trimmed(), &unchecked)) {
        --team->nextTask;
        return {.error = invalid};
    }
    const QString branch = branch_names::plannedBranch(team->id, task);
    addHistory(task, actor, QStringLiteral("created"),
               (task.repository.isEmpty()
                    ? say(team->language, QT_TRANSLATE_NOOP("Team", "Created by %1, branch %2."))
                          .arg(actorName(*team, actor), branch)
                    : say(team->language,
                          QT_TRANSLATE_NOOP("Team", "Created by %1, branch %2 in %3 against %4."))
                          .arg(actorName(*team, actor), branch, task.repository,
                               task.integrationBranch.isEmpty() ? QStringLiteral("HEAD")
                                                                : task.integrationBranch)) +
                   (unchecked ? uncheckedBranchText(team->language) : QString()));
    if (!team->planning && team->planSdd.isEmpty() && team->tracksStandardPlan &&
        !team->planMergeCommit.isEmpty() && role == role::leader &&
        !team->planPullRequest.isEmpty() &&
        task.description.split(QRegularExpression(QStringLiteral(R"(\s+)")))
            .contains(team->planPullRequest)) {
        const auto scope = taskScope(*team, task);
        if (scope.repository == team->repository &&
            scope.integrationBranch == team->integrationBranch)
            team->standardPlanTasks.append(task.id);
    }
    team->tasks.append(task);
    if (archiveRound) {
        link.insert("task_id", task.id);
        if (*archiveRound == -1) {
            team->planSdd.insert("archive", link);
        } else {
            auto round = team->planSddHistory.at(*archiveRound).toObject();
            round.insert("archive", link);
            team->planSddHistory.replace(*archiveRound, round);
        }
    } else if (!deliverable.isEmpty()) {
        auto round = handoffHistoryIndex < 0
                         ? team->planSdd
                         : team->planSddHistory.at(handoffHistoryIndex).toObject();
        auto links = round.value("task_links").toObject();
        link.insert("task", task.id);
        links.insert(deliverable, link);
        round.insert("task_links", links);
        if (handoffHistoryIndex < 0)
            team->planSdd = round;
        else
            team->planSddHistory.replace(handoffHistoryIndex, round);
    }
    if (auto failed =
            commit(*team, before, actor,
                   {{.kind = QStringLiteral("task_created"),
                     .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 \"%2\" created."))
                                 .arg(task.id, task.title),
                     .taskId = task.id}},
                   archiveRound.has_value() || !deliverable.isEmpty()))
        return {.error = failed};
    if (taskId)
        *taskId = task.id;
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::updateTask(const qint64 teamId, const QString& taskId,
                                       const QJsonObject& changes, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    const QString role = actorRole(*team, actor);
    const bool owner = !task->owner.isEmpty() && task->owner == actor;
    QList<Update> updates;
    const auto restore = [&](const TeamError& error) {
        *team = before;
        return TeamResult{.error = error};
    };
    const bool relink =
        changes.contains("planning_round_id") || changes.contains("planning_revision");
    const bool scope = relink || changes.contains("title") || changes.contains("description") ||
                       changes.contains("lane") || changes.contains("branch_type") ||
                       changes.contains("branch_slug");
    const bool editDependencies = changes.contains("depends_on");
    const auto* plan = editDependencies ? team->lastMergedPlan() : nullptr;
    if (!team->planningDocument &&
        (scope || (editDependencies &&
                   (team->planning || (plan && plan->impacts.value(taskId) == "keep"))))) {
        const auto requested = changes.value("planning_round_id").toString();
        if (const auto invalid = planningScopeEdit(*team, *task, requested))
            return restore(*invalid);
        if (relink) {
            const auto* plan = team->lastMergedPlan();
            if (!leaderOrUser(role) || !plan || requested != plan->id ||
                changes.value("planning_revision").toInteger(-1) != plan->revision)
                return restore(
                    refusal("stale_revision", "Use the current verified merged plan reference."));
            task->planningRound = plan->id;
            task->planningRevision = plan->revision;
        }
    }
    for (const QString& key : {QStringLiteral("title"), QStringLiteral("description"),
                               QStringLiteral("lane"), QStringLiteral("depends_on")}) {
        if (!changes.contains(key))
            continue;
        if (!leaderOrUser(role))
            return restore(forbidden(QStringLiteral("change a task's %1").arg(key),
                                     QStringLiteral("the leader")));
    }
    if (changes.contains(QStringLiteral("title"))) {
        const QString title = changes.value(QStringLiteral("title")).toString().trimmed();
        if (auto invalid = validText(title, QStringLiteral("The title"), 300))
            return restore(*invalid);
        task->title = title;
    }
    if (changes.contains(QStringLiteral("description")))
        task->description =
            changes.value(QStringLiteral("description")).toString().trimmed().left(16000);
    if (changes.contains(QStringLiteral("lane"))) {
        const QString lane = changes.value(QStringLiteral("lane")).toString().trimmed();
        if (lane != task->lane)
            addHistory(*task, actor, QStringLiteral("lane"),
                       say(team->language, QT_TRANSLATE_NOOP("Team", "Lane %1 → %2."))
                           .arg(task->lane, lane));
        task->lane = lane;
    }
    if (changes.contains(QStringLiteral("depends_on"))) {
        const auto submitted = changes.value(QStringLiteral("depends_on"));
        if (!submitted.isArray())
            return restore(refusal("invalid_payload", "Task dependencies must be an array."));
        QStringList dependencies;
        for (const auto& value : submitted.toArray()) {
            const QString dependency = value.toString();
            if (dependency == task->id || !team->task(dependency))
                return restore(taskNotFound(dependency));
            dependencies.append(dependency);
        }
        // A task waits for its dependencies to be done; in a circle none of them starts.
        QStringList open = dependencies;
        QSet<QString> seen;
        while (!open.isEmpty()) {
            const QString next = open.takeLast();
            if (next == taskId)
                return restore(refusal(
                    QStringLiteral("dependency_cycle"),
                    QStringLiteral("%1 cannot wait for a task that waits for %1.").arg(taskId)));
            if (seen.contains(next))
                continue;
            seen.insert(next);
            if (const Task* other = team->task(next))
                open.append(other->dependsOn);
        }
        if (task->dependsOn != dependencies) {
            const QJsonObject audit{{"from", QJsonArray::fromStringList(task->dependsOn)},
                                    {"to", QJsonArray::fromStringList(dependencies)}};
            const auto detail =
                QStringLiteral("%1 changed dependencies from [%2] to [%3].")
                    .arg(taskId, task->dependsOn.join(", "), dependencies.join(", "));
            task->dependsOn = dependencies;
            addHistory(*task, actor, "dependencies_changed", detail, audit);
            updates.append(
                {.kind = "dependencies_changed", .text = detail, .taskId = taskId, .data = audit});
        }
    }
    // T-93: the leader renames the branch while it does not exist yet.
    if (changes.contains(QStringLiteral("branch_type")) ||
        changes.contains(QStringLiteral("branch_slug"))) {
        if (!leaderOrUser(role))
            return restore(
                forbidden(QStringLiteral("rename a task's branch"), QStringLiteral("the leader")));
        if (!task->branch.isEmpty())
            return restore(refusal(QStringLiteral("branch_started"),
                                   QStringLiteral("%1 already works on %2; a started branch "
                                                  "keeps its name.")
                                       .arg(task->id, task->branch)));
        const QString was = branch_names::plannedBranch(team->id, *task);
        const QString type = changes.contains(QStringLiteral("branch_type"))
                                 ? changes.value(QStringLiteral("branch_type")).toString().trimmed()
                                 : task->branchType;
        const QString slug = changes.contains(QStringLiteral("branch_slug"))
                                 ? changes.value(QStringLiteral("branch_slug")).toString().trimmed()
                                 : task->branchSlug;
        bool unchecked = false;
        if (auto invalid = nameTaskBranch(*team, *task, type, slug, &unchecked))
            return restore(*invalid);
        if (const QString now = branch_names::plannedBranch(team->id, *task); now != was)
            addHistory(*task, actor, QStringLiteral("branch"),
                       QStringLiteral("Branch %1 → %2.").arg(was, now) +
                           (unchecked ? uncheckedBranchText(team->language) : QString()),
                       {{QStringLiteral("from"), was}, {QStringLiteral("to"), now}});
    }
    if (changes.contains(QStringLiteral("pull_request")) ||
        changes.contains(QStringLiteral("note"))) {
        if (!owner && !leaderOrUser(role))
            return restore(
                refusal(QStringLiteral("not_owner"),
                        QStringLiteral("Only the owner of %1 reports on it.").arg(taskId)));
        if (changes.contains(QStringLiteral("pull_request"))) {
            const QString was = task->pullRequest;
            task->pullRequest =
                changes.value(QStringLiteral("pull_request")).toString().trimmed().left(500);
            pullRequestChanged(*team, *task, was, updates);
        }
        const QString note = changes.value(QStringLiteral("note")).toString().trimmed();
        if (!note.isEmpty()) {
            addHistory(*task, actor, QStringLiteral("note"), note.left(maximumWholeHistoryText));
            updates.append({.kind = QStringLiteral("note"),
                            .text = QStringLiteral("%1: %2").arg(task->id, note.left(500)),
                            .taskId = task->id});
        }
    }
    if (changes.contains(QStringLiteral("met"))) {
        if (!owner && role != QStringLiteral("user"))
            return restore(
                refusal(QStringLiteral("not_owner"),
                        QStringLiteral("Only the owner of %1 marks its criteria.").arg(taskId)));
        for (const auto& value : changes.value(QStringLiteral("met")).toArray()) {
            const int index = value.toObject().value(QStringLiteral("index")).toInt(-1);
            if (index < 0 || index >= task->criteria.size())
                return restore(
                    refusal(QStringLiteral("invalid_payload"),
                            QStringLiteral("%1 has no criterion %2.").arg(taskId).arg(index)));
            const bool met = value.toObject().value(QStringLiteral("met")).toBool();
            if (task->criteria[index].met == met)
                continue;
            task->criteria[index].met = met;
            addHistory(*task, actor, QStringLiteral("met"),
                       say(team->language, QT_TRANSLATE_NOOP("Team", "%1 criterion %2: %3"))
                           .arg(met ? say(team->language, QT_TRANSLATE_NOOP("Team", "Met"))
                                    : say(team->language, QT_TRANSLATE_NOOP("Team", "Not met")))
                           .arg(index + 1)
                           .arg(task->criteria[index].text.left(200)),
                       {{QStringLiteral("index"), index}, {QStringLiteral("met"), met}});
            updates.append(
                {.kind = QStringLiteral("met"),
                 .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 criterion %2 %3."))
                             .arg(task->id)
                             .arg(index + 1)
                             .arg(met ? say(team->language, QT_TRANSLATE_NOOP("Team", "met"))
                                      : say(team->language, QT_TRANSLATE_NOOP("Team", "not met"))),
                 .taskId = task->id});
        }
    }
    if (auto failed = commit(*team, before, actor, updates))
        return {.error = failed};
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::setCriteria(const qint64 teamId, const QString& taskId,
                                        const QStringList& texts, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    if (const auto invalid = planningScopeEdit(*team, *task))
        return {.error = invalid};
    const QString role = actorRole(*team, actor);
    if (!leaderOrUser(role))
        return {.error = forbidden(QStringLiteral("change the text of the criteria"),
                                   QStringLiteral("the leader"))};
    if (role == role::leader && !team->leaderWritesRequirements)
        return {.error = forbidden(QStringLiteral("change the criteria of this team, whose "
                                                  "requirements are written elsewhere"),
                                   QStringLiteral("the user"))};
    if (texts.size() > maximumCriteria)
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("A task has at most 20 criteria."))};
    for (const QString& text : texts)
        if (auto invalid = validText(text, QStringLiteral("A criterion"), 2000))
            return {.error = invalid};
    QStringList old;
    for (const Criterion& criterion : task->criteria)
        old.append(criterion.text);
    // An unchanged criterion keeps its mark and its step (ADR 2026-12-09).
    steps::replaceCriteria(*task, texts);
    QStringList now;
    for (const Criterion& criterion : task->criteria)
        now.append(criterion.text);
    addHistory(*task, actor, QStringLiteral("criteria"),
               say(team->language, QT_TRANSLATE_NOOP("Team", "Criteria changed by %1."))
                   .arg(actorName(*team, actor)),
               {{QStringLiteral("from"), QJsonArray::fromStringList(old)},
                {QStringLiteral("to"), QJsonArray::fromStringList(now)}});
    if (auto failed =
            commit(*team, before, actor,
                   {{.kind = QStringLiteral("criteria"),
                     .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 criteria changed."))
                                 .arg(task->id),
                     .taskId = task->id}}))
        return {.error = failed};
    return {.teamId = teamId};
}

// T-53: a lowered Max review passes applies from the next review request. A task that
// already had as many passes as the team now allows goes to the leader instead of to review,
// once: the limit it carries becomes the team's, so a leader who hands it to review again
// gets the pass it asked for. Checked as the task enters review and again as a reviewer
// takes it, since the limit can be lowered while it waits in the queue.
bool TeamCoordinator::blockAtLoweredLimit(Team& team, Task& task, QList<Update>& updates) {
    const int normal = reviewCap(team.maxRounds);
    const int limit =
        task.arbitrationHead == task.headCommit ? std::max(normal, task.arbitratedRound) : normal;
    if (task.round < limit)
        return false;
    task.roundLimit = limit;
    task.resumeState = state::inProgress;
    task.reviewBlock = QStringLiteral("round_limit");
    task.question =
        roundLimitQuestion(team.language, task.round, limit) +
        say(team.language, QT_TRANSLATE_NOOP("Team", " This task's review pass limit is now %1."))
            .arg(limit);
    applyMove(team, task, state::blocked, QStringLiteral("daemon"), task.question, updates);
    updates.append(
        {.kind = QStringLiteral("round_limit"),
         .text = say(team.language,
                     QT_TRANSLATE_NOOP("Team", "%1 had %2 review passes; the team now allows %3."))
                     .arg(task.id)
                     .arg(task.round)
                     .arg(limit),
         .taskId = task.id,
         .actionable = true,
         .actor = QStringLiteral("daemon")});
    return true;
}

QString TeamCoordinator::questionKey(const QString& question) {
    return QString::fromLatin1(
        QCryptographicHash::hash(
            question.simplified().normalized(QString::NormalizationForm_C).toUtf8(),
            QCryptographicHash::Sha256)
            .toHex());
}

void TeamCoordinator::applyMove(Team& team, Task& task, const QString& to, const QString& actor,
                                const QString& reason, QList<Update>& updates) {
    const QString from = task.state;
    task.state = to;
    // An acceptance belongs to the Ready it was given for: work that goes on, or a verdict that
    // is voided, needs a new one even when nothing in the task changed.
    // The offer and the permission to merge it end with it, so the next Ready is offered again.
    if (to != state::ready && to != state::done) {
        task.acceptance.reset();
        withdrawMergeOffer(
            team, task,
            say(team.language, QT_TRANSLATE_NOOP("Team", "%1 changed after its review."))
                .arg(task.id));
    }
    if (from == state::done && to != state::done)
        task.mergedWorktreeCleanup = {};
    if (to == state::inProgress)
        task.beganWork = true;
    // A task from before tasks had folders of their own, or one whose folder is gone.
    if (to == state::inProgress || to == state::inReview)
        ensurePlaces(team, task);
    if (to != state::blocked) {
        // A review pass the user was asked for belongs to the block it was asked at: once the
        // task leaves it, an answer must not grant a pass for whatever is blocked later.
        if (task.reviewBlock == QStringLiteral("round_limit"))
            for (Decision& decision : team.decisions)
                if (decision.kind == decision_kind::reviewPass && decision.taskId == task.id &&
                    decision.state == QStringLiteral("open")) {
                    decision.state = QStringLiteral("withdrawn");
                    decision.reason =
                        say(team.language,
                            QT_TRANSLATE_NOOP("Team", "%1 left the review block it was asked at."))
                            .arg(task.id);
                    decision.answeredAt = nowIso();
                }
        task.reviewBlock.clear();
    }
    addHistory(task, actor, QStringLiteral("state"),
               QStringLiteral("%1 → %2%3")
                   .arg(stateName(team.language, from), stateName(team.language, to),
                        reason.isEmpty() ? QString{} : QStringLiteral(": ") + reason),
               {{QStringLiteral("from"), from}, {QStringLiteral("to"), to}});
    bool actionable = to == state::ready || to == state::blocked || to == state::done;
    QJsonObject data{{QStringLiteral("from"), from}, {QStringLiteral("to"), to}};
    const Member* leader = team.memberWithRole(role::leader);
    if (to == state::blocked && leader && actor != leader->sessionId && actor == task.owner &&
        !reason.isEmpty()) {
        const QString key = questionKey(reason);
        data.insert(QStringLiteral("question_key"), key);
        actionable = !journal_->teamQuestionWasDigested(team.id, task.id, leader->sessionId, key);
        if (actionable)
            task.externalWaitQuestion.clear();
    }
    updates.append(
        {.kind = QStringLiteral("state"),
         .text = QStringLiteral("%1 %2 → %3%4")
                     .arg(task.id, stateName(team.language, from), stateName(team.language, to),
                          reason.isEmpty() ? QString{} : QStringLiteral(": ") + reason),
         .taskId = task.id,
         .actionable = actionable,
         .data = std::move(data),
         .actor = actor});
    // T-19: a task handed to review again starts its replies without a verdict from zero.
    if (to == state::inReview)
        task.missingVerdicts = 0;
    // Minor findings the developer fixed need no pass, so the limit does not stop them.
    if (to == state::inReview && !closeMinorFixes(team, task, actor, updates)) {
        if (blockAtLoweredLimit(team, task, updates))
            return;
        // ADR 0114 §2: a reviewer takes its tasks first in, first out; commit() sends the next.
        queueReview(team, task);
    }
    // A developer whose work all left its hands needs the leader (ADR 0114 §7).
    if (!task.owner.isEmpty() && (to == state::inReview || to == state::done)) {
        // T-12: the line is always recorded, but it wakes the leader only when there is a task
        // the leader can hand out now: one nobody owns whose dependencies are done. A blocked
        // task of another member already reached the leader with its own question.
        const bool assignable =
            std::any_of(team.tasks.cbegin(), team.tasks.cend(),
                        [&team](const Task& other) { return team.assignableTodo(other); });
        if (!team.developerHasWork(task.owner))
            updates.append(
                {.kind = QStringLiteral("idle_developer"),
                 .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 has no task left."))
                             .arg(actorName(team, task.owner)),
                 .taskId = task.id,
                 .actionable = assignable,
                 .data = {{QStringLiteral("session_id"), task.owner}},
                 .actor = QStringLiteral("daemon")});
    }
}

TeamResult TeamCoordinator::moveTask(const qint64 teamId, const QString& taskId, const QString& to,
                                     const QString& actor, const QString& note,
                                     const QString& reportedHead, const bool userOverride) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task)
        return {.error = taskNotFound(taskId)};
    const QString role = actorRole(*team, actor);
    const bool owner = !task->owner.isEmpty() && task->owner == actor;
    const bool daemon = role == QStringLiteral("daemon");
    const QString from = task->state;
    const auto invalid = [&](const QString& why) {
        return TeamResult{
            .error = refusal(
                QStringLiteral("invalid_transition"),
                QStringLiteral("%1 cannot move from %2 to %3: %4").arg(taskId, from, to, why))};
    };
    QList<Update> updates;
    QString reason = note.trimmed();
    if (userOverride) {
        if (role != QStringLiteral("user") || to != state::done || reason.isEmpty())
            return {.error = refusal(QStringLiteral("role_forbidden"),
                                     QStringLiteral("Only an authenticated user explicitly "
                                                    "overrides completion, with a note."))};
        if (from == state::done)
            return invalid(QStringLiteral("a done task stays done."));
        finishTask(*team, *task, actor, reason, QStringLiteral("user_completion_override"),
                   {{QStringLiteral("authority"), QStringLiteral("authenticated_user")},
                    {QStringLiteral("verified_merge"), false},
                    {QStringLiteral("reviewer_verdict"), false}},
                   updates);
        // A Ready task that waited for this one keeps its review, so it is offered now.
        offerMerges(*team, updates);
        if (auto failed = commit(*team, before, actor, updates))
            return {.error = failed};
        return {.teamId = teamId};
    }
    if (to == state::inProgress) {
        if (!owner && !daemon)
            return {.error =
                        refusal(QStringLiteral("not_owner"),
                                QStringLiteral("Only the owner of %1 starts it.").arg(taskId))};
        // Planning by pull request holds assignments that are not out yet; a developer who
        // already has the task may start it.
        if ((team->planningHolds(*task) && !team->planningPullRequestOpen()) ||
            team->planningRequiresRelease(*task))
            return {
                .error = refusal(
                    QStringLiteral("team_planning"),
                    QStringLiteral("This task waits for the owner to release it after Planning."))};
        if (from != state::todo && from != state::blocked && !(daemon && from == state::inReview) &&
            from != state::ready)
            return invalid(QStringLiteral("only a task in To do or Blocked starts."));
        for (const QString& dependency : task->dependsOn) {
            const Task* other = team->task(dependency);
            if (other && other->state != state::done)
                return {.error = refusal(QStringLiteral("dependencies_open"),
                                         QStringLiteral("%1 waits for %2, which is not done.")
                                             .arg(taskId, dependency))};
        }
        for (const Task& other : team->tasks)
            if (other.id != taskId && other.owner == task->owner &&
                other.state == state::inProgress)
                return invalid(QStringLiteral("finish %1 first; a developer works on one task.")
                                   .arg(other.id));
        if (from == state::ready)
            invalidateAcceptance(*team, *task,
                                 QStringLiteral("The owner resumed work; acceptance "
                                                "must be obtained again."),
                                 updates);
        task->question.clear();
        task->resumeState.clear();
    } else if (to == state::inReview) {
        if (!owner && !daemon)
            return {.error = refusal(
                        QStringLiteral("not_owner"),
                        QStringLiteral("Only the owner of %1 hands it to review.").arg(taskId))};
        if (from != state::inProgress)
            return invalid(QStringLiteral("only a task In progress goes to review."));
        const HandoffFacts read = handoffFor(*team, *task);
        const std::optional<bool>& dirty = read.dirty;
        if (!dirty)
            return {.error = refusal(
                        QStringLiteral("uncommitted_work"),
                        QStringLiteral("The worktree %1 could not be read.").arg(task->worktree))};
        if (*dirty)
            return {.error = refusal(QStringLiteral("uncommitted_work"),
                                     QStringLiteral("Commit your work in %1 before handing %2 to "
                                                    "review; uncommitted changes are not reviewed.")
                                         .arg(task->worktree, taskId))};
        if (!read.headRead)
            return {.error = refusal(
                        QStringLiteral("git_unavailable"),
                        QStringLiteral("Could not read the branch %1 of %2 from git; try again.")
                            .arg(task->branch, taskId))};
        if (auto refused = attributeHead(*team, *task, read.head, reportedHead))
            return {.error = refused};
        // This handback would make the task Ready by itself. Nobody else checks the fix then, so
        // the developer's record of its checks and every criterion met are asked for now.
        if (owner && developerCloses(*team, *task) &&
            task->headCommit != task->reviewFindings->revision) {
            if (!std::all_of(task->criteria.cbegin(), task->criteria.cend(),
                             [](const Criterion& criterion) { return criterion.met; })) {
                *team = before;
                return {.error = refusal(
                            QStringLiteral("acceptance_incomplete"),
                            QStringLiteral("The findings of %1 are all p2 or nit, so handing back "
                                           "the fix makes it Ready without another review. Mark "
                                           "each acceptance criterion met first, or block the task "
                                           "and say which one is not.")
                                .arg(taskId))};
            }
            if (!fixVerified(*team, *task)) {
                const QString head = task->headCommit.left(9);
                *team = before;
                return {.error = refusal(
                            QStringLiteral("verification_missing"),
                            QStringLiteral("The findings of %1 are all p2 or nit, so handing back "
                                           "the fix makes it Ready without another review. Hand "
                                           "it back with a note that names the commit %2, the "
                                           "checks you ran on it and their results.")
                                .arg(taskId, head))};
            }
        }
    } else if (to == state::blocked) {
        if (!owner && !daemon && !leaderOrUser(role))
            return {.error =
                        refusal(QStringLiteral("not_owner"),
                                QStringLiteral("Only the owner of %1 blocks it.").arg(taskId))};
        if (from != state::todo && from != state::inProgress &&
            !(daemon && from == state::inReview))
            return invalid(QStringLiteral("only a task To do or In progress is blocked."));
        if (owner && reason.isEmpty())
            return {.error = refusal(QStringLiteral("invalid_payload"),
                                     QStringLiteral("Say what blocks the task: the question for "
                                                    "the leader."))};
        task->resumeState = from == state::inReview ? state::inProgress : from;
        // The actionable state update carries the question to the leader's digest.
        task->reviewBlock.clear();
        task->question = reason.left(4000);
    } else if (to == state::todo) {
        if (!leaderOrUser(role) && !daemon)
            return {.error = forbidden(QStringLiteral("move a task back to To do"),
                                       QStringLiteral("the leader"))};
        if (from == state::done)
            return invalid(QStringLiteral("a done task stays done."));
        if (!task->owner.isEmpty()) {
            addHistory(*task, actor, QStringLiteral("owner"),
                       say(team->language, QT_TRANSLATE_NOOP("Team", "Unassigned by %1."))
                           .arg(actorName(*team, actor)),
                       {{QStringLiteral("from"), task->owner}, {QStringLiteral("to"), QString{}}});
            task->owner.clear();
        }
        task->assignmentHeld = false;
        task->question.clear();
    } else if (to == state::ready || to == state::done) {
        return {.error = refusal(QStringLiteral("role_forbidden"),
                                 QStringLiteral("Ready and Done require the validated acceptance "
                                                "and completion paths, not a state assertion."))};
    } else {
        return {.error = refusal(QStringLiteral("invalid_payload"),
                                 QStringLiteral("Unknown state %1.").arg(to))};
    }
    // A question goes whole: two that differ only at their end are two reasons to wake the leader.
    applyMove(*team, *task, to, actor, to == state::blocked ? task->question : reason.left(500),
              updates);
    if (auto failed = commit(*team, before, actor, updates))
        return {.error = failed};
    return {.teamId = teamId};
}

QString TeamCoordinator::assignmentText(const Team& team, const Task& task, const QString& fromName,
                                        const bool handover, const QString& reason) {
    QStringList lines{
        handover
            ? QStringLiteral("Team %1: task %2 \"%3\" was handed over to you by %4. Reason: %5")
                  .arg(team.name, task.id, task.title, fromName, reason)
            : QStringLiteral("Team %1: task %2 \"%3\" is assigned to you by %4.")
                  .arg(team.name, task.id, task.title, fromName),
        QStringLiteral("Branch: %1").arg(task.branch),
        QStringLiteral("Worktree: %1 (your conversation now works there)").arg(task.worktree),
        QStringLiteral("Lane: %1").arg(task.lane.isEmpty() ? QStringLiteral("(none)") : task.lane)};
    if (const auto context = sddTaskContext(team, task); !context.isEmpty())
        lines << context;
    lines << placeLines(task);
    if (!task.description.isEmpty())
        lines << QString{} << task.description;
    if (!task.criteria.isEmpty()) {
        lines << QString{}
              << (task.steps.isEmpty()
                      ? QStringLiteral("Acceptance criteria:")
                      : QStringLiteral("Acceptance criteria, by step. Work the steps in order "
                                       "on this one branch; a step is done when its criteria "
                                       "are met:"));
        lines << steps::briefLines(task, true);
    }
    if (handover && !task.history.isEmpty()) {
        lines << QString{} << QStringLiteral("History:");
        const qsizetype first = qMax<qsizetype>(0, task.history.size() - 12);
        for (qsizetype index = first; index < task.history.size(); ++index)
            lines << QStringLiteral("- %1 %2").arg(task.history.at(index).at.left(16),
                                                   task.history.at(index).text.left(300));
    }
    lines << QString{}
          << QStringLiteral("Start it with team_task_update (state in_progress), report through "
                            "the task, and hand it to review (state in_review) once the criteria "
                            "are met and your work is committed.");
    return lines.join(QLatin1Char('\n'));
}

void TeamCoordinator::deliverAssignment(const Team& storedTeam, const Task& storedTask,
                                        const QString& from, const bool handover,
                                        const QString& reason) {
    // Copies: recording a failed move below detaches the stored lists the arguments refer
    // into, and the old ones are freed with `before`.
    const Team team = storedTeam;
    const Task task = storedTask;
    if (team.planningHolds(task) || team.planningRequiresRelease(task))
        return;
    const Member* sender = team.member(from);
    TeamMessage message{.teamId = team.id,
                        .teamName = team.name,
                        .toSession = task.owner,
                        .fromSession = sender ? from : QString{},
                        .kind = QStringLiteral("assignment"),
                        .taskId = task.id,
                        .body =
                            assignmentText(team, task, actorName(team, from), handover, reason)};
    // First-plan approval releases legacy held assignments through this entry point.
    if (deferSending_ || assignmentWakeWaits(team, message)) {
        auto* live = mutableTeam(team.id);
        const Team before = *live;
        enqueuePlanningAssignment(*live, task, from, handover, reason);
        if (!commit(*live, before, "daemon", {}, true))
            scheduleOutbox();
        return;
    }
    if (const QString error = host_->pointConversationAt(task.owner, task.worktree);
        !error.isEmpty()) {
        Team* stored = mutableTeam(team.id);
        if (stored && stored->task(task.id)) {
            const Team before = *stored;
            addHistory(
                *stored->task(task.id), QStringLiteral("daemon"), QStringLiteral("worktree"),
                say(stored->language,
                    QT_TRANSLATE_NOOP("Team", "The owner's conversation was not moved to %1: %2"))
                    .arg(task.worktree, error));
            (void)commit(*stored, before, QStringLiteral("daemon"), {});
        }
    }
    wake(team, message);
}

} // namespace faifocode::daemon::teams
