#include "teams/TeamAgentTasks.h"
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
