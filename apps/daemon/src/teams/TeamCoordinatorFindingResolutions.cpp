// Leader arbitration is separate from a reviewer verdict and never completes a merge.
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {

TeamResult TeamCoordinator::acceptReview(const qint64 teamId, const QString& taskId,
                                         const QString& evidence, const QString& reason,
                                         const QString& actor) {
    const auto refused = [teamId](const QString& code, const QString& message) {
        return TeamResult{.error = TeamError{code, message}, .teamId = teamId};
    };
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (actorRole(*team, actor) != role::leader)
        return refused("role_forbidden", "Only this team's leader arbitrates findings.");
    const Task* found = std::as_const(*team).task(taskId);
    if (!found)
        return refused("task_not_found", "The team has no such task.");
    if ((found->state != state::inProgress || !found->reviewFindings) && !blockedByReview(*found))
        return refused("invalid_transition",
                       "Only finished findings or a review-blocked task can be arbitrated.");
    const auto request = review_policy::request(evidence);
    if (!request || !review_policy::code(reason))
        return refused("invalid_payload",
                       "Use the versioned review decision and a bounded reason code.");
    if (request->teamRevision != team->revision || request->taskRevision != found->changedRevision)
        return refused("stale_revision", "Refresh both team and task revisions before deciding.");
    if (found->state == state::done || found->state == state::ready ||
        team->reviewInFlight(taskId) || found->state == state::inReview)
        return refused("invalid_transition",
                       "Wait for the bound review to finish before arbitration.");
    if (found->reviewBlock == "review_tampered" || found->reviewBlock == "review_interrupted")
        return refused("review_required",
                       "Restore and verify the reviewed source, then explicitly retry review.");
    const Team scope = taskScope(*team, *found);
    const auto dirty = host_->hasUncommittedWork(found->worktree);
    if (host_->taskCommit(scope, *found) != request->head || !dirty || *dirty)
        return refused("stale_revision",
                       "The current task checkout must be readable, clean and at the exact head.");
    if (request->action == "request_review") {
        if (!blockedByReview(*found) || found->round < 1 || found->round >= 999999)
            return refused("invalid_transition",
                           "Only a review-blocked task can receive a further review pass.");
        // The team's Max review passes is its owner's limit: a counted pass beyond it is the
        // user's to allow, not the leader's. A round that was not counted (no verdict) is
        // asked again as before.
        if (found->reviewBlock == QStringLiteral("round_limit") &&
            found->round >= reviewCap(team->maxRounds))
            return askUserForReviewPass(*team, taskId, request->head, reason, actor);
        const Team before = *team;
        Task* task = team->task(taskId);
        task->headCommit = request->head;
        task->arbitratedRound = task->round + 1;
        task->arbitrationHead = request->head;
        task->reviewBlock.clear();
        task->question.clear();
        task->resumeState.clear();
        addHistory(*task, actor, "review_arbitrated",
                   "Leader explicitly requested one further independent review.",
                   {{"action", "request_review"},
                    {"reason", reason},
                    {"actor", actor},
                    {"revision", request->head},
                    {"after_round", task->round},
                    {"authorized_round", task->arbitratedRound},
                    {"at", nowIso()}});
        QList<Update> updates;
        applyMove(*team, *task, state::inReview, actor, "explicit leader arbitration", updates);
        if (auto error = commit(*team, before, actor, updates))
            return {.error = error, .teamId = teamId};
        return {.teamId = teamId};
    }
    const Member* owner = team->member(found->owner);
    if (!found->reviewFindings || found->reviewFindings->legacy || found->owner == actor ||
        !owner || owner->role != role::developer)
        return refused("review_required",
                       "Legacy, unknown or self-owned findings require an independent reviewer.");
    const bool complete =
        !found->criteria.isEmpty() && std::all_of(found->criteria.cbegin(), found->criteria.cend(),
                                                  [](const Criterion& c) { return c.met; });
    const bool dependencies =
        std::all_of(found->dependsOn.cbegin(), found->dependsOn.cend(), [team](const QString& id) {
            const Task* t = team->task(id);
            return t && t->state == state::done;
        });
    const bool pending =
        std::any_of(team->decisions.cbegin(), team->decisions.cend(), [&](const Decision& d) {
            return d.state == "open" && (d.taskId.isEmpty() || d.taskId == taskId);
        });
    if (!complete || !dependencies || pending || scope.integrationBranch != "integration")
        return refused(
            "acceptance_incomplete",
            "Acceptance, dependencies, scope and required user decisions must be complete.");
    if (request->action == "accept_findings")
        return acceptFindings(*team, taskId, *request, reason, actor);
    const auto receipt = host_->routingEvidence(*team, *found, request->receipt);
    if (!receipt || receipt->teamId != teamId || receipt->taskId != taskId)
        return refused("evidence_missing",
                       "A trusted host receipt for the reviewed baseline and fix is required.");
    const auto resolved =
        review_policy::resolve(*found->reviewFindings, *request, *receipt, actor, nowIso());
    if (!resolved)
        return refused(
            "review_required",
            "Findings, risk, required checks or receipt provenance require independent review.");
    const Team before = *team;
    Task* task = team->task(taskId);
    task->headCommit = request->head;
    task->reviewFindings = *resolved;
    task->missingVerdicts = 0;
    task->reviewBlock.clear();
    task->question.clear();
    task->resumeState.clear();
    addHistory(*task, actor, "findings_resolved",
               "Leader verified bounded findings; independent reviewer verdict unchanged.",
               {{"route", "leader_targeted_verification"},
                {"risk", "verified_low_risk"},
                {"confidence", request->confidence},
                {"task_revision", request->taskRevision},
                {"team_revision", request->teamRevision},
                {"reason", reason},
                {"actor", actor},
                {"revision", request->head},
                {"reviewed_revision", receipt->reviewedRevision},
                {"evidence", receipt->id},
                {"resolutions", review_policy::toJson(*resolved).value("findings")},
                {"at", nowIso()},
                {"follow_up", "merge_into_integration_after_acceptance"}});
    QList<Update> updates;
    applyMove(*team, *task, state::ready, actor, "bounded findings verified by leader", updates);
    if (!completion::seal(*team, *task, "leader_targeted_verification", actor,
                          host_->completionRepository(*team, *task).value_or(QString{}))) {
        *team = before;
        return refused("role_forbidden",
                       "Only the leader, and not on its own task, accepts it this way.");
    }
    offerMerges(*team, updates);
    if (auto error = commit(*team, before, actor, updates))
        return {.error = error, .teamId = teamId};
    return {.teamId = teamId};
}

// The leader closes p2 and nit findings once the reviewer has had the task's automatic passes:
// handed over to another task, which gets a criterion for it, or accepted as they are. The
// reviewer's verdict stays as it was; the record names the leader, the reason and the head.
// The user (closeFindings) closes findings of any severity at any pass, with a note.
TeamResult TeamCoordinator::acceptFindings(Team& team, const QString& taskId,
                                           const review_policy::Request& request,
                                           const QString& reason, const QString& actor) {
    const qint64 teamId = team.id;
    const auto refused = [teamId](const QString& code, const QString& message) {
        return TeamResult{.error = TeamError{code, message}, .teamId = teamId};
    };
    const bool user = actor == QStringLiteral("user");
    const Task* found = std::as_const(team).task(taskId);
    // Unlimited has no last pass, so the leader may close minor findings once a task had the
    // default number of passes.
    const int passes =
        team.maxRounds == unlimitedReviewRounds ? defaultReviewRounds : team.maxRounds;
    if (!user && found->round < passes)
        return refused("review_required",
                       "The reviewer has not had this task's automatic review passes yet.");
    for (const auto& change : request.resolutions) {
        if (change.status != "handed_over")
            continue;
        const Task* target = std::as_const(team).task(change.task);
        if (!target || change.task == taskId || target->state == state::done)
            return refused("invalid_payload",
                           QStringLiteral("%1 cannot take a finding over: hand it to another "
                                          "open task of this team.")
                               .arg(change.task));
        if (!user && !team.leaderWritesRequirements)
            return refused("role_forbidden",
                           "This team's requirements are written elsewhere: accept the finding "
                           "or ask the user to add the criterion to the other task.");
        const bool known =
            std::any_of(target->criteria.cbegin(), target->criteria.cend(),
                        [&](const Criterion& c) { return c.text == change.criterion; });
        if (!known && target->criteria.size() >= maximumCriteria)
            return refused("invalid_payload",
                           QStringLiteral("%1 already has 20 criteria.").arg(change.task));
    }
    const auto accepted =
        review_policy::leaderAccept(*found->reviewFindings, request, actor, nowIso());
    if (!accepted && user)
        return refused("review_required", "Close every open finding that blocks the task at once.");
    if (!accepted)
        return refused("review_required",
                       "Only open p2 or nit findings with a known impact and scope and no "
                       "mandatory rule can be closed by the leader, and every blocking finding "
                       "must be closed at once. Others need the reviewer.");
    const Team before = team;
    QList<Update> updates;
    for (const auto& change : request.resolutions) {
        if (change.status != "handed_over")
            continue;
        Task* target = team.task(change.task);
        const bool known =
            std::any_of(target->criteria.cbegin(), target->criteria.cend(),
                        [&](const Criterion& c) { return c.text == change.criterion; });
        if (!known)
            steps::appendCriterion(*target, change.criterion);
        addHistory(*target, actor, QStringLiteral("criteria"),
                   say(team.language,
                       QT_TRANSLATE_NOOP("Team", "%1 handed finding %2 of %3 over to this task."))
                       .arg(actorName(team, actor), change.id, taskId),
                   {{QStringLiteral("from_task"), taskId},
                    {QStringLiteral("finding"), change.id},
                    {QStringLiteral("criterion"), change.criterion}});
        updates.append({.kind = QStringLiteral("criteria"),
                        .text = say(team.language,
                                    QT_TRANSLATE_NOOP("Team", "%1 takes over finding %2 of %3."))
                                    .arg(change.task, change.id, taskId),
                        .taskId = change.task});
    }
    Task* task = team.task(taskId);
    task->headCommit = request.head;
    task->reviewFindings = *accepted;
    task->missingVerdicts = 0;
    task->reviewBlock.clear();
    task->question.clear();
    task->resumeState.clear();
    QJsonArray closed;
    for (const auto& change : request.resolutions)
        closed.append(QJsonObject{{QStringLiteral("id"), change.id},
                                  {QStringLiteral("status"), change.status},
                                  {QStringLiteral("task"), change.task}});
    const QString route =
        user ? QStringLiteral("owner_acceptance") : QStringLiteral("leader_acceptance");
    addHistory(*task, actor, QStringLiteral("findings_accepted"),
               say(team.language,
                   QT_TRANSLATE_NOOP("Team", "%1 closed the open findings (%2); the reviewer's "
                                             "verdict is unchanged."))
                   .arg(actorName(team, actor), reason),
               {{QStringLiteral("route"), route},
                {QStringLiteral("reason"), reason},
                {QStringLiteral("actor"), actor},
                {QStringLiteral("revision"), request.head},
                {QStringLiteral("findings"), closed},
                {QStringLiteral("at"), nowIso()}});
    updates.append(
        {.kind = QStringLiteral("findings_accepted"),
         .text =
             user ? say(team.language,
                        QT_TRANSLATE_NOOP("Team", "%1: the user closed its open findings (%2)."))
                        .arg(taskId, reason.left(500))
                  : say(team.language,
                        QT_TRANSLATE_NOOP("Team", "%1: the leader closed its open findings (%2)."))
                        .arg(taskId, reason),
         .taskId = taskId});
    applyMove(team, *task, state::ready, actor,
              user ? QStringLiteral("findings closed by the user")
                   : QStringLiteral("findings closed by the leader"),
              updates);
    if (!completion::seal(team, *task, route, actor,
                          host_->completionRepository(team, *task).value_or(QString{}))) {
        team = before;
        return refused("role_forbidden",
                       "Only the user, or the leader on another's task, closes its findings.");
    }
    offerMerges(team, updates);
    if (auto error = commit(team, before, actor, updates))
        return {.error = error, .teamId = teamId};
    return {.teamId = teamId};
}

// The user owns the team: any open finding, any severity, at any pass, without the leader's
// review fences. The task still needs its criteria met, its dependencies done and a clean
// checkout, whose head the acceptance names.
TeamResult TeamCoordinator::closeFindings(const qint64 teamId, const QString& taskId,
                                          const QList<FindingClosure>& closures,
                                          const QString& note, const QString& actor) {
    const auto refused = [teamId](const QString& code, const QString& message) {
        return TeamResult{.error = TeamError{code, message}, .teamId = teamId};
    };
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (actor != QStringLiteral("user"))
        return refused("role_forbidden", "Only the user closes findings this way.");
    const Task* found = std::as_const(*team).task(taskId);
    if (!found)
        return refused("task_not_found", QStringLiteral("There is no task %1.").arg(taskId));
    const QString reason = note.trimmed();
    if (reason.isEmpty() || reason.size() > 2000)
        return refused("invalid_payload", "Say in a note why the findings are closed.");
    if (!found->reviewFindings || found->reviewFindings->legacy)
        return refused("review_required",
                       QStringLiteral("%1 has no structured findings to close. Close the task "
                                      "instead.")
                           .arg(taskId));
    if (found->state == state::done || found->state == state::ready ||
        found->state == state::inReview || team->reviewInFlight(taskId) ||
        (found->state != state::inProgress && !blockedByReview(*found)))
        return refused("invalid_transition",
                       "Findings are closed while the task is in progress or blocked by its "
                       "review, not during a review.");
    if (closures.isEmpty() || closures.size() > 32)
        return refused("invalid_payload", "Name the findings to close.");
    review_policy::Request request{.action = QStringLiteral("accept_findings"),
                                   .teamRevision = team->revision,
                                   .taskRevision = found->changedRevision};
    for (const FindingClosure& closure : closures) {
        const bool handedOver = closure.status == QStringLiteral("handed_over");
        const QString criterion = closure.criterion.trimmed();
        if ((!handedOver && closure.status != QStringLiteral("accepted")) ||
            (handedOver && (!review_policy::taskReference(closure.task) || criterion.isEmpty() ||
                            criterion.toUtf8().size() > 2000)))
            return refused("invalid_payload",
                           "Accept each finding, or hand it to another task with a criterion.");
        request.resolutions.append({.id = closure.id,
                                    .status = closure.status,
                                    .reason = QStringLiteral("owner_closed"),
                                    .task = handedOver ? closure.task : QString(),
                                    .criterion = handedOver ? criterion : QString()});
    }
    const bool complete = std::all_of(found->criteria.cbegin(), found->criteria.cend(),
                                      [](const Criterion& c) { return c.met; });
    const bool dependencies =
        std::all_of(found->dependsOn.cbegin(), found->dependsOn.cend(), [team](const QString& id) {
            const Task* t = team->task(id);
            return t && t->state == state::done;
        });
    if (!complete || !dependencies)
        return refused("acceptance_incomplete",
                       QStringLiteral("Mark every criterion of %1 met and finish its "
                                      "dependencies first, or close the task.")
                           .arg(taskId));
    const Member* owner = team->member(found->owner);
    if (!owner || owner->role != role::developer)
        return refused("acceptance_incomplete",
                       QStringLiteral("%1 has no developer to merge it. Assign it first, or "
                                      "close the task.")
                           .arg(taskId));
    const Team scope = taskScope(*team, *found);
    const auto dirty = host_->hasUncommittedWork(found->worktree);
    request.head = host_->taskCommit(scope, *found);
    if (!review_policy::revision(request.head) || !dirty || *dirty)
        return refused("stale_revision",
                       QStringLiteral("The checkout of %1 must be readable and clean: ask its "
                                      "owner to commit first.")
                           .arg(taskId));
    return acceptFindings(*team, taskId, request, reason, actor);
}

TeamResult TeamCoordinator::askUserForReviewPass(Team& team, const QString& taskId,
                                                 const QString& head, const QString& reason,
                                                 const QString& actor) {
    const qint64 teamId = team.id;
    const auto waits = [&](const QString& decisionId) {
        return TeamResult{
            .error = TeamError{QStringLiteral("user_decision_required"),
                               QStringLiteral("%1 had the %2 review passes this team allows. The "
                                              "user decides whether it gets one more (%3); the "
                                              "task stays blocked until the answer. Do not ask "
                                              "again and do not look for another way to another "
                                              "round.")
                                   .arg(taskId)
                                   .arg(team.maxRounds)
                                   .arg(decisionId)},
            .teamId = teamId};
    };
    for (const Decision& decision : std::as_const(team.decisions))
        if (decision.kind == decision_kind::reviewPass && decision.taskId == taskId &&
            decision.state == QStringLiteral("open"))
            return waits(decision.id);
    const Team before = team;
    Task* task = team.task(taskId);
    task->headCommit = head;
    const QString question =
        say(team.language,
            QT_TRANSLATE_NOOP("Team", "%1 \"%2\" had its %3 review passes and still has "
                                      "findings. Allow one more pass?"))
            .arg(taskId, task->title)
            .arg(task->round);
    const QStringList choices{
        say(team.language, QT_TRANSLATE_NOOP("Team", "Allow one more review pass")),
        say(team.language, QT_TRANSLATE_NOOP("Team", "No more passes"))};
    const QString id =
        raiseDecision(team, decision_kind::reviewPass, question,
                      say(team.language,
                          QT_TRANSLATE_NOOP("Team", "The team's Max review passes is %1. The "
                                                    "leader asks for another pass (reason: %2). "
                                                    "Without it the task stays blocked for the "
                                                    "leader to close or hand over."))
                          .arg(team.maxRounds)
                          .arg(reason),
                      choices, {}, taskId, actor)
            .id;
    addHistory(*task, actor, QStringLiteral("review_pass_asked"),
               say(team.language,
                   QT_TRANSLATE_NOOP("Team", "The leader asked for a review pass beyond the "
                                             "team's limit; the user decides (%1)."))
                   .arg(id),
               {{QStringLiteral("decision_id"), id},
                {QStringLiteral("reason"), reason},
                {QStringLiteral("after_round"), task->round}});
    if (auto failed = commit(
            team, before, actor,
            {{.kind = QStringLiteral("decision_raised"),
              .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 waits for the user: %2"))
                          .arg(id, question),
              .taskId = taskId,
              .data = {{QStringLiteral("decision_id"), id}}}}))
        return {.error = failed, .teamId = teamId};
    return waits(id);
}

void TeamCoordinator::reviewPassAnswered(Team& team, Task& task, const QString& decisionId,
                                         const bool allowed, QList<Update>& updates) {
    if (task.state != state::blocked || task.reviewBlock != QStringLiteral("round_limit"))
        return;
    if (!allowed) {
        task.question =
            say(team.language,
                QT_TRANSLATE_NOOP("Team", "The user allowed no further review pass (%1). Close "
                                          "the task, hand it over, or leave it blocked."))
                .arg(decisionId);
        addHistory(task, QStringLiteral("user"), QStringLiteral("review_pass_declined"),
                   task.question, {{QStringLiteral("decision_id"), decisionId}});
        return;
    }
    // The pass is bound to the commit the reviewer will read, as the leader's own grant is.
    if (const QString head = host_->taskCommit(taskScope(team, task), task); !head.isEmpty())
        task.headCommit = head;
    task.arbitratedRound = task.round + 1;
    task.arbitrationHead = task.headCommit;
    task.question.clear();
    task.resumeState.clear();
    addHistory(task, QStringLiteral("user"), QStringLiteral("review_arbitrated"),
               say(team.language,
                   QT_TRANSLATE_NOOP("Team", "The user allowed one further independent review.")),
               {{QStringLiteral("action"), QStringLiteral("request_review")},
                {QStringLiteral("actor"), QStringLiteral("user")},
                {QStringLiteral("decision_id"), decisionId},
                {QStringLiteral("revision"), task.headCommit},
                {QStringLiteral("after_round"), task.round},
                {QStringLiteral("authorized_round"), task.arbitratedRound},
                {QStringLiteral("at"), nowIso()}});
    applyMove(team, task, state::inReview, QStringLiteral("user"),
              say(team.language, QT_TRANSLATE_NOOP("Team", "%1 answered")).arg(decisionId),
              updates);
}

} // namespace faifocode::daemon::teams
