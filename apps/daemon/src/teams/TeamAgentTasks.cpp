#include "teams/TeamAgentTasks.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamSteps.h"

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

QString readHint(const Task& task, const qsizetype index) {
    return QStringLiteral("team_tasks task_id=%1 entry=%2 reads it whole").arg(task.id).arg(index);
}

// Strings in an entry's data, such as a verdict's findings, cut like its text.
QJsonValue cutValue(const QJsonValue& value, const QString& hint) {
    if (value.isString())
        return cutText(value.toString(), agentEntryText, hint);
    if (value.isObject()) {
        QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it)
            it.value() = cutValue(it.value(), hint);
        return object;
    }
    if (value.isArray()) {
        QJsonArray array = value.toArray();
        for (qsizetype index = 0; index < array.size(); ++index)
            array.replace(index, cutValue(array.at(index), hint));
        return array;
    }
    return value;
}

// What an update says beside its text, such as check counts, a head commit or a workflow's
// result. A field that does not fit is named, so a page stays within its size.
void insertUpdateData(QJsonObject& row, const QJsonObject& data) {
    constexpr qsizetype maximumDataBytes = 4 * 1024;
    QJsonObject kept;
    QJsonArray leftOut;
    qsizetype bytes = 0;
    for (auto field = data.constBegin(); field != data.constEnd(); ++field) {
        // The host's own key for a repeated question.
        if (field.key() == QStringLiteral("question_key"))
            continue;
        const QJsonObject one{{field.key(), cutValue(field.value(), {})}};
        const qsizetype size = QJsonDocument(one).toJson(QJsonDocument::Compact).size();
        if (bytes + size > maximumDataBytes) {
            leftOut.append(field.key());
            continue;
        }
        bytes += size;
        kept.insert(field.key(), one.value(field.key()));
    }
    if (!kept.isEmpty())
        row.insert(QStringLiteral("data"), kept);
    if (!leftOut.isEmpty())
        row.insert(QStringLiteral("data_left_out"), leftOut);
}

QJsonObject entryJson(const HistoryEntry& entry, const qsizetype index) {
    QJsonObject json = toJson(entry);
    json.insert(QStringLiteral("entry"), index);
    return json;
}

} // namespace

QJsonObject agentTaskRow(const Task& task, const AgentMember& owner) {
    QJsonObject row{{QStringLiteral("id"), task.id},
                    {QStringLiteral("title"), task.title},
                    {QStringLiteral("state"), task.state},
                    {QStringLiteral("round"), task.round},
                    {QStringLiteral("lane"), task.lane},
                    {QStringLiteral("depends_on"), QJsonArray::fromStringList(task.dependsOn)},
                    {QStringLiteral("pull_request"), task.pullRequest}};
    row.insert(QStringLiteral("owner"),
               task.owner.isEmpty()
                   ? QJsonValue(QJsonValue::Null)
                   : QJsonValue(QJsonObject{{QStringLiteral("number"), owner.number},
                                            {QStringLiteral("name"), owner.name}}));
    if (task.state == state::blocked)
        row.insert(QStringLiteral("question"), task.question);
    if (!task.sddFollowUp.isEmpty())
        row.insert(QStringLiteral("sdd_follow_up"), task.sddFollowUp);
    if (!task.foldedSddFollowUps.isEmpty())
        row.insert(QStringLiteral("folded_sdd_follow_ups"), task.foldedSddFollowUps);
    if (!task.steps.isEmpty()) {
        int done = 0;
        for (int step = 0; step < task.steps.size(); ++step)
            done += steps::done(task, step) ? 1 : 0;
        row.insert(QStringLiteral("steps"),
                   QStringLiteral("%1/%2").arg(done).arg(task.steps.size()));
        if (const int now = steps::current(task); now >= 0)
            row.insert(QStringLiteral("current_step"), task.steps.at(now).title);
    }
    if (task.routingDecision) {
        row.insert(QStringLiteral("routing_decision"), risk::toJson(*task.routingDecision));
        row.insert(QStringLiteral("conclusion_source"), QStringLiteral("leader_policy"));
        row.insert(QStringLiteral("routing_status"), QStringLiteral("historical"));
    }
    return row;
}

