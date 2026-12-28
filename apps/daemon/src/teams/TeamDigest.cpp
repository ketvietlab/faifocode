#include "teams/TeamDigest.h"

#include "teams/TeamRiskPolicy.h"

#include <QHash>
#include <QJsonDocument>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace faifocode::daemon::teams::digest {
namespace {

// The most a digest costs the leader's context: update lines and bytes, and the part of the
// bytes that what does not need the leader may take.
constexpr qsizetype maximumLines = 40;
constexpr qsizetype maximumBytes = 8192;
constexpr qsizetype maximumRoutineBytes = 3072;
// Room kept for the heading, the closing line and the summary of what was left out.
constexpr qsizetype fixedBytes = 1024;
constexpr qsizetype actionableCharacters = 400;
constexpr qsizetype routineCharacters = 300;
constexpr qsizetype noteCharacters = 160;
constexpr qsizetype titleCharacters = 80;

struct Line {
    QString key;
    QString text;
    bool needsLeader = false;
    bool kept = false;
    int updates = 1; // How many updates the line stands for.
};

// One line of at most `characters`, never half of a surrogate pair. A member's text cannot
// start a line of its own, such as one that reads as [needs you].
QString cut(const QString& value, const qsizetype characters) {
    const QString line = value.simplified();
    if (line.size() <= characters)
        return line;
    qsizetype end = characters - 1;
    if (line.at(end - 1).isHighSurrogate())
        --end;
    return line.left(end) + QChar(0x2026);
}

// What a routine update of a task is counted as; empty for one that keeps its own line.
QString routineKind(const TeamUpdateRecord& update) {
    static const QHash<QString, QString> kinds{
        {QStringLiteral("note"), QStringLiteral("notes")},
        {QStringLiteral("met"), QStringLiteral("criteria marks")},
        {QStringLiteral("pull_request_checks"), QStringLiteral("check updates")},
        {QStringLiteral("workflow_run"), QStringLiteral("check updates")},
        {QStringLiteral("state"), QStringLiteral("moves")},
        {QStringLiteral("review_requested"), QStringLiteral("moves")},
        {QStringLiteral("criteria"), QStringLiteral("plan changes")},
        {QStringLiteral("step"), QStringLiteral("plan changes")},
        {QStringLiteral("task_created"), QStringLiteral("plan changes")},
        {QStringLiteral("task_assigned"), QStringLiteral("plan changes")},
        {QStringLiteral("task_handover"), QStringLiteral("plan changes")},
        {QStringLiteral("worktree_removed"), QStringLiteral("other updates")},
        {QStringLiteral("context_reset"), QStringLiteral("other updates")}};
    // A block is always named, also one the leader set itself. So is a developer without work:
    // the leader plans with who is free.
    if (update.taskId.isEmpty() ||
        (update.kind == QStringLiteral("state") &&
         update.data.value(QStringLiteral("to")).toString() == state::blocked))
        return {};
    return kinds.value(update.kind);
}

QString updateText(const Team& team, const TeamUpdateRecord& update) {
    if (update.kind == "merge_observed") {
        const auto* task = team.task(update.taskId);
        if (task && task->state == state::done && !task->mergedWorktreeCleanup.isEmpty() &&
            task->mergedWorktreeCleanup.value("state") != "removed")
            return update.text + QStringLiteral(". Check its worktree with team_task_cleanup.");
    }
    if (update.kind == QStringLiteral("risk_route"))
        if (const auto decision = risk::fromJson(update.data)) {
            const Task* task = update.taskId.isEmpty() ? nullptr : team.task(update.taskId);
            return QStringLiteral("Leader route %1; actor %2; head %3; evidence %4; "
                                  "status %5; historical audit, not reviewer verdict/approval.")
                .arg(risk::routeName(decision->route), decision->actor, decision->revision,
                     decision->evidenceIds.isEmpty() ? QStringLiteral("none")
                                                     : decision->evidenceIds.first(),
                     task ? task->state : QStringLiteral("team"));
        }
    return update.text;
}

// The newest check result of the task's pull request, such as "2 failed, 14 passed".
QString checkCounts(const QJsonObject& counts) {
    QStringList parts;
    for (auto count = counts.constBegin(); count != counts.constEnd(); ++count)
        if (count.value().toInt() > 0)
            parts << QStringLiteral("%1 %2").arg(count.value().toInt()).arg(count.key());
    return parts.join(QStringLiteral(", "));
}

// Several routine updates of one task, as counts and the newest of what a count cannot say.
QString routineSummary(const Team& team, const QList<const TeamUpdateRecord*>& updates) {
    if (updates.size() == 1)
        return cut(updateText(team, *updates.first()), noteCharacters);
    QStringList order;
    QHash<QString, int> counts;
    QString note;
    QString checks;
    for (const TeamUpdateRecord* update : updates) {
        const QString kind = routineKind(*update);
        if (!counts.contains(kind))
            order << kind;
        ++counts[kind];
        if (update->kind == QStringLiteral("note"))
            note = update->text;
        else if (update->kind == QStringLiteral("pull_request_checks"))
            checks = checkCounts(update->data.value(QStringLiteral("counts")).toObject());
    }
    QStringList parts;
    for (const QString& kind : order)
        parts << QStringLiteral("%1 %2")
                     .arg(counts.value(kind))
                     .arg(counts.value(kind) == 1 ? kind.chopped(1) : kind);
    QString line =
        QStringLiteral("Routine: ") + parts.join(QStringLiteral(", ")) + QLatin1Char('.');
    if (!checks.isEmpty())
        line += QStringLiteral(" Checks now: %1.").arg(cut(checks, noteCharacters));
    if (!note.isEmpty())
        line += QStringLiteral(" Latest note: %1").arg(cut(note, noteCharacters));
    return line;
}

QString heading(const Team& team, const QString& key) {
    const Task* task = key.isEmpty() ? nullptr : team.task(key);
    return key.isEmpty() ? QStringLiteral("Team")
           : task        ? QStringLiteral("%1 \"%2\" (%3)")
                               .arg(task->id, cut(task->title, titleCharacters), task->state)
                         : key;
}

// The state a task is in says what its last move said; with a verdict or merge offer that needs
// the leader beside it, the move is no second thing to act on.
bool repeatsOffer(const Team& team, const TeamUpdateRecord& update,
                  const QSet<QString>& offeredTasks) {
    const Task* task = update.taskId.isEmpty() ? nullptr : team.task(update.taskId);
    return task && update.kind == QStringLiteral("state") && task->state == state::ready &&
           update.data.value(QStringLiteral("to")).toString() == state::ready &&
           offeredTasks.contains(task->id);
}

bool superseded(const Team& team, const TeamUpdateRecord& update) {
    const auto* task = team.task(update.taskId);
    if (update.kind == "assignment_ready")
        return !task || !team.assignableTodo(*task);
    if (update.kind == "merge_ready")
        return !task || task->state != state::ready || !task->mergeOffered ||
               (team.mergePolicy != role::leader && !task->leaderMayMerge) ||
               (update.data.contains("head_commit") &&
                update.data.value("head_commit").toString() != task->headCommit);
    if (update.kind == "decision_raised" || update.kind == "merge_waiting") {
        const auto* decision = team.decision(update.data.value("decision_id").toString());
        if (decision &&
            (decision->kind == "merge" || decision->kind == decision_kind::mergedUnverified) &&
            decision->state != "open")
            return true;
    }
    return task && task->state == state::done &&
           (update.kind == "merge_waiting" || update.kind == "pull_request_unchecked" ||
            update.kind == "pull_request_changed" ||
            (update.kind == "verdict" && update.data.value("verdict") == "no_findings") ||
            (update.kind == "state" && update.data.value("to") == state::ready));
}

bool automaticallyClosed(const Task& task) {
    if (task.state != state::done)
        return false;
    // The completion reason follows its state update in history. A previous completion
    // must not be reported as the reason if the task was reopened and closed again.
    for (auto entry = task.history.crbegin(); entry != task.history.crend(); ++entry) {
        if (entry->kind == "merged")
            return true;
        if (entry->kind == "state" && entry->data.value("to") == state::done)
            return false;
    }
    return false;
}

} // namespace

