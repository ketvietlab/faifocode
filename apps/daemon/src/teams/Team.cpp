#include "teams/Team.h"
#include "teams/LeaderUpdates.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamSteps.h"

#include <QDateTime>
#include <QSet>

#include <algorithm>
#include <limits>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

QJsonArray strings(const QStringList& values) { return QJsonArray::fromStringList(values); }

QStringList stringList(const QJsonValue& value) {
    QStringList result;
    for (const auto& item : value.toArray())
        result.append(item.toString());
    return result;
}

HistoryEntry historyFromJson(const QJsonObject& json) {
    return bounded({.at = json.value(QStringLiteral("at")).toString(),
                    .actor = json.value(QStringLiteral("actor")).toString(),
                    .kind = json.value(QStringLiteral("kind")).toString(),
                    .text = json.value(QStringLiteral("text")).toString(),
                    .data = json.value(QStringLiteral("data")).toObject()});
}

std::optional<ProviderSwitch> providerSwitchFromJson(const QJsonValue& value) {
    const QJsonObject json = value.toObject();
    const QString provider = json.value(QStringLiteral("provider")).toString();
    if (provider.isEmpty())
        return std::nullopt;
    return ProviderSwitch{.provider = provider,
                          .model = json.value(QStringLiteral("model")).toString(),
                          .effort = json.value(QStringLiteral("effort")).toString(),
                          .requestedAt = json.value(QStringLiteral("requested_at")).toString()};
}

Member memberFromJson(const QJsonObject& json) {
    return {.sessionId = json.value(QStringLiteral("session_id")).toString(),
            .role = json.value(QStringLiteral("role")).toString(),
            .name = json.value(QStringLiteral("name")).toString(),
            .lane = json.value(QStringLiteral("lane")).toString(),
            .joinedAt = json.value(QStringLiteral("joined_at")).toString(),
            .pendingSwitch = providerSwitchFromJson(json.value(QStringLiteral("pending_switch"))),
            .pendingPolicy = json.value(QStringLiteral("pending_policy")).toString()};
}

// ADR 0140: a daemon before the leader's team_task_cleanup had an agent turn acknowledge each
// removal and retried by itself. Its `queued` and `agent` records wait for the leader now, like
// `ready`, and what only that daemon used is dropped.
QJsonObject mergedCleanupFromJson(QJsonObject json) {
    const QString state = json.value(QStringLiteral("state")).toString();
    if (state == QStringLiteral("queued") || state == QStringLiteral("agent")) {
        json.insert(QStringLiteral("state"), QStringLiteral("ready"));
        json.remove(QStringLiteral("reason"));
    }
    for (const auto key : {"owner", "generation", "provider", "model", "attempt", "git_attempt",
                           "retry_at", "reconcile_only"})
        json.remove(QLatin1String(key));
    return json;
}

Task taskFromJson(const QJsonObject& json) {
    Task task;
    task.id = json.value(QStringLiteral("id")).toString();
    task.title = json.value(QStringLiteral("title")).toString();
    task.description = json.value(QStringLiteral("description")).toString();
    task.lane = json.value(QStringLiteral("lane")).toString();
    task.dependsOn = stringList(json.value(QStringLiteral("depends_on")));
    for (const auto& value : json.value(QStringLiteral("criteria")).toArray())
        task.criteria.append({.text = value.toObject().value(QStringLiteral("text")).toString(),
                              .met = value.toObject().value(QStringLiteral("met")).toBool(),
                              .step = value.toObject().value(QStringLiteral("step")).toInt(-1)});
    task.steps = steps::fromJson(json.value(QStringLiteral("steps")));
    steps::normalize(task);
    task.owner = json.value(QStringLiteral("owner")).toString();
    task.state = json.value(QStringLiteral("state")).toString(state::todo);
    task.beganWork = json.value(QStringLiteral("began_work")).toBool();
    task.planningRound = json.value(QStringLiteral("planning_round_id")).toString();
    task.planningRevision = json.value(QStringLiteral("planning_revision")).toInteger();
    task.planningRelease = json.value(QStringLiteral("planning_release")).toString();
    task.sddFollowUp = json.value(QStringLiteral("sdd_follow_up")).toObject();
    task.foldedSddFollowUps = json.value(QStringLiteral("folded_sdd_follow_ups")).toArray();
    task.externalWaitQuestion = json.value(QStringLiteral("external_wait_question")).toString();
    task.resumeState = json.value(QStringLiteral("resume_state")).toString();
    task.question = json.value(QStringLiteral("question")).toString();
    task.reviewBlock = json.value(QStringLiteral("review_block")).toString();
    task.branch = json.value(QStringLiteral("branch")).toString();
    task.worktree = json.value(QStringLiteral("worktree")).toString();
    task.baseCommit = json.value(QStringLiteral("base_commit")).toString();
    task.headCommit = json.value(QStringLiteral("head_commit")).toString();
    task.pullRequest = json.value(QStringLiteral("pull_request")).toString();
    task.reviewFindings = review_policy::fromJson(json.value(QStringLiteral("review_findings")));
    if (json.contains(QStringLiteral("review_findings")) && !task.reviewFindings) {
        review_policy::Record unknown;
        unknown.legacy = true;
        unknown.reviewer = QStringLiteral("unknown");
        unknown.round = 1;
        task.reviewFindings = unknown;
    }
    task.routingDecision = risk::fromJson(json.value(QStringLiteral("routing_decision")));
    task.acceptance = completion::fromJson(json.value(QStringLiteral("completion_acceptance")));
    task.mergedWorktreeCleanup =
        mergedCleanupFromJson(json.value(QStringLiteral("merged_worktree_cleanup")).toObject());
    task.workplaces = json.value(QStringLiteral("workplaces")).toArray();
    task.workplacesConfirmed = json.value(QStringLiteral("workplaces_confirmed")).toObject();
    task.workplacesNumbered = json.value(QStringLiteral("workplaces_numbered")).toInt();
    task.workplaceRecords = json.value(QStringLiteral("workplace_records")).toObject();
    if (task.routingDecision && (task.routingDecision->taskId != task.id ||
                                 task.routingDecision->route == risk::Route::LeaderDirect))
        task.routingDecision.reset();
    task.repository = json.value(QStringLiteral("repository")).toString();
    task.integrationBranch = json.value(QStringLiteral("integration_branch")).toString();
    task.branchType = json.value(QStringLiteral("branch_type")).toString();
    task.branchSlug = json.value(QStringLiteral("branch_slug")).toString();
    task.round = json.value(QStringLiteral("round")).toInt();
    task.reviewer = json.value(QStringLiteral("reviewer")).toString();
    task.missingVerdicts = json.value(QStringLiteral("missing_verdicts")).toInt();
    task.roundLimit = json.value(QStringLiteral("round_limit")).toInt();
    task.passLimit = json.value(QStringLiteral("pass_limit")).toInt();
    const auto arbitration = json.value(QStringLiteral("arbitrated_round"));
    const QString arbitrationHead = json.value(QStringLiteral("arbitration_head")).toString();
    if (arbitration.isDouble() && arbitration.toInt() > 0 && arbitration.toInt() <= 1000000 &&
        arbitration.toDouble() == arbitration.toInt() && review_policy::revision(arbitrationHead)) {
        task.arbitratedRound = arbitration.toInt();
        task.arbitrationHead = arbitrationHead;
    }
    task.reviewPlace = json.value(QStringLiteral("review_place")).toString();
    task.reviewComment = json.value(QStringLiteral("review_comment")).toString();
    // T-10: "outside_lane" and "allowed_paths" of an older document are read and dropped.
    task.assignmentHeld = json.value(QStringLiteral("assignment_held")).toBool();
    task.leaderMayMerge = json.value(QStringLiteral("leader_may_merge")).toBool();
    task.mergeOffered = json.value(QStringLiteral("merge_offered")).toBool();
    task.changedRevision = json.value(QStringLiteral("changed_revision")).toInteger();
    for (const auto& value : json.value(QStringLiteral("history")).toArray())
        task.history.append(historyFromJson(value.toObject()));
    return task;
}

