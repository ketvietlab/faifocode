#include "teams/TeamRemoteView.h"
#include "teams/LeaderHandover.h"

#include "SidebarRepository.h"
#include "teams/Team.h"
#include "teams/TeamRules.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace faifocode::daemon::teams::remote {
namespace {

// At most `characters`, never half a surrogate pair.
QString cut(const QString& text, const qsizetype characters) {
    if (text.size() <= characters)
        return text;
    qsizetype keep = characters;
    if (keep > 0 && text.at(keep - 1).isHighSurrogate())
        --keep;
    return text.left(keep);
}

// At most `bytes` of UTF-8, cut on a character.
QString cutBytes(const QString& text, const qsizetype bytes) {
    QString result = text;
    while (result.toUtf8().size() > bytes)
        result = cut(result, result.size() - 1);
    return result;
}

QJsonArray cutAll(const QJsonArray& values, const qsizetype characters) {
    QJsonArray result;
    for (const QJsonValue& value : values)
        result.append(cut(value.toString(), characters));
    return result;
}

QJsonObject member(const QJsonObject& team, const QString& sessionId) {
    for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray())
        if (value.toObject().value(QStringLiteral("session_id")).toString() == sessionId)
            return value.toObject();
    return {};
}

QJsonObject task(const QJsonObject& team, const QString& taskId) {
    for (const QJsonValue& value : team.value(QStringLiteral("tasks")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == taskId)
            return value.toObject();
    return {};
}

// An actor of an Update or of a history entry: a member, the user or the daemon.
QJsonObject actor(const QJsonObject& team, const QString& id) {
    if (id == QStringLiteral("user"))
        return {{QStringLiteral("role"), QStringLiteral("user")}};
    const QJsonObject found = member(team, id);
    if (found.isEmpty())
        return {{QStringLiteral("role"), QStringLiteral("daemon")}};
    return {{QStringLiteral("role"), found.value(QStringLiteral("role"))},
            {QStringLiteral("number"), found.value(QStringLiteral("number")).toString()},
            {QStringLiteral("session_id"), id}};
}

// Audit actors may have left the team. Unknown identities are not attributed to the daemon
// and their unrecognized strings (which may be legacy paths) do not cross the projection.
QJsonObject auditActor(const QJsonObject& team, const QString& id) {
    if (id == QStringLiteral("daemon") || id == QStringLiteral("user") ||
        !member(team, id).isEmpty())
        return actor(team, id);
    return {{QStringLiteral("role"), QStringLiteral("unknown")}};
}

QJsonObject reviewMetadata(const QJsonObject& entry) {
    const QString kind = entry.value(QStringLiteral("kind")).toString();
    const QJsonObject data = entry.value(QStringLiteral("data")).toObject();
    QJsonObject result;
    if (kind == QStringLiteral("review") || kind == QStringLiteral("verdict") ||
        kind == QStringLiteral("review_interrupted") || kind == QStringLiteral("review_tampered")) {
        const auto round = data.value(QStringLiteral("round"));
        if (round.isDouble() && round.toInt(-1) >= 1 && round.toInt() <= 1000000 &&
            round.toDouble() == round.toInt())
            result.insert(QStringLiteral("round"), round);
    }
    if (kind == QStringLiteral("review_interrupted") || kind == QStringLiteral("review_tampered")) {
        if (data.value(QStringLiteral("content_round_counted")).isBool())
            result.insert(QStringLiteral("content_round_counted"),
                          data.value(QStringLiteral("content_round_counted")));
        // Expose the availability classification, never paths or source snapshots.
        for (const auto& value : data.value(QStringLiteral("changes")).toArray()) {
            const auto change = value.toObject();
            if (change.value(QStringLiteral("field")) == QStringLiteral("worktree") &&
                (change.value(QStringLiteral("before")) == QStringLiteral("unreadable") ||
                 change.value(QStringLiteral("after")) == QStringLiteral("unreadable")))
                result.insert(QStringLiteral("source_unavailable"), true);
        }
    }
    if (kind == QStringLiteral("state")) {
        const QSet<QString> states{state::todo,  state::inProgress, state::inReview,
                                   state::ready, state::blocked,    state::done};
        for (const auto& key : {QStringLiteral("from"), QStringLiteral("to")})
            if (states.contains(data.value(key).toString()))
                result.insert(key, data.value(key));
    }
    return result;
}

QString memberState(const QJsonObject& entry, const QJsonObject& team) {
    if (!entry.value(QStringLiteral("idle")).toBool(true))
        return QStringLiteral("working");
    bool review = false;
    const QString sessionId = entry.value(QStringLiteral("session_id")).toString();
    for (const QJsonValue& value : team.value(QStringLiteral("tasks")).toArray()) {
        const QJsonObject own = value.toObject();
        if (own.value(QStringLiteral("owner")).toString() != sessionId)
            continue;
        const QString state = own.value(QStringLiteral("state")).toString();
        if (state == state::blocked)
            return QStringLiteral("blocked");
        review = review || state == state::inReview;
    }
    return review ? QStringLiteral("waiting_for_review") : QStringLiteral("idle");
}

// The task the member's state speaks about, or empty. `task` keeps meaning the one in
// progress only, which a phone that shipped before reads.
QString statusTask(const QJsonObject& entry, const QJsonObject& team, const QString& memberState) {
    const QString role = entry.value(QStringLiteral("role")).toString();
    const QString sessionId = entry.value(QStringLiteral("session_id")).toString();
    if (role == role::reviewer) {
        // Each reviewer's own slot; a queued task is nobody's status yet.
        for (const QJsonValue& value : team.value(QStringLiteral("reviews")).toArray()) {
            const QJsonObject slot = value.toObject();
            if (slot.value(QStringLiteral("reviewer")).toString() == sessionId)
                return slot.value(QStringLiteral("reviewing")).toString();
        }
        return {};
    }
    if (role != role::developer)
        return {};
    if (const QString current = entry.value(QStringLiteral("current_task")).toString();
        !current.isEmpty())
        return current;
    const QString wanted = memberState == QStringLiteral("blocked") ? QString(state::blocked)
                           : memberState == QStringLiteral("waiting_for_review")
                               ? QString(state::inReview)
                               : QString{};
    if (wanted.isEmpty())
        return {};
    for (const QJsonValue& value : team.value(QStringLiteral("tasks")).toArray()) {
        const QJsonObject own = value.toObject();
        if (own.value(QStringLiteral("owner")).toString() == sessionId &&
            own.value(QStringLiteral("state")).toString() == wanted)
            return own.value(QStringLiteral("id")).toString();
    }
    return {};
}

QJsonObject phoneMember(const QJsonObject& entry, const QJsonObject& team) {
    const QString role = entry.value(QStringLiteral("role")).toString();
    const QString current = entry.value(QStringLiteral("current_task")).toString();
    const QJsonObject now = current.isEmpty() ? QJsonObject{} : task(team, current);
    const QString activity = memberState(entry, team);
    QJsonObject json{
        {QStringLiteral("session_id"), entry.value(QStringLiteral("session_id"))},
        {QStringLiteral("session_generation"),
         entry.value(QStringLiteral("session_generation")).toInteger(1)},
        {QStringLiteral("number"), entry.value(QStringLiteral("number")).toString()},
        {QStringLiteral("title"), entry.value(QStringLiteral("title"))
                                      .toString(entry.value(QStringLiteral("name")).toString())},
        {QStringLiteral("role"), role},
        {QStringLiteral("context_limit_tokens"),
         entry.value(QStringLiteral("context_limit_tokens")).toInt()},
        {QStringLiteral("state"), activity},
        {QStringLiteral("status_task"), statusTask(entry, team, activity)},
        {QStringLiteral("now"),
         now.isEmpty() ? QJsonValue(QJsonValue::Null)
                       : QJsonObject{{QStringLiteral("task_id"), current},
                                     {QStringLiteral("title"),
                                      cut(now.value(QStringLiteral("title")).toString(), 200)}}},
        {QStringLiteral("agent"),
         QJsonObject{{QStringLiteral("provider"), entry.value(QStringLiteral("provider"))},
                     {QStringLiteral("model"), entry.value(QStringLiteral("model"))},
                     {QStringLiteral("effort"), entry.value(QStringLiteral("effort"))}}},
        {QStringLiteral("changed_revision"),
         team.value(QStringLiteral("members_revision")).toInteger()}};
    // T-10: a lane is only a name; `paths` is no longer sent (it was optional for phones).
    if (role == role::developer)
        json.insert(QStringLiteral("lane"), entry.value(QStringLiteral("lane")).toString());
    // T-2: the agent the member moves to when its next turn starts.
    if (const QJsonObject pending = entry.value(QStringLiteral("pending_switch")).toObject();
        !pending.isEmpty())
        json.insert(
            QStringLiteral("pending_switch"),
            QJsonObject{{QStringLiteral("provider"), pending.value(QStringLiteral("provider"))},
                        {QStringLiteral("model"), pending.value(QStringLiteral("model"))},
                        {QStringLiteral("effort"), pending.value(QStringLiteral("effort"))}});
    return json;
}

QString openDecisionOf(const QJsonObject& team, const QString& taskId) {
    for (const QJsonValue& value : team.value(QStringLiteral("decisions")).toArray()) {
        const QJsonObject decision = value.toObject();
        if (decision.value(QStringLiteral("state")).toString() == QStringLiteral("open") &&
            decision.value(QStringLiteral("task_id")).toString() == taskId)
            return decision.value(QStringLiteral("id")).toString();
    }
    return {};
}

QJsonObject phoneTask(const QJsonObject& local, const QJsonObject& team, const Ids& ids,
                      const bool detail = false) {
    const QString worktree = local.value(QStringLiteral("worktree")).toString();
    QJsonObject result{
        {QStringLiteral("id"), local.value(QStringLiteral("id"))},
        {QStringLiteral("title"), cut(local.value(QStringLiteral("title")).toString(), 200)},
        {QStringLiteral("state"), local.value(QStringLiteral("state"))},
        {QStringLiteral("owner"), local.value(QStringLiteral("owner")).toString()},
        {QStringLiteral("lane"), local.value(QStringLiteral("lane")).toString()},
        {QStringLiteral("depends_on"), local.value(QStringLiteral("depends_on")).toArray()},
        {QStringLiteral("criteria_total"),
         local.value(QStringLiteral("criteria")).toArray().size()},
        {QStringLiteral("criteria_met"), local.value(QStringLiteral("criteria_met")).toInt()},
        {QStringLiteral("round"), local.value(QStringLiteral("round")).toInt()},
        {QStringLiteral("pull_request"),
         cut(local.value(QStringLiteral("pull_request")).toString(), 500)},
        {QStringLiteral("branch"), local.value(QStringLiteral("branch")).toString()},
        {QStringLiteral("worktree_id"),
         worktree.isEmpty() || !ids.worktree ? QString{} : ids.worktree(worktree)},
        {QStringLiteral("assignment_held"),
         local.value(QStringLiteral("assignment_held")).toBool()},
        // T-10: there is no check outside a lane any more. Phones that shipped before read
        // this field as required, so it stays, always 0.
        {QStringLiteral("outside_lane_total"), 0},
        {QStringLiteral("decision_id"),
         openDecisionOf(team, local.value(QStringLiteral("id")).toString())},
        {QStringLiteral("changed_revision"), local.value(QStringLiteral("changed_revision"))}};
    const auto planningRound = local.value("planning_round");
    if (planningRound.toInteger() > 0)
        result.insert("planning_round", planningRound);
    // Only the versioned audit model crosses the projection. It conveys no
    // permission and does not replace the task's actual state/reviewer history.
    if (const auto decision = risk::fromJson(local.value(QStringLiteral("routing_decision")))) {
        result.insert(QStringLiteral("routing_decision"), risk::toJson(*decision));
        result.insert(QStringLiteral("conclusion_source"), QStringLiteral("leader_policy"));
        result.insert(QStringLiteral("routing_status"), QStringLiteral("historical"));
    }
    // Optional read-only audit details. Legacy records keep their existing shape.
    const QString reviewer = local.value(QStringLiteral("reviewer")).toString();
    if (!reviewer.isEmpty() && !member(team, reviewer).isEmpty())
        result.insert(QStringLiteral("reviewer"), reviewer);
    const QString head = local.value(QStringLiteral("head_commit")).toString();
    if (review_policy::revision(head))
        result.insert(QStringLiteral("head_commit"), head);
    const QString block = local.value(QStringLiteral("review_block")).toString();
    if (block == QStringLiteral("review_interrupted") ||
        block == QStringLiteral("review_tampered") || block == QStringLiteral("round_limit") ||
        block == QStringLiteral("no_verdict"))
        result.insert(QStringLiteral("review_block"), block);
    const auto limit = local.value(QStringLiteral("round_limit"));
    if (limit.isDouble() && limit.toInt(-1) > 0 && limit.toInt() <= 1000000 &&
        limit.toDouble() == limit.toInt())
        result.insert(QStringLiteral("round_limit"), limit);
    if (const auto findings =
            review_policy::fromJson(local.value(QStringLiteral("review_findings")))) {
        auto record = review_policy::toJson(*findings);
        record.insert(QStringLiteral("reviewer"), auditActor(team, findings->reviewer));
        if (!detail) {
            // Findings can contain bounded but substantial evidence/closure text. Keep the
            // directory-sized summary compact; the task sheet fetches the validated record.
            record.remove(QStringLiteral("findings"));
            record.insert(QStringLiteral("summary_only"), true);
            record.insert(QStringLiteral("finding_total"), qsizetype(findings->findings.size()));
            result.insert(QStringLiteral("review_findings"), record);
            return result;
        }
        QJsonArray rows;
        for (const auto& value : record.value(QStringLiteral("findings")).toArray()) {
            auto row = value.toObject();
            if (!row.value(QStringLiteral("actor")).toString().isEmpty())
                row.insert(QStringLiteral("actor"),
                           auditActor(team, row.value(QStringLiteral("actor")).toString()));
            const QString owner = row.value(QStringLiteral("owner")).toString();
            if (!owner.isEmpty() && !review_policy::code(owner) && member(team, owner).isEmpty())
                row.insert(QStringLiteral("owner"),
                           QJsonObject{{QStringLiteral("role"), QStringLiteral("unknown")}});
            rows.append(row);
        }
        record.insert(QStringLiteral("findings"), rows);
        result.insert(QStringLiteral("review_findings"), record);
    } else if (local.contains(QStringLiteral("review_findings"))) {
        // An unknown record is visibly unresolved, not silently treated as no findings.
        result.insert(
            QStringLiteral("review_findings"),
            QJsonObject{
                {QStringLiteral("version"), 1},
                {QStringLiteral("legacy"), true},
                {QStringLiteral("revision"), QString{}},
                {QStringLiteral("reviewer"),
                 QJsonObject{{QStringLiteral("role"), QStringLiteral("unknown")}}},
                {QStringLiteral("round"), qMax(1, local.value(QStringLiteral("round")).toInt())},
                {QStringLiteral("findings"), QJsonArray{}}});
    }
    return result;
}

QJsonObject phoneDecision(const QJsonObject& local, const QJsonObject& team) {
    const QJsonObject raiser = member(team, local.value(QStringLiteral("raised_by")).toString());
    const QJsonObject raisedBy =
        raiser.value(QStringLiteral("role")).toString() == role::leader
            ? QJsonObject{{QStringLiteral("role"), role::leader},
                          {QStringLiteral("number"),
                           raiser.value(QStringLiteral("number")).toString()}}
            : QJsonObject{{QStringLiteral("role"), QStringLiteral("daemon")}};
    // Where the answer goes, as TeamCoordinator::answerDecisions sends it: only the owner of a
    // task that goes on with it, or else the leader and the owner of the task.
    const QString taskId = local.value(QStringLiteral("task_id")).toString();
    const QJsonObject about = taskId.isEmpty() ? QJsonObject{} : task(team, taskId);
    const QJsonObject owner = about.isEmpty()
                                  ? QJsonObject{}
                                  : member(team, about.value(QStringLiteral("owner")).toString());
    const QString taskState = about.value(QStringLiteral("state")).toString();
    const QString resumes = about.value(QStringLiteral("resume_state")).toString();
    const bool onlyOwner =
        local.value(QStringLiteral("kind")).toString() == QStringLiteral("question") &&
        !owner.value(QStringLiteral("session_id")).toString().isEmpty() &&
        owner.value(QStringLiteral("role")).toString() != role::leader &&
        (taskState == state::inProgress ||
         (taskState == state::blocked && (resumes.isEmpty() || resumes == state::inProgress)));
    QJsonArray deliversTo;
    QSet<QString> named;
    const auto deliver = [&](const QJsonObject& entry) {
        const QString sessionId = entry.value(QStringLiteral("session_id")).toString();
        if (sessionId.isEmpty() || named.contains(sessionId))
            return;
        named.insert(sessionId);
        deliversTo.append(QJsonObject{
            {QStringLiteral("role"), entry.value(QStringLiteral("role"))},
            {QStringLiteral("session_id"), sessionId},
            {QStringLiteral("number"), entry.value(QStringLiteral("number")).toString()}});
    };
    for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray())
        if (!onlyOwner && value.toObject().value(QStringLiteral("role")).toString() == role::leader)
            deliver(value.toObject());
    deliver(owner);
    const QString recommended = local.value(QStringLiteral("recommended")).toString();
    return {
        {QStringLiteral("id"), local.value(QStringLiteral("id"))},
        {QStringLiteral("kind"), local.value(QStringLiteral("kind"))},
        {QStringLiteral("question"), cut(local.value(QStringLiteral("question")).toString(), 1000)},
        {QStringLiteral("context"), cut(local.value(QStringLiteral("context")).toString(), 4000)},
        {QStringLiteral("choices"), cutAll(local.value(QStringLiteral("choices")).toArray(), 200)},
        {QStringLiteral("recommended"),
         recommended.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(cut(recommended, 200))},
        {QStringLiteral("task_id"), taskId},
        {QStringLiteral("raised_by"), raisedBy},
        {QStringLiteral("raised_at"), local.value(QStringLiteral("raised_at"))},
        {QStringLiteral("state"), local.value(QStringLiteral("state"))},
        {QStringLiteral("answer"), local.value(QStringLiteral("answer")).toString()},
        {QStringLiteral("answered_at"), local.value(QStringLiteral("answered_at")).toString()},
        {QStringLiteral("delivers_to"), deliversTo},
        {QStringLiteral("changed_revision"), local.value(QStringLiteral("changed_revision"))}};
}