bool needsLeader(const Team& team, const TeamUpdateRecord& update, const QString& leaderSession) {
    if (!update.actionable || update.kind == "wait" ||
        (!leaderSession.isEmpty() && update.actor == leaderSession) || superseded(team, update))
        return false;
    if (update.kind == "merge_observed" || update.kind == "goal_reached") {
        const auto* task = team.task(update.taskId);
        const bool cleanup = update.kind == "merge_observed" && task &&
                             task->state == state::done && !task->mergedWorktreeCleanup.isEmpty() &&
                             task->mergedWorktreeCleanup.value("state") != "removed";
        return cleanup || (!team.tasks.isEmpty() &&
                           std::all_of(team.tasks.cbegin(), team.tasks.cend(),
                                       [](const Task& item) { return item.state == state::done; }));
    }
    if (update.kind == "idle_developer") {
        const auto session = update.data.value("session_id").toString();
        return team.member(session) && !team.developerHasWork(session) &&
               std::any_of(team.tasks.cbegin(), team.tasks.cend(),
                           [&team](const Task& task) { return team.assignableTodo(task); });
    }
    return true;
}

namespace {

QByteArray updateIdentity(const TeamUpdateRecord& update) {
    if (update.kind == "merge_ready")
        return QJsonDocument(QJsonArray{update.taskId, update.kind}).toJson(QJsonDocument::Compact);
    return QJsonDocument(QJsonArray{update.taskId, update.kind, update.actor,
                                    update.text.simplified(), update.data})
        .toJson(QJsonDocument::Compact);
}

} // namespace