QJsonArray agentTaskRows(const Team& team, const AgentTaskFilter& filter,
                         const MemberLookup& members) {
    QJsonArray rows;
    for (const Task& task : team.tasks) {
        if (filter.open && task.state == state::done)
            continue;
        if (!filter.mine.isEmpty() && task.owner != filter.mine && task.reviewer != filter.mine)
            continue;
        rows.append(agentTaskRow(task, task.owner.isEmpty() ? AgentMember{} : members(task.owner)));
    }
    return rows;
}

QJsonObject TeamCoordinator::agentStatus(const Team& team, const qint64 offset,
                                         const int limit) const {
    QHash<QString, TeamConversation> conversations;
    for (const Member& member : team.members)
        if (const auto conversation = host_->teamConversation(member.sessionId))
            conversations.insert(member.sessionId, *conversation);

    const auto memberStatus = [&](const QString& sessionId, const QString& taskId,
                                  const bool includeActivity) -> QJsonValue {
        const Member* member = team.member(sessionId);
        if (!member)
            return QJsonValue::Null;
        const auto conversation = conversations.constFind(sessionId);
        QJsonObject result{{"name", member->name.left(80)}};
        if (conversation != conversations.cend())
            result.insert("number", conversation->number);
        if (!includeActivity)
            return result;

        const auto wait = waits_.constFind(sessionId);
        if (wait != waits_.cend() && wait->timer &&
            (wait->taskId.isEmpty() || wait->taskId == taskId)) {
            result.insert("activity", "waiting");
            result.insert("wait_reason", wait->reason.left(120));
        } else if (conversation == conversations.cend()) {
            result.insert("activity", "unavailable");
        } else if (conversation->runState == QStringLiteral("waiting_for_input")) {
            result.insert("activity", "awaiting_user");
        } else if (conversation->backgroundJobs &&
                   (conversation->runState == QStringLiteral("ready") ||
                    conversation->runState == QStringLiteral("interrupted"))) {
            result.insert("activity", "background_job");
        } else {
            result.insert("activity", conversation->idle ? "idle" : "working");
        }
        if (conversation != conversations.cend() && !conversation->lastTurnStartedAt.isEmpty())
            result.insert("last_turn_started_at", conversation->lastTurnStartedAt);
        return result;
    };

    QJsonObject counts{{state::todo, 0},  {state::inProgress, 0}, {state::inReview, 0},
                       {state::ready, 0}, {state::blocked, 0},    {state::done, 0}};
    QList<const Task*> ordered;
    QList<const Task*> done;
    for (const Task& task : team.tasks) {
        counts[task.state] = counts.value(task.state).toInt() + 1;
        (task.state == state::done ? done : ordered).append(&task);
    }
    ordered.append(done);
    const qsizetype start = std::clamp<qint64>(offset, 0, ordered.size());
    const qsizetype end = std::min(ordered.size(), start + std::clamp(limit, 1, 20));
    QJsonArray tasks;
    for (qsizetype index = start; index < end; ++index) {
        const Task& task = *ordered.at(index);
        const auto owner = memberStatus(task.owner, task.id, task.state == state::inProgress);
        QJsonObject row{{"id", task.id},
                        {"title", task.title.left(120)},
                        {"state", task.state},
                        {"owner", owner}};
        if (!task.history.isEmpty())
            row.insert("last_update_at", task.history.constLast().at);
        if (!task.pullRequest.isEmpty())
            row.insert("pull_request", task.pullRequest);
        if (task.round > 0)
            row.insert("review_round", task.round);
        if (task.state == state::inReview) {
            const ReviewSlot* slot = team.reviewSlotOf(task.id);
            const bool active = team.reviewInFlight(task.id);
            row.insert("review_state", active ? "active" : "queued");
            if (slot)
                row.insert("reviewer", memberStatus(slot->reviewer, task.id, active));
        }
        if (task.state == state::blocked) {
            row.insert("question", task.question.left(160));
            if (!task.reviewBlock.isEmpty())
                row.insert("review_block", task.reviewBlock);
            row.insert("attention", "blocked_task");
        } else if (task.state == state::ready && team.dependenciesDone(task)) {
            row.insert("attention", "merge_readiness");
        } else if (task.state == state::inProgress &&
                   owner.toObject().value("activity").toString() == QStringLiteral("idle")) {
            row.insert("attention", "idle_owner");
        }
        if (task.state != state::done && !team.dependenciesDone(task))
            row.insert("waiting_for_dependencies", true);
        if (task.state != state::done &&
            (task.assignmentHeld || team.planningHolds(task) || team.planningRequiresRelease(task)))
            row.insert("planning_hold", true);
        tasks.append(row);
    }

    QJsonArray updates;
    const Member* leader = team.memberWithRole(role::leader);
    for (const TeamUpdateRecord& update : updateRecords(team.id, false, 5)) {
        updates.append(
            QJsonObject{{"at", update.at},
                        {"task_id", update.taskId},
                        {"kind", update.kind},
                        {"needs_leader", update.actionable && !update.digested &&
                                             (!leader || update.actor != leader->sessionId)}});
    }
    QJsonObject result{
        {"ok", true},         {"team", team.name},     {"revision", team.revision},
        {"counts", counts},   {"tasks", tasks},        {"tasks_total", ordered.size()},
        {"updates", updates}, {"paused", team.paused}, {"open_decisions", team.openDecisions()}};
    if (const QStringList left = mergedWorktreesLeft(team); !left.isEmpty())
        result.insert("merged_worktrees_on_disk", QJsonArray::fromStringList(left));
    if (team.paused)
        result.insert("pause_reason", team.pausedReason.left(160));
    if (!team.quiescedReason.isEmpty())
        result.insert("quiesced_reason", team.quiescedReason.left(160));
    if (end < ordered.size())
        result.insert("next_offset", end);
    return result;
}