Decision decisionFromJson(const QJsonObject& json) {
    return {.id = json.value(QStringLiteral("id")).toString(),
            .kind = json.value(QStringLiteral("kind")).toString(QStringLiteral("question")),
            .question = json.value(QStringLiteral("question")).toString(),
            .context = json.value(QStringLiteral("context")).toString(),
            .choices = stringList(json.value(QStringLiteral("choices"))),
            .recommended = json.value(QStringLiteral("recommended")).toString(),
            .closeChoice = json.value(QStringLiteral("close_choice")).toString(),
            .taskId = json.value(QStringLiteral("task_id")).toString(),
            .raisedBy = json.value(QStringLiteral("raised_by")).toString(),
            .raisedAt = json.value(QStringLiteral("raised_at")).toString(),
            .state = json.value(QStringLiteral("state")).toString(QStringLiteral("open")),
            .answer = json.value(QStringLiteral("answer")).toString(),
            .answeredAt = json.value(QStringLiteral("answered_at")).toString(),
            .reason = json.value(QStringLiteral("reason")).toString(),
            .changedRevision = json.value(QStringLiteral("changed_revision")).toInteger()};
}

QJsonObject keptJson(const KeptVerdict& kept) {
    QJsonObject json{{QStringLiteral("text"), kept.text},
                     {QStringLiteral("serious"), kept.serious},
                     {QStringLiteral("mandatory"), kept.mandatory},
                     {QStringLiteral("no_findings"), kept.noFindings},
                     {QStringLiteral("head"), kept.head},
                     {QStringLiteral("posted"), kept.posted},
                     {QStringLiteral("comment_url"), kept.commentUrl},
                     {QStringLiteral("comment_error"), kept.commentError}};
    if (kept.record)
        json.insert(QStringLiteral("record"), review_policy::toJson(*kept.record));
    return json;
}

std::optional<KeptVerdict> keptFromJson(const QJsonValue& value) {
    const QJsonObject json = value.toObject();
    if (json.isEmpty())
        return std::nullopt;
    // What cannot be read blocks: no answer is as grave as an unknown count.
    constexpr int unknown = std::numeric_limits<int>::max();
    KeptVerdict kept{.text = json.value(QStringLiteral("text")).toString(),
                     .record = review_policy::fromJson(json.value(QStringLiteral("record"))),
                     .serious = json.value(QStringLiteral("serious")).toInt(unknown),
                     .mandatory = json.value(QStringLiteral("mandatory")).toInt(unknown),
                     .noFindings = json.value(QStringLiteral("no_findings")).toBool(),
                     .head = json.value(QStringLiteral("head")).toString(),
                     .posted = json.value(QStringLiteral("posted")).toBool(),
                     .commentUrl = json.value(QStringLiteral("comment_url")).toString(),
                     .commentError = json.value(QStringLiteral("comment_error")).toString()};
    if (!kept.record && (!kept.noFindings || json.contains(QStringLiteral("record"))))
        kept.record = review_policy::Record{
            .reviewer = QStringLiteral("unknown"), .round = 1, .legacy = true};
    return kept;
}

} // namespace

QJsonObject toJson(const HistoryEntry& entry) {
    QJsonObject json{{QStringLiteral("at"), entry.at},
                     {QStringLiteral("actor"), entry.actor},
                     {QStringLiteral("kind"), entry.kind},
                     {QStringLiteral("text"), entry.text}};
    if (!entry.data.isEmpty())
        json.insert(QStringLiteral("data"), entry.data);
    return json;
}

QString cutText(QString text, const qsizetype bound, const QString& hint) {
    if (text.size() <= bound)
        return text;
    // The result stays within the bound, so a text bounded when it was written is the same
    // when the document is read again: room for the note, and no surrogate pair cut in half.
    const qsizetype note = 40 + (hint.isEmpty() ? 0 : hint.size() + 2);
    qsizetype keep = std::max<qsizetype>(1, bound - note);
    if (text.at(keep - 1).isHighSurrogate())
        --keep;
    const qsizetype more = text.size() - keep;
    return hint.isEmpty()
               ? QStringLiteral("%1… (%2 more characters)").arg(text.left(keep)).arg(more)
               : QStringLiteral("%1… (%2 more characters; %3)")
                     .arg(text.left(keep))
                     .arg(more)
                     .arg(hint);
}