QString text(const Team& team, const QList<TeamUpdateRecord>& updates,
             const QString& leaderSession) {
    // T-39: a member's wait replaces its earlier one, so only the latest wait of each member is
    // listed; the earlier ones would only repeat it.
    QHash<QString, qint64> latestWait;
    QHash<QString, qint64> latestIdle;
    QHash<QByteArray, qint64> latestActions;
    QSet<QString> offeredTasks;
    QSet<QString> observedMerges;
    for (const TeamUpdateRecord& update : updates) {
        if (update.kind == QStringLiteral("wait"))
            latestWait.insert(update.actor, update.id);
        if (update.kind == "idle_developer")
            latestIdle.insert(update.data.value("session_id").toString(), update.id);
        if (update.kind == "merge_observed")
            observedMerges.insert(update.taskId);
        if (needsLeader(team, update, leaderSession)) {
            latestActions.insert(updateIdentity(update), update.id);
            if (update.kind == "verdict" || update.kind == "merge_ready")
                offeredTasks.insert(update.taskId);
        }
    }
    QList<Line> all;
    QHash<QString, QList<const TeamUpdateRecord*>> routine;
    QStringList routineOrder;
    for (const TeamUpdateRecord& update : updates) {
        if (update.kind == QStringLiteral("wait") && latestWait.value(update.actor) != update.id)
            continue;
        if (superseded(team, update)) {
            const auto* task = team.task(update.taskId);
            if (task && !observedMerges.contains(task->id) && automaticallyClosed(*task)) {
                all.append({.key = task->id,
                            .text = QStringLiteral("- %1 was automatically closed after the merge.")
                                        .arg(task->id)});
                observedMerges.insert(task->id);
            }
            continue;
        }
        if (update.kind == "idle_developer" &&
            latestIdle.value(update.data.value("session_id").toString()) != update.id)
            continue;
        const bool needs =
            needsLeader(team, update, leaderSession) && !repeatsOffer(team, update, offeredTasks);
        // Compare the whole update and keep the latest occurrence and its history link.
        if (needs && latestActions.value(updateIdentity(update)) != update.id)
            continue;
        if (!needs && !routineKind(update).isEmpty()) {
            if (!routine.contains(update.taskId))
                routineOrder << update.taskId;
            routine[update.taskId] << &update;
            continue;
        }
        const QString whole = updateText(team, update).simplified();
        QString line = (needs ? QStringLiteral("- [needs you] ") : QStringLiteral("- ")) +
                       cut(whole, needs ? actionableCharacters : routineCharacters);
        if (needs && whole.size() > actionableCharacters)
            line +=
                QStringLiteral(" (more: team_status updates_before=%1 limit=1)").arg(update.id + 1);
        all.append({.key = update.taskId, .text = line, .needsLeader = needs});
    }
    for (const QString& key : std::as_const(routineOrder))
        all.append({.key = key,
                    .text = QStringLiteral("- ") + routineSummary(team, routine.value(key)),
                    .updates = int(routine.value(key).size())});

    // Two passes, newest first: the lines that need the leader, then the others.
    qsizetype count = 0;
    qsizetype bytes = fixedBytes;
    QSet<QString> headed;
    for (const bool needing : {true, false}) {
        const qsizetype limit =
            needing ? maximumBytes : std::min(maximumBytes, bytes + maximumRoutineBytes);
        for (qsizetype index = all.size() - 1; index >= 0; --index) {
            Line& entry = all[index];
            if (entry.needsLeader != needing)
                continue;
            // A task heading costs its bytes once, with the first line kept under it.
            const qsizetype cost =
                entry.text.toUtf8().size() + 1 +
                (headed.contains(entry.key) ? 0 : heading(team, entry.key).toUtf8().size() + 2);
            if (count >= maximumLines || bytes + cost > limit)
                continue;
            entry.kept = true;
            ++count;
            bytes += cost;
            headed.insert(entry.key);
        }
    }
    QStringList order;
    QHash<QString, QStringList> lines;
    QStringList leftOut;
    int omitted = 0;
    for (const Line& entry : std::as_const(all)) {
        if (!entry.kept) {
            omitted += entry.updates;
            if (!entry.key.isEmpty() && !leftOut.contains(entry.key))
                leftOut << entry.key;
            continue;
        }
        if (!lines.contains(entry.key))
            order.append(entry.key);
        lines[entry.key].append(entry.text);
    }
    // Tasks with something to act on come first.
    std::stable_partition(order.begin(), order.end(), [&lines](const QString& key) {
        const QStringList& own = lines[key];
        return std::any_of(own.cbegin(), own.cend(), [](const QString& line) {
            return line.startsWith(QStringLiteral("- [needs you] "));
        });
    });
    const qint64 before = updates.isEmpty() ? 0 : updates.last().id + 1;
    QStringList result{
        QStringLiteral("Team %1: what changed since your last digest.").arg(team.name)};
    if (omitted > 0)
        result << QStringLiteral("%1 older updates%2 are not listed; read them with "
                                 "team_status updates_before=%3.")
                      .arg(omitted)
                      .arg(
                          leftOut.isEmpty()
                              ? QString{}
                              : QStringLiteral(" on tasks %1")
                                    .arg(leftOut.mid(0, 12).join(QStringLiteral(", ")) +
                                         (leftOut.size() > 12 ? QStringLiteral(", …") : QString{})))
                      .arg(before);
    for (const QString& key : std::as_const(order))
        result << QString{} << heading(team, key) << lines.value(key);
    result << QString{}
           << QStringLiteral("Act on the [needs you] lines. Details: team_tasks task_id=<id>, or "
                             "team_status updates_before=%1 for all %2 updates here.")
                  .arg(before)
                  .arg(updates.size());
    if (team.hasManagedPlanning())
        result.last() += QStringLiteral(
            " While Planning is open, keep already-running work in its old scope. After merge, "
            "tasks held by that round wait for the owner's release or assignment.");
    return result.join(QLatin1Char('\n'));
}

} // namespace faifocode::daemon::teams::digest