qsizetype size(const QJsonObject& json) {
    return QJsonDocument(json).toJson(QJsonDocument::Compact).size();
}

} // namespace

bool isWarning(const QJsonObject& update) {
    static const QSet<QString> kinds{
        QStringLiteral("blocked"), QStringLiteral("round_limit"),
        // "outside_lane": only in Updates written before T-10 removed the lane check.
        QStringLiteral("outside_lane"), QStringLiteral("merged_unreviewed"),
        QStringLiteral("stalled"), QStringLiteral("message_failed"),
        QStringLiteral("merge_waiting"), QStringLiteral("review_tampered")};
    const QString kind = update.value(QStringLiteral("kind")).toString();
    return kinds.contains(kind) ||
           (kind == QStringLiteral("state") &&
            update.value(QStringLiteral("data")).toObject().value(QStringLiteral("to")) ==
                state::blocked);
}

std::optional<int> pullRequestNumber(const QString& pullRequest) {
    static const QRegularExpression number(QStringLiteral("(?:/pull/|#)([0-9]{1,9})/?$"));
    const QRegularExpressionMatch match = number.match(pullRequest.trimmed());
    if (!match.hasMatch())
        return std::nullopt;
    return match.captured(1).toInt();
}

QJsonObject directoryEntry(const QJsonObject& team, const Ids& ids) {
    // T-8: what each member does now, so Home shows a working team without its page. A
    // member's state reads the team's tasks; a directory form without them (ADR 0115) still
    // tells a running turn from an idle one.
    QJsonArray members;
    int working = 0;
    for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray()) {
        if (members.size() >= maximumMembers)
            break;
        const QJsonObject entry = value.toObject();
        const QString state = memberState(entry, team);
        working += state == QStringLiteral("working") ? 1 : 0;
        members.append(QJsonObject{
            {QStringLiteral("session_id"), entry.value(QStringLiteral("session_id"))},
            {QStringLiteral("number"), entry.value(QStringLiteral("number")).toString()},
            {QStringLiteral("role"), entry.value(QStringLiteral("role"))},
            {QStringLiteral("state"), state},
            {QStringLiteral("task"), entry.value(QStringLiteral("current_task")).toString()},
            {QStringLiteral("status_task"), statusTask(entry, team, state)},
            {QStringLiteral("context_limit_tokens"),
             entry.value(QStringLiteral("context_limit_tokens")).toInt()}});
    }
    const QString repository = team.value(QStringLiteral("repository")).toString();
    QJsonObject json{
        {QStringLiteral("id"), team.value(QStringLiteral("id"))},
        {QStringLiteral("revision"), team.value(QStringLiteral("revision"))},
        {QStringLiteral("repository_id"), ids.repository ? ids.repository(repository) : QString{}},
        {QStringLiteral("name"), cutBytes(team.value(QStringLiteral("name")).toString(), 120)},
        {QStringLiteral("paused"), team.value(QStringLiteral("paused")).toBool()},
        {QStringLiteral("paused_reason"), team.value(QStringLiteral("paused_reason")).toString()},
        {QStringLiteral("open_decisions"), team.value(QStringLiteral("open_decisions")).toInt()},
        {QStringLiteral("tasks_total"),
         team.value(QStringLiteral("tasks_total"))
             .toInt(int(team.value(QStringLiteral("tasks")).toArray().size()))},
        {QStringLiteral("tasks_done"), team.value(QStringLiteral("tasks_done")).toInt()},
        {QStringLiteral("members"), members},
        {QStringLiteral("working"), working}};
    if (team.contains("planning_view"))
        json.insert("planning", team.value("planning_view"));
    const auto placement = team.value(QStringLiteral("sidebar_repository"));
    if (ids.sidebarRepository) {
        const auto id = ids.sidebarRepository(teamSidebarRepository(team));
        if (placement.isString() || id != json.value(QStringLiteral("repository_id")).toString())
            json.insert(QStringLiteral("sidebar_repository_id"), id);
    } else if (placement.isString()) {
        const auto path = teamSidebarRepository(team);
        json.insert(QStringLiteral("sidebar_repository_id"),
                    !path.isEmpty() && ids.repository ? ids.repository(path) : QString{});
    }
    if (team.contains(QStringLiteral("start_at")))
        json.insert(QStringLiteral("start_at"), team.value(QStringLiteral("start_at")));
    if (team.contains(QStringLiteral("status")))
        json.insert(QStringLiteral("status"), team.value(QStringLiteral("status")));
    return json;
}