QString boundedText(QString text) { return cutText(std::move(text), maximumHistoryText); }

QJsonObject boundedData(QJsonObject data) {
    const QStringList keys = data.keys();
    for (const QString& key : keys) {
        QJsonArray list = data.value(key).toArray();
        if (list.size() <= maximumHistoryListItems)
            continue;
        const QString total = key + QStringLiteral("_total");
        if (!data.contains(total))
            data.insert(total, list.size());
        while (list.size() > maximumHistoryListItems)
            list.removeLast();
        data.insert(key, list);
    }
    return data;
}

HistoryEntry bounded(HistoryEntry entry) {
    entry.text = boundedText(std::move(entry.text));
    entry.data = boundedData(std::move(entry.data));
    return entry;
}

bool repeatsLastHistory(const Task& task, const QString& actor, const QString& kind,
                        const QString& text, const QJsonObject& data) {
    if (task.history.isEmpty())
        return false;
    const HistoryEntry& last = task.history.last();
    return last.actor == actor && last.kind == kind && last.text == boundedText(text) &&
           last.data == boundedData(data);
}

qsizetype
collapseRepeatedWorktreeHistory(Task& task,
                                const std::function<QSet<qsizetype>()>& wholeTextEntries) {
    const auto repeats = [](const HistoryEntry& previous, const HistoryEntry& entry) {
        return entry.actor == QStringLiteral("daemon") &&
               entry.kind == QStringLiteral("worktree") && entry.actor == previous.actor &&
               entry.kind == previous.kind && entry.text == previous.text &&
               entry.data == previous.data;
    };
    const auto& history = std::as_const(task.history);
    if (std::adjacent_find(history.cbegin(), history.cend(), repeats) == history.cend())
        return 0;
    // Removing an entry moves every later index; one with a whole text would then read
    // another entry's text, so only entries after the last such index are dropped.
    qsizetype start = 0;
    for (const qsizetype index : wholeTextEntries())
        start = std::max(start, index + 1);
    QList<HistoryEntry> kept;
    kept.reserve(history.size());
    for (qsizetype index = 0; index < history.size(); ++index) {
        if (index >= start && !kept.isEmpty() && repeats(kept.last(), history.at(index)))
            continue;
        kept.append(history.at(index));
    }
    const qsizetype dropped = history.size() - kept.size();
    if (dropped > 0)
        task.history = std::move(kept);
    return dropped;
}

QJsonObject summaryJson(const Task& task) { return toJson(task, false); }

QJsonObject taskPageJson(const Task& task, const int limit, const qsizetype before) {
    QJsonObject json = toJson(task, false);
    const qsizetype total = task.history.size();
    const qsizetype end = before < 0 || before > total ? total : before;
    const qsizetype start = std::max<qsizetype>(0, end - std::clamp(limit, 1, maximumPage));
    QJsonArray history;
    for (qsizetype index = start; index < end; ++index)
        history.append(toJson(task.history.at(index)));
    json.insert(QStringLiteral("history"), history);
    json.insert(QStringLiteral("history_total"), total);
    json.insert(QStringLiteral("history_start"), start);
    return json;
}

QString nowIso() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

const Member* Team::member(const QString& sessionId) const {
    for (const Member& entry : members)
        if (entry.sessionId == sessionId)
            return &entry;
    return nullptr;
}

Member* Team::member(const QString& sessionId) {
    for (Member& entry : members)
        if (entry.sessionId == sessionId)
            return &entry;
    return nullptr;
}

const Member* Team::memberWithRole(const QString& wanted) const {
    for (const Member& entry : members)
        if (entry.role == wanted)
            return &entry;
    return nullptr;
}

int Team::count(const QString& wanted) const {
    int total = 0;
    for (const Member& entry : members)
        total += entry.role == wanted ? 1 : 0;
    return total;
}

const Task* Team::task(const QString& wanted) const {
    for (const Task& entry : tasks)
        if (entry.id == wanted)
            return &entry;
    return nullptr;
}

Task* Team::task(const QString& wanted) {
    for (Task& entry : tasks)
        if (entry.id == wanted)
            return &entry;
    return nullptr;
}

Decision* Team::decision(const QString& wanted) {
    for (Decision& entry : decisions)
        if (entry.id == wanted)
            return &entry;
    return nullptr;
}

const Decision* Team::decision(const QString& wanted) const {
    for (const Decision& entry : decisions)
        if (entry.id == wanted)
            return &entry;
    return nullptr;
}

int Team::openDecisions() const {
    int total = 0;
    for (const Decision& entry : decisions)
        total += entry.state == QStringLiteral("open") ? 1 : 0;
    return total;
}

QStringList Team::memberSessions() const {
    QStringList sessions;
    for (const Member& entry : members)
        sessions.append(entry.sessionId);
    return sessions;
}

ReviewSlot* Team::reviewSlot(const QString& reviewer) {
    for (ReviewSlot& slot : reviews)
        if (slot.reviewer == reviewer)
            return &slot;
    return nullptr;
}

const ReviewSlot* Team::reviewSlot(const QString& reviewer) const {
    for (const ReviewSlot& slot : reviews)
        if (slot.reviewer == reviewer)
            return &slot;
    return nullptr;
}

const ReviewSlot* Team::reviewSlotOf(const QString& taskId) const {
    for (const ReviewSlot& slot : reviews)
        if (slot.reviewing == taskId || slot.queue.contains(taskId))
            return &slot;
    return nullptr;
}

bool Team::reviewInFlight(const QString& taskId) const {
    for (const ReviewSlot& slot : reviews)
        if (slot.reviewing == taskId)
            return true;
    return false;
}

bool Team::reviewPending(const QString& taskId) const {
    return reviewQueue.contains(taskId) || reviewSlotOf(taskId);
}

PlanReview* Team::planReview(const qint64 number, const QString& head) {
    for (auto it = planReviews.rbegin(); it != planReviews.rend(); ++it)
        if (it->number == number && it->head == head)
            return &*it;
    return nullptr;
}

const PlanReview* Team::planReviewOf(const QString& message) const {
    for (const PlanReview& review : planReviews)
        if (!message.isEmpty() && review.message == message)
            return &review;
    return nullptr;
}