QJsonObject TeamCoordinator::agentUpdates(const Team& team, const qint64 before,
                                          const int limit) const {
    constexpr qsizetype maximumPageBytes = 16 * 1024;
    const int count = std::clamp(limit, 1, 20);
    QJsonObject result{{"ok", true}, {"team", team.name}};
    QJsonArray updates;
    qsizetype bytes = 0;
    // One more than the page says whether an older one is left.
    for (const TeamUpdateRecord& update : updateRecords(team.id, false, count + 1, before)) {
        QJsonObject row{{"id", update.id},
                        {"at", update.at},
                        {"task_id", update.taskId},
                        {"kind", update.kind},
                        {"text", update.text}};
        insertUpdateData(row, update.data);
        bytes += QJsonDocument(row).toJson(QJsonDocument::Compact).size();
        if (updates.size() == count || (!updates.isEmpty() && bytes > maximumPageBytes)) {
            result.insert("next_updates_before", updates.last().toObject().value("id"));
            break;
        }
        updates.append(row);
    }
    result.insert("updates", updates);
    return result;
}

namespace {
// "… (N more characters)" as the document keeps it, with how to read the whole text.
QString withReadHint(const QString& text, const QString& hint) {
    static const QString end = QStringLiteral(" more characters)");
    if (!text.endsWith(end))
        return text;
    return text.left(text.size() - 1) + QStringLiteral("; ") + hint + QLatin1Char(')');
}
} // namespace

QJsonObject agentTaskPage(const Task& task, const qsizetype start, const int limit,
                          const QSet<qsizetype>& whole) {
    QJsonObject json = summaryJson(task);
    const qsizetype total = task.history.size();
    const qsizetype count = std::clamp(limit, 1, agentHistoryMaximum);
    const qsizetype first =
        start < 0 ? std::max<qsizetype>(0, total - count) : std::min(start, total);
    const qsizetype end = std::min(total, first + count);
    QJsonArray history;
    for (qsizetype index = first; index < end; ++index) {
        QJsonObject entry = entryJson(task.history.at(index), index);
        if (entry.contains(QStringLiteral("data")))
            entry.insert(QStringLiteral("data"),
                         cutValue(entry.value(QStringLiteral("data")), readHint(task, index)));
        if (whole.contains(index))
            entry.insert(QStringLiteral("text"),
                         withReadHint(entry.value(QStringLiteral("text")).toString(),
                                      readHint(task, index)));
        history.append(entry);
    }
    json.insert(QStringLiteral("history"), history);
    json.insert(QStringLiteral("history_total"), total);
    json.insert(QStringLiteral("history_start"), first);
    return json;
}

QJsonObject agentTaskEntry(const Task& task, const qsizetype index,
                           const std::optional<QString>& wholeText) {
    QJsonObject entry = entryJson(task.history.at(index), index);
    if (wholeText)
        entry.insert(QStringLiteral("text"), *wholeText);
    return {{QStringLiteral("id"), task.id},
            {QStringLiteral("entry"), entry},
            {QStringLiteral("history_total"), task.history.size()}};
}

} // namespace faifocode::daemon::teams