QJsonObject withPhoneBudget(QJsonObject json) {
    const QString key = QStringLiteral("turn_budget");
    if (json.value(key).isDouble() && json.value(key).toInt() == unlimitedTurnBudget) {
        json.insert(key, maximumTurnBudget);
        json.insert(QStringLiteral("turn_budget_unlimited"), true);
    }
    return json;
}

QJsonObject summary(const QJsonObject& team, const Ids& ids) {
    QJsonObject json = directoryEntry(team, ids);
    if (const auto decision = risk::fromJson(team.value(QStringLiteral("last_routing_decision")))) {
        auto record = risk::toJson(*decision);
        if (member(team, decision->actor).isEmpty() && !review_policy::code(decision->actor))
            record.insert(QStringLiteral("actor"), QStringLiteral("unknown"));
        for (const auto& key :
             {QStringLiteral("scope_evidence"), QStringLiteral("rollback_evidence")})
            if (!risk::evidenceId(record.value(key).toString()))
                record.insert(key, QString{});
        json.insert(QStringLiteral("last_routing_decision"), record);
    }
    // ADR 2026-12-29: that a draft is open, never its text.
    if (const QJsonObject record = team.value(QStringLiteral("leader_handover")).toObject();
        handover::isDraft(record))
        json.insert(QStringLiteral("refresh_handover"), handover::draftView(record));
    json.remove(QStringLiteral("members"));
    // The summary's members carry their state themselves.
    json.remove(QStringLiteral("working"));
    const int budget = team.value(QStringLiteral("turn_budget")).toInt();
    const int used = team.value(QStringLiteral("automatic_turns")).toInt();
    json.insert(QStringLiteral("goal"),
                cut(team.value(QStringLiteral("goal")).toString(), rules::maximumGoalCharacters));
    json.insert(QStringLiteral("integration_branch"),
                team.value(QStringLiteral("integration_branch")).toString());
    json.insert(QStringLiteral("merge_policy"), team.value(QStringLiteral("merge_policy")));
    json.insert(QStringLiteral("leader_writes_requirements"),
                team.value(QStringLiteral("leader_writes_requirements")).toBool(true));
    json.insert(QStringLiteral("execution_policy"), team.value(QStringLiteral("execution_policy")));
    json.insert(QStringLiteral("provider"), team.value(QStringLiteral("provider")).toString());
    json.insert(QStringLiteral("language"), team.value(QStringLiteral("language")));
    json.insert(QStringLiteral("plan_approved"),
                team.value(QStringLiteral("plan_approved")).toBool());
    json.insert(QStringLiteral("held_count"), team.value(QStringLiteral("held_count")).toInt());
    json.insert(QStringLiteral("turn_budget"), budget);
    json.insert(QStringLiteral("automatic_turns"), used);
    json.insert(QStringLiteral("turns_left"), std::max(0, budget - used));
    if (budget == unlimitedTurnBudget) {
        json = withPhoneBudget(json);
        json.insert(QStringLiteral("turns_left"), maximumTurnBudget);
    }
    // T-53: the review passes per PR, read-only on the phone (the desktop changes it).
    // The phone's contract takes one to five, so Unlimited is sent as five.
    const int rounds = team.value(QStringLiteral("max_rounds")).toInt();
    json.insert(QStringLiteral("max_rounds"),
                rounds == unlimitedReviewRounds ? maximumReviewRounds : rounds);
    // T-23: "reviewing" and "queued" stay as they were for one reviewer; "reviewers" adds what
    // each reviewer reviews and has queued, in the order they joined.
    QJsonArray reviewers;
    for (const QJsonValue& value : team.value(QStringLiteral("reviews")).toArray()) {
        const QJsonObject slot = value.toObject();
        reviewers.append(QJsonObject{
            {QStringLiteral("session_id"), slot.value(QStringLiteral("reviewer")).toString()},
            {QStringLiteral("reviewing"), slot.value(QStringLiteral("reviewing")).toString()},
            {QStringLiteral("queued"), slot.value(QStringLiteral("queue")).toArray()}});
    }
    json.insert(
        QStringLiteral("review"),
        QJsonObject{
            {QStringLiteral("reviewing"), team.value(QStringLiteral("reviewing")).toString()},
            {QStringLiteral("queued"), team.value(QStringLiteral("review_queue")).toArray()},
            {QStringLiteral("reviewers"), reviewers}});
    json.insert(QStringLiteral("decisions_total"),
                team.value(QStringLiteral("decisions_total")).toInt());
    json.insert(QStringLiteral("created_at"), team.value(QStringLiteral("created_at")));
    json.insert(QStringLiteral("changed_at"), team.value(QStringLiteral("changed_at")));

    QJsonArray members;
    for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray())
        if (members.size() < maximumMembers)
            members.append(phoneMember(value.toObject(), team));
    json.insert(QStringLiteral("members"), members);

    // Every task that is not done, then the newest done ones.
    QJsonArray open;
    QJsonArray done;
    const QJsonArray localTasks = team.value(QStringLiteral("tasks")).toArray();
    for (const QJsonValue& value : localTasks) {
        const QJsonObject entry = value.toObject();
        (entry.value(QStringLiteral("state")).toString() == state::done ? done : open)
            .append(phoneTask(entry, team, ids));
    }
    QJsonArray tasks;
    for (const QJsonValue& entry : std::as_const(open))
        if (tasks.size() < maximumTasks)
            tasks.append(entry);
    for (qsizetype index = done.size() - 1; index >= 0 && tasks.size() < maximumTasks; --index)
        tasks.append(done.at(index));
    json.insert(QStringLiteral("tasks"), tasks);

    // The open decisions, then the newest answered or withdrawn ones.
    QJsonArray openDecisions;
    QJsonArray closedDecisions;
    const QJsonArray localDecisions = team.value(QStringLiteral("decisions")).toArray();
    for (qsizetype index = localDecisions.size() - 1; index >= 0; --index) {
        const QJsonObject entry = localDecisions.at(index).toObject();
        const bool isOpen =
            entry.value(QStringLiteral("state")).toString() == QStringLiteral("open");
        QJsonArray& list = isOpen ? openDecisions : closedDecisions;
        if (list.size() < (isOpen ? maximumOpenDecisions : maximumClosedDecisions))
            list.append(phoneDecision(entry, team));
    }
    QJsonArray decisions = openDecisions;
    for (const QJsonValue& entry : std::as_const(closedDecisions))
        decisions.append(entry);
    json.insert(QStringLiteral("decisions"), decisions);
    return json;
}