QString Team::pullRequestOfDecision(const QString& decisionId) const {
    for (const PlanReview& review : planReviews)
        if (review.decisionId == decisionId)
            return review.url;
    return {};
}

bool Team::reviewingPlan(const QString& reviewer) const {
    for (const PlanReview& review : planReviews)
        if (review.state == plan_review::reviewing && review.reviewer == reviewer)
            return true;
    return false;
}

bool Team::reviewsWaiting() const {
    for (const PlanReview& review : planReviews)
        if (review.state == plan_review::queued)
            return true;
    for (const ReviewSlot& slot : reviews)
        if (!slot.reviewing.isEmpty() || !slot.queue.isEmpty())
            return true;
    return false;
}

QJsonObject toJson(const Member& member) {
    QJsonObject json{{QStringLiteral("session_id"), member.sessionId},
                     {QStringLiteral("role"), member.role},
                     {QStringLiteral("name"), member.name},
                     {QStringLiteral("joined_at"), member.joinedAt}};
    if (member.role == role::developer) {
        json.insert(QStringLiteral("lane"), member.lane);
    }
    if (member.pendingSwitch)
        json.insert(
            QStringLiteral("pending_switch"),
            QJsonObject{{QStringLiteral("provider"), member.pendingSwitch->provider},
                        {QStringLiteral("model"), member.pendingSwitch->model},
                        {QStringLiteral("effort"), member.pendingSwitch->effort},
                        {QStringLiteral("requested_at"), member.pendingSwitch->requestedAt}});
    if (!member.pendingPolicy.isEmpty())
        json.insert(QStringLiteral("pending_policy"), member.pendingPolicy);
    return json;
}

QJsonObject toJson(const Task& task, const bool withHistory) {
    QJsonArray criteria;
    int met = 0;
    for (const Criterion& criterion : task.criteria) {
        QJsonObject entry{{QStringLiteral("text"), criterion.text},
                          {QStringLiteral("met"), criterion.met}};
        if (criterion.step >= 0)
            entry.insert(QStringLiteral("step"), criterion.step);
        criteria.append(entry);
        met += criterion.met ? 1 : 0;
    }
    QJsonObject json{{QStringLiteral("id"), task.id},
                     {QStringLiteral("title"), task.title},
                     {QStringLiteral("description"), task.description},
                     {QStringLiteral("lane"), task.lane},
                     {QStringLiteral("depends_on"), strings(task.dependsOn)},
                     {QStringLiteral("criteria"), criteria},
                     {QStringLiteral("criteria_met"), met},
                     {QStringLiteral("owner"), task.owner},
                     {QStringLiteral("state"), task.state},
                     {QStringLiteral("resume_state"), task.resumeState},
                     {QStringLiteral("question"), task.question},
                     {QStringLiteral("review_block"), task.reviewBlock},
                     {QStringLiteral("branch"), task.branch},
                     {QStringLiteral("worktree"), task.worktree},
                     {QStringLiteral("base_commit"), task.baseCommit},
                     {QStringLiteral("head_commit"), task.headCommit},
                     {QStringLiteral("pull_request"), task.pullRequest},
                     {QStringLiteral("round"), task.round},
                     {QStringLiteral("reviewer"), task.reviewer},
                     {QStringLiteral("missing_verdicts"), task.missingVerdicts},
                     {QStringLiteral("round_limit"), task.roundLimit},
                     {QStringLiteral("pass_limit"), task.passLimit},
                     {QStringLiteral("review_place"), task.reviewPlace},
                     {QStringLiteral("review_comment"), task.reviewComment},
                     {QStringLiteral("assignment_held"), task.assignmentHeld},
                     {QStringLiteral("leader_may_merge"), task.leaderMayMerge},
                     {QStringLiteral("merge_offered"), task.mergeOffered},
                     {QStringLiteral("changed_revision"), task.changedRevision}};
    // ADR 2026-12-09: sent only for a task with steps.
    if (!task.steps.isEmpty()) {
        json.insert(QStringLiteral("steps"), steps::toJson(task));
        json.insert(QStringLiteral("current_step"), steps::current(task));
    }
    if (task.routingDecision)
        json.insert(QStringLiteral("routing_decision"), risk::toJson(*task.routingDecision));
    if (task.acceptance)
        json.insert(QStringLiteral("completion_acceptance"), completion::toJson(*task.acceptance));
    if (!task.mergedWorktreeCleanup.isEmpty())
        json.insert(QStringLiteral("merged_worktree_cleanup"), task.mergedWorktreeCleanup);
    if (task.workplacesNumbered > 0) {
        json.insert(QStringLiteral("workplaces"), task.workplaces);
        json.insert(QStringLiteral("workplaces_confirmed"), task.workplacesConfirmed);
        json.insert(QStringLiteral("workplaces_numbered"), task.workplacesNumbered);
        if (withHistory) // For this daemon alone; no view of a task needs it.
            json.insert(QStringLiteral("workplace_records"), task.workplaceRecords);
    }
    if (task.arbitratedRound > 0) {
        json.insert(QStringLiteral("arbitrated_round"), task.arbitratedRound);
        json.insert(QStringLiteral("arbitration_head"), task.arbitrationHead);
    }
    if (task.reviewFindings)
        json.insert(QStringLiteral("review_findings"), review_policy::toJson(*task.reviewFindings));
    // T-90: sent only when the task does not work in the team's repository.
    if (!task.repository.isEmpty()) {
        json.insert(QStringLiteral("repository"), task.repository);
        json.insert(QStringLiteral("integration_branch"), task.integrationBranch);
    }
    // T-93: sent only for a task named the new way.
    if (!task.branchSlug.isEmpty()) {
        json.insert(QStringLiteral("branch_type"), task.branchType);
        json.insert(QStringLiteral("branch_slug"), task.branchSlug);
    }
    if (withHistory) {
        if (!task.externalWaitQuestion.isEmpty())
            json.insert(QStringLiteral("external_wait_question"), task.externalWaitQuestion);
        QJsonArray history;
        for (const HistoryEntry& entry : task.history)
            history.append(toJson(entry));
        json.insert(QStringLiteral("history"), history);
    }
    if (task.beganWork)
        json.insert(QStringLiteral("began_work"), true);
    if (!task.planningRound.isEmpty()) {
        json.insert(QStringLiteral("planning_round_id"), task.planningRound);
        json.insert(QStringLiteral("planning_revision"), task.planningRevision);
    }
    if (!task.planningRelease.isEmpty())
        json.insert(QStringLiteral("planning_release"), task.planningRelease);
    if (!task.sddFollowUp.isEmpty())
        json.insert(QStringLiteral("sdd_follow_up"), task.sddFollowUp);
    if (!task.foldedSddFollowUps.isEmpty())
        json.insert(QStringLiteral("folded_sdd_follow_ups"), task.foldedSddFollowUps);
    return json;
}

