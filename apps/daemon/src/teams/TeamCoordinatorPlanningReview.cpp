#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

using planning::State;

TeamResult refusal(const QString& code, const QString& message) {
    return {.error = TeamError{code, message}};
}

TeamResult conflict(const QString& message) { return refusal("planning_conflict", message); }

QString fingerprint(QJsonObject input) {
    input.remove("team_id");
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(input).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

bool fullObjectId(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    return pattern.match(value).hasMatch();
}

} // namespace

TeamResult TeamCoordinator::planningAction(const qint64 teamId, const QString& action,
                                           const QJsonObject& payload, const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return refusal("team_not_found", "The team no longer exists.");
    const auto role = actorRole(*team, actor);
    const bool owner = role == QStringLiteral("user");
    const bool leader = role == role::leader;
    const bool allowed =
        (owner && (action == "scope" || action == "impact" || action == "merge")) ||
        (leader && action == "present");
    if (!allowed)
        return refusal("forbidden", "This actor cannot take that Planning action.");

    const auto roundId = payload.value("round_id").toString();
    const auto expected = payload.value("expected_revision").toInteger(-1);
    const auto request = payload.value("request_id").toString();
    if (roundId.isEmpty() || expected < 0 || request.isEmpty() || request.size() > 128 ||
        request != request.trimmed() || payload.contains("actor"))
        return refusal("invalid_payload", "Supply the round ID, exact revision and request ID.");
    if (const auto* active = team->activePlanningRound();
        action == "merge" && active && active->id == roundId && !active->mergeBlock.isEmpty()) {
        if (active->mergeBlock.value("host_state") == "merged")
            return refusal("planning_merge_target_changed", active->mergeError);
    }
    const auto hash = fingerprint(payload);
    for (const auto& round : team->planningRounds) {
        if (round.id != roundId)
            continue;
        for (const auto& record : round.actionReceipts) {
            const auto item = record.toObject();
            if (item.value("actor") != actor || item.value("action") != action ||
                item.value("request_id") != request)
                continue;
            if (item.value("fingerprint") != hash)
                return conflict("The request ID was already used.");
            return {.teamId = teamId};
        }
        break;
    }
    const auto* active = team->activePlanningRound();
    if (!active && !team->planning && action == "impact")
        active = team->lastMergedPlan();
    if (!active || active->id != roundId || active->revision != expected)
        return refusal("stale_revision", "The Planning round or revision changed.");
    if (active->commit.isEmpty())
        return conflict("The leader has not committed the plan for this revision.");
    const bool mergedImpact = active->state == State::merged;
    const Team before = *team;
    auto& round = team->planningRounds.last();
    QString event;
    QString message;
    QJsonObject audit{{"round_id", round.id}, {"revision", round.revision}, {"head", round.commit}};
    if (action == "present") {
        if (round.state != State::draft)
            return conflict("Only a current draft can be presented for owner scope.");
        const auto affected = payload.value("affected_tasks");
        const auto list = affected.toArray();
        if ((!affected.isUndefined() && !affected.isArray()) || list.size() > 32)
            return refusal("invalid_payload", "List at most 32 affected running tasks.");
        QJsonObject impacts;
        for (const auto& value : list) {
            const auto id = value.toString();
            if (!round.continuingTasks.contains(id) || impacts.contains(id))
                return refusal("invalid_payload",
                               "Affected tasks must be distinct running tasks from this round.");
            impacts.insert(id, QStringLiteral("pending"));
        }
        planning::invalidateReview(round);
        round.impacts = impacts;
        round.state = State::waitingOwner;
        event = QStringLiteral("planning_presented");
        message = QStringLiteral("Plan revision presented for owner scope.");
        audit.insert("impacts", impacts);
    } else if (action == "scope") {
        const auto approved = payload.value("approved");
        if (!approved.isBool())
            return refusal("invalid_payload", "Approved must be a boolean.");
        if (round.state == State::merging || round.state == State::draft ||
            round.state == State::empty)
            return conflict("The plan is not available for an owner scope decision.");
        if (approved.toBool() && round.state != State::waitingOwner)
            return conflict("The current revision is not waiting for owner scope.");
        if (!approved.toBool()) {
            const auto priorImpacts = round.impacts;
            planning::invalidateReview(round);
            for (auto it = priorImpacts.constBegin(); it != priorImpacts.constEnd(); ++it)
                round.impacts.insert(it.key(), QStringLiteral("pending"));
            round.state = State::waitingOwner;
        } else {
            for (const auto& impact : std::as_const(round.impacts))
                if (impact == QStringLiteral("pending"))
                    return conflict("Decide the impact on each running task before locking scope.");
            round.scopeCommit = round.commit;
            round.state = State::approved;
        }
        event = QStringLiteral("planning_scope");
        audit.insert("approved", approved);
        message = approved.toBool()
                      ? QStringLiteral("The owner locked scope for this plan revision.")
                      : QStringLiteral("The owner withdrew scope for this plan revision.");
    } else if (action == "impact") {
        const auto id = payload.value("task_id").toString();
        const auto decision = payload.value("decision").toString();
        if (id.isEmpty() || (decision != "keep" && decision != "apply"))
            return refusal("invalid_payload",
                           "Supply the impacted task and a keep or apply decision.");
        const bool merged = round.state == State::merged;
        if (merged) {
            const auto* task = std::as_const(*team).task(id);
            if (!task || !team->canDecideMergedImpact(*task, round))
                return conflict(
                    "This merged revision does not await an impact decision for that task.");
        } else if (round.state == State::waitingOwner && round.impacts.contains(id)) {
            round.scopeCommit.clear();
        } else {
            return conflict("This revision does not await that running task's impact decision.");
        }
        round.impacts.insert(id, decision);
        if (merged && decision == "apply") {
            if (const auto* leader = team->memberWithRole(role::leader))
                enqueuePlanningWake(
                    *team,
                    {.teamId = teamId,
                     .teamName = team->name,
                     .toSession = leader->sessionId,
                     .kind = QStringLiteral("team"),
                     .body = QStringLiteral(
                                 "The owner approved applying Planning round %1, revision %2 "
                                 "to existing task %3. Use its plan reference when updating "
                                 "scope. Preserve its current assignment and state.")
                                 .arg(round.id)
                                 .arg(round.revision)
                                 .arg(id),
                     .id = QUuid::createUuid().toString(QUuid::WithoutBraces)});
            audit.insert("task_id", id);
            audit.insert("decision", decision);
            event = QStringLiteral("planning_impact");
            message = QStringLiteral("The owner recorded a running task scope decision.");
        } else if (action == "merge") {
            if ((round.state != State::approved && round.state != State::mergeFailed &&
                 round.state != State::merging) ||
                !planning::approved(round))
                return conflict("Lock the scope of the current revision before finalizing it.");
            if (round.repositoryId.isEmpty())
                return conflict(
                    "The leader must prepare a matching hosted origin before finalization.");
            round.state = State::merging;
            if (round.mergeBlock.isEmpty())
                round.mergeError.clear();
            event = QStringLiteral("planning_merge_requested");
            message = QStringLiteral("Checking merge for the approved plan pull request.");
        }

        round.actionReceipts.append(QJsonObject{
            {"action", action}, {"actor", actor}, {"request_id", request}, {"fingerprint", hash}});
        while (round.actionReceipts.size() > 64)
            round.actionReceipts.removeFirst();
        if (const auto failed = commit(*team, before, actor,
                                       {{.kind = event, .text = message, .data = audit}}, true))
            return {.error = failed};
        if (mergedImpact)
            scheduleOutbox();
        return {.teamId = teamId};
    }

    std::optional<TeamError> TeamCoordinator::beginPlanningMergeSubmission(
        const qint64 teamId, const QString& roundId, const qint64 revision,
        const planning::PullRequest& fact) {
        const auto* current = team(teamId);
        const auto* round = current ? current->activePlanningRound() : nullptr;
        if (!round || round->id != roundId || round->revision != revision ||
            round->state != State::merging || !planning::approved(*round))
            return TeamError{"stale_revision", "The Planning merge no longer applies."};
        if (planningMergeSubmissions_.contains(teamId))
            return TeamError{"planning_conflict", "Wait for the Planning merge to finish."};
        if (round->pullRequest.isEmpty() && fact.head == round->commit &&
            planning::matchesPullRequest(*round, teamId, fact)) {
            auto* live = mutableTeam(teamId);
            const Team before = *live;
            live->planningRounds.last().pullRequest = fact.url;
            if (const auto failed = commit(*live, before, QStringLiteral("daemon"), {}, true))
                return failed;
        }
        planningMergeSubmissions_.insert(teamId);
        return std::nullopt;
    }

    void TeamCoordinator::endPlanningMergeSubmission(const qint64 teamId) {
        planningMergeSubmissions_.remove(teamId);
    }

    TeamResult TeamCoordinator::planningMergeResult(
        const qint64 teamId, const QString& roundId, const qint64 revision,
        const planning::PullRequest& fact, const bool authorized) {
        auto* team = mutableTeam(teamId);
        const auto* active = team ? team->activePlanningRound() : nullptr;
        if (!active || active->id != roundId || active->revision != revision)
            return refusal("stale_revision", "The Planning merge no longer applies.");
        const bool targetChanged =
            fact.url == active->pullRequest && fact.repositoryId == active->repositoryId &&
            !fact.baseBranch.isEmpty() && fact.baseBranch != active->integrationBranch;
        const bool pending = active->state == State::merging;
        const bool currentApproval = planning::approved(*active);
        // A read can reveal a retarget even when local authorization was revoked while awaiting it.
        // Preserve that observation, but never accept a merge without the live grant.
        if ((!pending || (authorized && !currentApproval)) && !targetChanged)
            return refusal("stale_revision", "The Planning merge no longer applies.");
        const Team before = *team;
        auto& round = team->planningRounds.last();
        const bool merged = authorized && pending && currentApproval &&
                            planning::matches(round, teamId, fact) && fact.state == "merged" &&
                            fullObjectId(fact.mergeCommit);
        auto message =
            merged ? QStringLiteral("The host confirmed the approved Planning PR merge.")
                   : QStringLiteral("The approved Planning PR merge is not verified. Retry.");
        QJsonObject audit{{"round_id", roundId},
                          {"pull_request", round.pullRequest},
                          {"expected_base", round.integrationBranch},
                          {"actual_base", fact.baseBranch.left(1024)},
                          {"actual_pull_request", fact.url.left(1024)},
                          {"expected_head", round.commit},
                          {"actual_head", fact.head.left(64)},
                          {"host_state", fact.state.left(32)},
                          {"host_merge_commit", fact.mergeCommit.left(64)},
                          {"merge_requested", fact.mergeRequested}};
        if (targetChanged) {
            const bool mergedElsewhere = fact.state == "merged";
            round.mergeBlock = {{"code", "target_changed"},
                                {"expected_base", round.integrationBranch},
                                {"actual_base", fact.baseBranch.left(1024)},
                                {"pull_request", round.pullRequest},
                                {"host_state", fact.state.left(32)},
                                {"host_merge_commit", fact.mergeCommit.left(64)},
                                {"merge_requested", fact.mergeRequested}};
            message = QStringLiteral("Planning PR target changed from %1 to %2. ")
                          .arg(round.integrationBranch, fact.baseBranch.left(1024));
            message +=
                mergedElsewhere
                    ? QStringLiteral(
                          "The host reports a merge into the wrong branch. Keep Planning "
                          "on hold and investigate the pull request on the host.")
                : fact.mergeRequested
                    ? QStringLiteral(
                          "A merge request was sent. Check the pull request on the host, "
                          "restore its target if still open, then retry as owner or keep waiting.")
                    : QStringLiteral(
                          "No merge request was sent. Restore the target on the host and "
                          "retry as owner, or keep waiting.");
            round.mergeError = message;
        } else if (merged) {
            round.mergeBlock = {};
            round.mergeError.clear();
        } else if (round.mergeBlock.isEmpty()) {
            round.mergeError = fact.error.isEmpty() ? message : fact.error;
        } else {
            message = round.mergeError;
        }
        if (pending)
            round.state = merged ? State::merged : State::mergeFailed;
        round.mergeCommit = merged ? fact.mergeCommit : QString{};
        audit.insert("merge_commit", round.mergeCommit);
        if (merged) {
            team->planning = false;
            team->planApproved = true;
            for (auto& decision : team->decisions) {
                if (decision.kind == "first_plan" && decision.state == "open") {
                    decision.state = QStringLiteral("withdrawn");
                    decision.reason = QStringLiteral("Superseded by the verified Planning merge.");
                    decision.answeredAt = nowIso();
                }
            }
            if (const auto* leader = team->memberWithRole(role::leader))
                enqueuePlanningWake(
                    *team, {.teamId = teamId,
                            .teamName = team->name,
                            .toSession = leader->sessionId,
                            .kind = QStringLiteral("team"),
                            .body = QStringLiteral("Planning round %1, revision %2 merged. "
                                                   "Create or update the agreed tasks with "
                                                   "this plan reference. Existing task scope "
                                                   "changes require the owner's impact "
                                                   "decision on the team board. Wait for the owner "
                                                   "to name the tasks to run. Do not assign "
                                                   "or start them now.")
                                        .arg(round.id)
                                        .arg(round.revision),
                            .id = round.id});
        }
        const auto event = merged          ? QStringLiteral("planning_merged")
                           : targetChanged ? QStringLiteral("planning_merge_target_changed")
                                           : QStringLiteral("planning_merge_failed");
        if (const auto failed = commit(*team, before, QStringLiteral("daemon"),
                                       {{.kind = event, .text = message, .data = audit}}, true))
            return {.error = failed};
        if (merged) {
            if (const auto* leader = team->memberWithRole(role::leader))
                emit leaderIntegrationChanged(leader->sessionId);
            scheduleOutbox();
        }
        return {.teamId = teamId};
    }

} // namespace faifocode::daemon::teams