QJsonArray updates(const QJsonArray& local, const QJsonObject& team) {
    QJsonArray result;
    for (const QJsonValue& value : local) {
        const QJsonObject entry = value.toObject();
        const QString taskId = entry.value(QStringLiteral("task_id")).toString();
        const QJsonObject data = entry.value(QStringLiteral("data")).toObject();
        std::optional<int> number =
            pullRequestNumber(data.value(QStringLiteral("pull_request")).toString());
        if (!number && !taskId.isEmpty())
            number = pullRequestNumber(
                task(team, taskId).value(QStringLiteral("pull_request")).toString());
        result.append(QJsonObject{
            {QStringLiteral("id"), entry.value(QStringLiteral("id"))},
            {QStringLiteral("kind"), entry.value(QStringLiteral("kind"))},
            {QStringLiteral("at"), entry.value(QStringLiteral("at"))},
            {QStringLiteral("actor"), actor(team, entry.value(QStringLiteral("actor")).toString())},
            {QStringLiteral("task_id"), taskId},
            {QStringLiteral("pull_request_number"),
             number ? QJsonValue(*number) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("text"), cut(entry.value(QStringLiteral("text")).toString(), 500)},
            {QStringLiteral("actionable"), entry.value(QStringLiteral("actionable")).toBool()},
            {QStringLiteral("warning"), isWarning(entry)}});
    }
    return result;
}