QJsonObject toJson(const Decision& decision) {
    QJsonObject json{{QStringLiteral("id"), decision.id},
                     {QStringLiteral("kind"), decision.kind},
                     {QStringLiteral("question"), decision.question},
                     {QStringLiteral("context"), decision.context},
                     {QStringLiteral("choices"), strings(decision.choices)},
                     {QStringLiteral("recommended"), decision.recommended},
                     {QStringLiteral("task_id"), decision.taskId},
                     {QStringLiteral("raised_by"), decision.raisedBy},
                     {QStringLiteral("raised_at"), decision.raisedAt},
                     {QStringLiteral("state"), decision.state},
                     {QStringLiteral("answer"), decision.answer},
                     {QStringLiteral("answered_at"), decision.answeredAt},
                     {QStringLiteral("reason"), decision.reason},
                     {QStringLiteral("changed_revision"), decision.changedRevision}};
    if (!decision.closeChoice.isEmpty())
        json.insert(QStringLiteral("close_choice"), decision.closeChoice);
    return json;
}

QJsonObject toJson(const Team& team) {
    QJsonArray members;
    for (const Member& member : team.members)
        members.append(toJson(member));
    QJsonObject contexts;
    for (auto it = team.contexts.constBegin(); it != team.contexts.constEnd(); ++it) {
        QJsonObject mark{{QStringLiteral("task"), it->task},
                         {QStringLiteral("thread"), it->thread},
                         {QStringLiteral("since"), it->since}};
        QJsonObject parked;
        for (auto entry = it->parked.constBegin(); entry != it->parked.constEnd(); ++entry)
            parked.insert(entry.key(),
                          QJsonObject{{QStringLiteral("adapter"), entry->adapter},
                                      {QStringLiteral("thread"), entry->thread},
                                      {QStringLiteral("turns"), entry->turns},
                                      {QStringLiteral("last_turn_ended"),
                                       entry->lastTurnEnded.toString(Qt::ISODateWithMs)},
                                      {QStringLiteral("context_tokens"), entry->contextTokens}});
        if (!parked.isEmpty())
            mark.insert(QStringLiteral("parked"), parked);
        contexts.insert(it.key(), mark);
    }
    QJsonArray tasks;
    int done = 0;
    for (const Task& task : team.tasks) {
        tasks.append(toJson(task));
        done += task.state == state::done ? 1 : 0;
    }
    QJsonArray decisions;
    for (const Decision& decision : team.decisions)
        decisions.append(toJson(decision));
    QJsonArray relocations;
    for (const Relocation& move : team.relocations)
        relocations.append(QJsonObject{{QStringLiteral("session"), move.session},
                                       {QStringLiteral("from"), move.from}});
    QJsonArray reviews;
    QStringList waiting = team.reviewQueue;
    const ReviewSlot* first = nullptr;
    for (const ReviewSlot& slot : team.reviews) {
        QJsonObject row{{QStringLiteral("reviewer"), slot.reviewer},
                        {QStringLiteral("reviewing"), slot.reviewing},
                        {QStringLiteral("reviewing_message"), slot.message},
                        {QStringLiteral("queue"), strings(slot.queue)}};
        if (slot.ungraded)
            row.insert(QStringLiteral("ungraded"), keptJson(*slot.ungraded));
        if (slot.posting)
            row.insert(QStringLiteral("posting"), keptJson(*slot.posting));
        reviews.append(row);
        waiting.append(slot.queue);
        if (!first && !slot.reviewing.isEmpty())
            first = &slot;
    }
    QJsonObject json{
        {QStringLiteral("id"), QString::number(team.id)},
        {QStringLiteral("last_routing_decision"),
         team.lastRoutingDecision ? risk::toJson(*team.lastRoutingDecision) : QJsonObject{}},
        {QStringLiteral("repository"), team.repository},
        {QStringLiteral("name"), team.name},
        {QStringLiteral("goal"), team.goal},
        {QStringLiteral("shared_rules"), team.sharedRules},
        {QStringLiteral("shared_rules_revision"), team.sharedRulesRevision},
        {QStringLiteral("integration_branch"), team.integrationBranch},
        {QStringLiteral("merge_policy"), team.mergePolicy},
        {QStringLiteral("execution_policy"), team.executionPolicy},
        {QStringLiteral("provider"), team.provider},
        {QStringLiteral("language"), team.language},
        {QStringLiteral("leader_writes_requirements"), team.leaderWritesRequirements},
        {QStringLiteral("planning"), team.planning},
        {QStringLiteral("paused"), team.paused},
        {QStringLiteral("paused_reason"), team.pausedReason},
        {QStringLiteral("quiesced"), !team.quiescedReason.isEmpty()},
        {QStringLiteral("quiesced_reason"), team.quiescedReason},
        {QStringLiteral("max_rounds"), team.maxRounds},
        {QStringLiteral("review_place"), team.reviewPlace},
        {QStringLiteral("developer_fixes_minor"), team.developerFixesMinor},
        {QStringLiteral("turn_budget"), team.turnBudget},
        {QStringLiteral("automatic_turns"), team.automaticTurns},
        {QStringLiteral("leader_updates"), leader_updates::stored(team.leaderHolds)},
        {QStringLiteral("context_reset"), team.contextReset},
        {QStringLiteral("context_reset_turns"), team.contextResetTurns},
        {QStringLiteral("context_reset_tokens"), team.contextResetTokens},
        {QStringLiteral("context_reset_idle_minutes"), team.contextResetIdleMinutes},
        {QStringLiteral("leader_compact_tokens"), team.leaderCompactTokens},
        {QStringLiteral("reviewer_compact_tokens"), team.reviewerCompactTokens},
        {QStringLiteral("leader_handover_tokens"), team.leaderHandoverTokens},
        {QStringLiteral("contexts"), contexts},
        {QStringLiteral("plan_approved"), team.planApproved},
        {QStringLiteral("leader_started"), team.leaderStarted},
        {QStringLiteral("members"), members},
        {QStringLiteral("tasks"), tasks},
        {QStringLiteral("tasks_done"), done},
        {QStringLiteral("decisions"), decisions},
        {QStringLiteral("open_decisions"), team.openDecisions()},
        {QStringLiteral("held"), team.held},
        {QStringLiteral("outbox"), team.outbox},
        {QStringLiteral("reviews"), reviews},
        {QStringLiteral("review_waiting"), strings(team.reviewQueue)},
        // Before T-23 a team had one reviewer: these say what that one did, for a reader
        // that knows no "reviews" — the first review in flight and every task waiting.
        {QStringLiteral("review_queue"), strings(waiting)},
        {QStringLiteral("reviewing"), first ? first->reviewing : QString{}},
        {QStringLiteral("reviewing_message"), first ? first->message : QString{}},
        {QStringLiteral("relocations"), relocations},
        {QStringLiteral("next_task"), team.nextTask},
        {QStringLiteral("next_decision"), team.nextDecision},
        {QStringLiteral("revision"), team.revision},
        {QStringLiteral("settings_revision"), team.settingsRevision},
        {QStringLiteral("members_revision"), team.membersRevision},
        {QStringLiteral("created_at"), team.createdAt},
        {QStringLiteral("changed_at"), team.changedAt}};
    if (team.startWaiting) {
        json.insert(QStringLiteral("start_waiting"), true);
        // `scheduled` means a start time is still set. After cancel the team waits for
        // team.start, with no start_at, so a client can tell the two apart.
        json.insert(QStringLiteral("status"), team.startAt.isEmpty() ? QStringLiteral("waiting")
                                                                     : QStringLiteral("scheduled"));
        if (!team.startAt.isEmpty())
            json.insert(QStringLiteral("start_at"),
                        QJsonObject{{QStringLiteral("at"), team.startAt},
                                    {QStringLiteral("timezone"), team.startTimeZone}});
        if (!team.startScheduleId.isEmpty())
            json.insert(QStringLiteral("start_schedule_id"), team.startScheduleId);
    }
    if (team.sidebarRepository)
        json.insert(QStringLiteral("sidebar_repository"), *team.sidebarRepository);
    json.insert("planning_document_mode", team.planningDocument);
    if (!team.leaderHandover.isEmpty())
        json.insert(QStringLiteral("leader_handover"), team.leaderHandover);
    if (!team.leaderCompaction.isEmpty())
        json.insert(QStringLiteral("leader_compaction"), team.leaderCompaction);
    if (team.planningDocument) {
        json.insert("draft_plan_at_start", team.draftPlanAtStart);
        json.insert("plan_revision", team.planRevision);
        if (team.planRevision > 0)
            json.insert("plan_markdown", team.planMarkdown);
    }
    if (!team.planningWorkflowPreference.isEmpty())
        json.insert("planning_workflow_preference", team.planningWorkflowPreference);
    if (!team.planSdd.isEmpty())
        json.insert("plan_sdd", team.planSdd);
    if (!team.planSddHistory.isEmpty())
        json.insert("plan_sdd_history", team.planSddHistory);
    if (!team.standardPlanHistory.isEmpty())
        json.insert("standard_plan_history", team.standardPlanHistory);
    if (team.tracksStandardPlan) {
        json.insert("tracks_standard_plan", true);
        json.insert("standard_plan_tasks", QJsonArray::fromStringList(team.standardPlanTasks));
    }
    if (!team.planSwitchWorktree.isEmpty())
        json.insert("plan_switch_worktree", team.planSwitchWorktree);
    if (!team.planSwitchSource.isEmpty())
        json.insert("plan_switch_source", team.planSwitchSource);
    if (!team.planReviews.isEmpty()) {
        QJsonArray planReviews;
        for (const PlanReview& review : team.planReviews)
            planReviews.append(toJson(review));
        json.insert("plan_reviews", planReviews);
    }
    if (team.planningByPullRequest)
        json.insert("plan_pull_request", QJsonObject{{"number", team.planNumber},
                                                     {"branch", team.planBranch()},
                                                     {"url", team.planPullRequest},
                                                     {"head_commit", team.planHead},
                                                     {"merge_commit", team.planMergeCommit}});
    if (!team.unreadablePlanningRounds.isUndefined()) {
        json.insert(QStringLiteral("planning_rounds"), team.unreadablePlanningRounds);
    } else if (!team.planningRounds.isEmpty()) {
        QJsonArray rounds;
        for (const planning::Round& round : team.planningRounds)
            rounds.append(planning::toJson(round));
        json.insert(QStringLiteral("planning_rounds"), rounds);
    }
    return json;
}