QJsonArray decisions(const QJsonArray& local, const QJsonObject& team) {
    QJsonArray result;
    for (const QJsonValue& value : local)
        result.append(phoneDecision(value.toObject(), team));
    return result;
}

QJsonArray tasks(const QJsonArray& local, const QJsonObject& team, const Ids& ids) {
    QJsonArray result;
    for (const QJsonValue& value : local)
        result.append(phoneTask(value.toObject(), team, ids));
    return result;
}

QJsonObject taskDetail(const QJsonObject& local, const QJsonObject& team, const Ids& ids) {
    QJsonObject json = phoneTask(local, team, ids, true);
    json.insert(QStringLiteral("description"),
                cutBytes(local.value(QStringLiteral("description")).toString(), 16 * 1024));
    QJsonArray criteria;
    for (const QJsonValue& value : local.value(QStringLiteral("criteria")).toArray()) {
        if (criteria.size() >= maximumCriteria)
            break;
        const QJsonObject entry = value.toObject();
        QJsonObject criterion{{QStringLiteral("text"), entry.value(QStringLiteral("text"))},
                              {QStringLiteral("met"), entry.value(QStringLiteral("met"))}};
        // ADR 2026-12-09: additive; a phone that does not read steps shows the flat list.
        if (entry.contains(QStringLiteral("step")))
            criterion.insert(QStringLiteral("step"), entry.value(QStringLiteral("step")));
        criteria.append(criterion);
    }
    json.insert(QStringLiteral("criteria"), criteria);
    if (local.contains(QStringLiteral("steps"))) {
        QJsonArray steps;
        for (const QJsonValue& value : local.value(QStringLiteral("steps")).toArray()) {
            const QJsonObject step = value.toObject();
            steps.append(QJsonObject{
                {QStringLiteral("title"), cut(step.value(QStringLiteral("title")).toString(), 300)},
                {QStringLiteral("kind"), step.value(QStringLiteral("kind")).toString()}});
        }
        json.insert(QStringLiteral("steps"), steps);
        json.insert(QStringLiteral("current_step"),
                    local.value(QStringLiteral("current_step")).toInt(-1));
    }
    // ADR 2026-12-28: only a task of a past round has this.
    if (local.contains(QStringLiteral("archived_round")))
        json.insert(QStringLiteral("archived_round"),
                    local.value(QStringLiteral("archived_round")));
    // T-10: always empty; phones that shipped before read the field as required.
    json.insert(QStringLiteral("outside_lane"), QJsonArray{});
    // The newest change to the criteria, from the whole history the page was read from.
    QString note;
    QJsonArray history;
    const QJsonArray localHistory = local.value(QStringLiteral("history")).toArray();
    for (const QJsonValue& value : localHistory) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("kind")).toString() == QStringLiteral("criteria"))
            note = cut(QStringLiteral("Changed %1: %2")
                           .arg(entry.value(QStringLiteral("at")).toString(),
                                entry.value(QStringLiteral("text")).toString()),
                       500);
        QJsonObject projected{
            {QStringLiteral("at"), entry.value(QStringLiteral("at"))},
            {QStringLiteral("actor"), actor(team, entry.value(QStringLiteral("actor")).toString())},
            {QStringLiteral("kind"), entry.value(QStringLiteral("kind"))},
            {QStringLiteral("text"), cut(entry.value(QStringLiteral("text")).toString(), 2000)}};
        const auto metadata = reviewMetadata(entry);
        if (!metadata.isEmpty())
            projected.insert(QStringLiteral("data"), metadata);
        history.append(projected);
    }
    if (local.contains(QStringLiteral("criteria_note")))
        note = local.value(QStringLiteral("criteria_note")).toString();
    json.insert(QStringLiteral("criteria_note"), note);
    json.insert(QStringLiteral("history"), history);
    return json;
}

std::optional<QJsonObject> bounded(QJsonObject result) {
    if (size(result) <= maximumResultBytes)
        return result;
    QJsonObject team = result.value(QStringLiteral("team")).toObject();
    const auto shed = [&](const QString& part, const auto& keep) {
        if (part == QStringLiteral("updates")) {
            if (result.contains(QStringLiteral("updates"))) {
                result.insert(QStringLiteral("updates"), QJsonArray{});
                result.insert(QStringLiteral("updates_truncated"), true);
            }
        } else {
            QJsonArray kept;
            bool dropped = false;
            for (const QJsonValue& value : team.value(part).toArray()) {
                if (keep(value.toObject()))
                    kept.append(value);
                else
                    dropped = true;
            }
            team.insert(part, kept);
            if (dropped)
                team.insert(part + QStringLiteral("_truncated"), true);
            result.insert(QStringLiteral("team"), team);
        }
        return size(result) <= maximumResultBytes;
    };
    const auto open = [](const QJsonObject& decision) {
        return decision.value(QStringLiteral("state")).toString() == QStringLiteral("open");
    };
    const auto notDone = [](const QJsonObject& entry) {
        return entry.value(QStringLiteral("state")).toString() != state::done;
    };
    if (shed(QStringLiteral("decisions"), open) || shed(QStringLiteral("updates"), open) ||
        shed(QStringLiteral("tasks"), notDone))
        return result;
    return std::nullopt;
}

} // namespace faifocode::daemon::teams::remote