Task archivedTaskFromJson(const QJsonObject& json) { return taskFromJson(json); }

Team teamFromJson(const QJsonObject& json) {
    Team team;
    team.id = json.value(QStringLiteral("id")).toString().toLongLong();
    team.lastRoutingDecision = risk::fromJson(json.value(QStringLiteral("last_routing_decision")));
    if (team.lastRoutingDecision && team.lastRoutingDecision->teamId != team.id)
        team.lastRoutingDecision.reset();
    team.repository = json.value(QStringLiteral("repository")).toString();
    if (json.value(QStringLiteral("sidebar_repository")).isString())
        team.sidebarRepository = json.value(QStringLiteral("sidebar_repository")).toString();
    team.name = json.value(QStringLiteral("name")).toString();
    team.goal = json.value(QStringLiteral("goal")).toString();
    team.sharedRules = json.value(QStringLiteral("shared_rules")).toString();
    team.sharedRulesRevision = json.value(QStringLiteral("shared_rules_revision")).toInteger();
    if (team.sharedRules.toUtf8().size() > maximumSharedRulesBytes)
        team.sharedRules.clear();
    team.integrationBranch = json.value(QStringLiteral("integration_branch")).toString();
    team.mergePolicy = json.value(QStringLiteral("merge_policy")).toString(role::leader);
    team.executionPolicy =
        json.value(QStringLiteral("execution_policy")).toString(QStringLiteral("ask"));
    team.provider = json.value(QStringLiteral("provider")).toString();
    // Missing content preference follows the prompt, without rewriting any saved content.
    team.language = ::faifocode::remote::team_language::orEnglish(
        json.value(QStringLiteral("language"))
            .toString(::faifocode::remote::team_language::automatic));
    team.leaderWritesRequirements =
        json.value(QStringLiteral("leader_writes_requirements")).toBool(true);
    team.planning = json.value(QStringLiteral("planning")).toBool();
    const auto planningRounds = json.value(QStringLiteral("planning_rounds"));
    if (!planningRounds.isUndefined()) {
        QSet<QString> ids;
        const auto items = planningRounds.toArray();
        bool valid = planningRounds.isArray() && !items.isEmpty();
        for (const auto& item : items) {
            const auto round = planning::fromJson(item);
            if (!round || ids.contains(round->id) || round->number != ids.size() + 1 ||
                team.activePlanningRound()) {
                valid = false;
                break;
            }
            ids.insert(round->id);
            team.planningRounds.append(*round);
        }
        if (!valid) {
            team.planningRounds.clear();
            team.unreadablePlanningRounds = planningRounds;
        }
        team.planning = !valid || team.activePlanningRound();
    }
    team.planningDocument = json.value("planning_document_mode").toBool(true);
    team.draftPlanAtStart = json.value("draft_plan_at_start").toBool();
    team.planRevision = json.value("plan_revision").toInteger();
    team.planMarkdown = json.value("plan_markdown").toString();
    if (const auto plan = json.value("plan_pull_request"); plan.isObject()) {
        team.planningByPullRequest = true;
        team.planNumber = std::max<qint64>(0, plan["number"].toInteger());
        team.planPullRequest = plan["url"].toString();
        team.planHead = plan["head_commit"].toString();
        team.planMergeCommit = plan["merge_commit"].toString();
    }
    team.planningWorkflowPreference = json.value("planning_workflow_preference").toString();
    team.planSdd = json.value("plan_sdd").toObject();
    team.planSddHistory = json.value("plan_sdd_history").toArray();
    team.standardPlanHistory = json.value("standard_plan_history").toArray();
    team.tracksStandardPlan = json.value("tracks_standard_plan").toBool();
    for (const auto& item : json.value("standard_plan_tasks").toArray())
        if (item.isString())
            team.standardPlanTasks.append(item.toString());
    team.planSwitchWorktree = json.value("plan_switch_worktree").toString();
    team.planSwitchSource = json.value("plan_switch_source").toString();
    // Only planning by pull request keeps the flag beside the document.
    if (team.planningDocument && !team.planningPullRequestOpen())
        team.planning = false;
    team.paused = json.value(QStringLiteral("paused")).toBool();
    team.quiescedReason = json.value(QStringLiteral("quiesced_reason")).toString();
    team.pausedReason = json.value(QStringLiteral("paused_reason")).toString();
    // T-10: "shared_paths" and each member's "paths" of an older document are dropped.
    // A saved value that is neither one to five nor Unlimited is not a team's choice; it reads
    // as the default.
    const int rounds = json.value(QStringLiteral("max_rounds")).toInt(defaultReviewRounds);
    team.maxRounds = rounds >= unlimitedReviewRounds && rounds <= maximumReviewRounds
                         ? rounds
                         : defaultReviewRounds;
    team.reviewPlace = json.value(QStringLiteral("review_place")).toString() == place::pullRequest
                           ? place::pullRequest
                           : place::board;
    team.developerFixesMinor = json.value(QStringLiteral("developer_fixes_minor")).toBool(true);
    team.turnBudget = json.value(QStringLiteral("turn_budget")).toInt(defaultTurnBudget);
    team.automaticTurns = json.value(QStringLiteral("automatic_turns")).toInt();
    team.leaderHolds = leader_updates::fromStored(json.value(QStringLiteral("leader_updates")));
    team.leaderHandover = json.value(QStringLiteral("leader_handover")).toObject();
    team.leaderCompaction = json.value(QStringLiteral("leader_compaction")).toObject();
    const int handoverTokens = json.value(QStringLiteral("leader_handover_tokens")).toInt();
    team.leaderHandoverTokens = handoverTokens >= context_reset::minimumHandoverTokens &&
                                        handoverTokens <= context_reset::maximumHandoverTokens
                                    ? handoverTokens
                                    : 0;
    // A saved value outside the choices or the range is not a team's choice: the default.
    const QString reset = json.value(QStringLiteral("context_reset")).toString();
    team.contextReset = reset == context_reset::threshold || reset == context_reset::never
                            ? reset
                            : context_reset::taskAndThreshold;
    const int resetTurns =
        json.value(QStringLiteral("context_reset_turns")).toInt(context_reset::defaultTurns);
    team.contextResetTurns = resetTurns == 0 || (resetTurns >= context_reset::minimumTurns &&
                                                 resetTurns <= context_reset::maximumTurns)
                                 ? resetTurns
                                 : context_reset::defaultTurns;
    // A team saved before these were settings keeps the limit it ran with, never Native.
    const auto storedTokens = [&json](const QString& key, const int least, const int most) {
        const int tokens = json.value(key).toInt(context_reset::storedContextTokens);
        return tokens == 0 || (tokens >= least && tokens <= most)
                   ? tokens
                   : context_reset::storedContextTokens;
    };
    team.contextResetTokens =
        storedTokens(QStringLiteral("context_reset_tokens"), 1, context_reset::maximumStoredTokens);
    team.leaderCompactTokens =
        storedTokens(QStringLiteral("leader_compact_tokens"), context_reset::minimumContextTokens,
                     context_reset::maximumContextTokens);
    team.reviewerCompactTokens =
        storedTokens(QStringLiteral("reviewer_compact_tokens"), context_reset::minimumContextTokens,
                     context_reset::maximumContextTokens);
    const int idleMinutes = json.value(QStringLiteral("context_reset_idle_minutes"))
                                .toInt(context_reset::defaultIdleMinutes);
    team.contextResetIdleMinutes =
        idleMinutes == 0 || (idleMinutes >= context_reset::minimumIdleMinutes &&
                             idleMinutes <= context_reset::maximumIdleMinutes)
            ? idleMinutes
            : context_reset::defaultIdleMinutes;
    const QJsonObject contexts = json.value(QStringLiteral("contexts")).toObject();
    for (auto it = contexts.constBegin(); it != contexts.constEnd(); ++it) {
        const QJsonObject mark = it.value().toObject();
        ContextMark read{.task = mark.value(QStringLiteral("task")).toString(),
                         .thread = mark.value(QStringLiteral("thread")).toString(),
                         .since = mark.value(QStringLiteral("since")).toInteger()};
        const QJsonObject parked = mark.value(QStringLiteral("parked")).toObject();
        for (auto entry = parked.constBegin(); entry != parked.constEnd(); ++entry) {
            const QJsonObject context = entry.value().toObject();
            const ParkedContext kept{
                .adapter = context.value(QStringLiteral("adapter")).toString(),
                .thread = context.value(QStringLiteral("thread")).toString(),
                .turns = context.value(QStringLiteral("turns")).toInteger(),
                .lastTurnEnded = QDateTime::fromString(
                    context.value(QStringLiteral("last_turn_ended")).toString(), Qt::ISODateWithMs),
                .contextTokens = context.value(QStringLiteral("context_tokens")).toInteger(-1)};
            if (!kept.thread.isEmpty() && !kept.adapter.isEmpty())
                read.parked.insert(entry.key(), kept);
        }
        team.contexts.insert(it.key(), read);
    }
    team.planApproved = json.value(QStringLiteral("plan_approved")).toBool();
    team.leaderStarted = json.value(QStringLiteral("leader_started")).toBool();
    team.startWaiting = json.value(QStringLiteral("start_waiting")).toBool();
    team.startScheduleId = json.value(QStringLiteral("start_schedule_id")).toString();
    const QJsonObject startAt = json.value(QStringLiteral("start_at")).toObject();
    team.startAt = startAt.value(QStringLiteral("at")).toString();
    team.startTimeZone = startAt.value(QStringLiteral("timezone")).toString();
    for (const auto& value : json.value(QStringLiteral("members")).toArray())
        team.members.append(memberFromJson(value.toObject()));
    for (const auto& value : json.value(QStringLiteral("tasks")).toArray())
        team.tasks.append(taskFromJson(value.toObject()));
    for (Task& task : team.tasks)
        if (task.routingDecision && task.routingDecision->teamId != team.id)
            task.routingDecision.reset();
    for (const auto& value : json.value(QStringLiteral("decisions")).toArray())
        team.decisions.append(decisionFromJson(value.toObject()));
    for (const auto& value : json.value(QStringLiteral("plan_reviews")).toArray())
        team.planReviews.append(planReviewFromJson(value.toObject()));
    team.held = json.value(QStringLiteral("held")).toArray();
    team.outbox = json.value(QStringLiteral("outbox")).toArray();
    if (json.contains(QStringLiteral("reviews"))) {
        for (const auto& value : json.value(QStringLiteral("reviews")).toArray()) {
            const QJsonObject slot = value.toObject();
            team.reviews.append(
                {.reviewer = slot.value(QStringLiteral("reviewer")).toString(),
                 .reviewing = slot.value(QStringLiteral("reviewing")).toString(),
                 .message = slot.value(QStringLiteral("reviewing_message")).toString(),
                 .queue = stringList(slot.value(QStringLiteral("queue")))});
            team.reviews.last().ungraded = keptFromJson(slot.value(QStringLiteral("ungraded")));
            team.reviews.last().posting = keptFromJson(slot.value(QStringLiteral("posting")));
        }
        team.reviewQueue = stringList(json.value(QStringLiteral("review_waiting")));
    }
    // One slot per reviewer, in the order they joined. A document from before T-23 gives its
    // one review and queue to the team's reviewer, or keeps the queue waiting without one.
    // Without a reviewer, the leader's slot is kept as it was stored: the leader reviews.
    QList<ReviewSlot> ordered;
    for (const Member& member : team.members)
        if (member.role == role::reviewer) {
            const ReviewSlot* stored = team.reviewSlot(member.sessionId);
            ordered.append(stored ? *stored : ReviewSlot{.reviewer = member.sessionId});
        }
    if (const Member* leader = team.memberWithRole(role::leader); ordered.isEmpty() && leader)
        if (const ReviewSlot* stored = team.reviewSlot(leader->sessionId))
            ordered.append(*stored);
    team.reviews = ordered;
    if (!json.contains(QStringLiteral("reviews"))) {
        const QStringList queue = stringList(json.value(QStringLiteral("review_queue")));
        const QString reviewing = json.value(QStringLiteral("reviewing")).toString();
        if (team.reviews.isEmpty()) {
            team.reviewQueue = queue;
            if (!reviewing.isEmpty() && !queue.contains(reviewing))
                team.reviewQueue.prepend(reviewing);
        } else {
            team.reviews.first().queue = queue;
            team.reviews.first().reviewing = reviewing;
            team.reviews.first().message =
                json.value(QStringLiteral("reviewing_message")).toString();
        }
    }
    for (const auto& value : json.value(QStringLiteral("relocations")).toArray())
        team.relocations.append(
            Relocation{.session = value.toObject().value(QStringLiteral("session")).toString(),
                       .from = value.toObject().value(QStringLiteral("from")).toString()});
    team.nextTask = json.value(QStringLiteral("next_task")).toInt(1);
    team.nextDecision = json.value(QStringLiteral("next_decision")).toInt(1);
    team.revision = json.value(QStringLiteral("revision")).toInteger();
    team.settingsRevision = json.value(QStringLiteral("settings_revision")).toInteger();
    team.membersRevision = json.value(QStringLiteral("members_revision")).toInteger();
    team.createdAt = json.value(QStringLiteral("created_at")).toString();
    team.changedAt = json.value(QStringLiteral("changed_at")).toString();
    return team;
}

Team taskScope(const Team& team, const Task& task) {
    Team scope = team;
    if (!task.repository.isEmpty()) {
        scope.repository = task.repository;
        scope.integrationBranch = task.integrationBranch;
    }
    return scope;
}

} // namespace faifocode::daemon::teams
