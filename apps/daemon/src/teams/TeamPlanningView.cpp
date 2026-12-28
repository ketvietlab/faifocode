// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningView.h"

#include "teams/Team.h"
#include "teams/TeamPlanningDocuments.h"

#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

namespace faifocode::daemon::teams::planning_view {
namespace {

constexpr qsizetype resultLimit = 384 * 1024;

bool commitId(const QJsonValue& value) {
    static const QRegularExpression pattern(QStringLiteral(R"(\A[0-9a-fA-F]{40}\z)"));
    return pattern.match(value.toString()).hasMatch();
}

QJsonObject pullRequest(const QJsonValue& value) {
    const QString input = value.toString();
    const QUrl url(input, QUrl::StrictMode);
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/pull/([1-9][0-9]*)\z)"));
    const auto match = pattern.match(url.path());
    bool numeric = false;
    const int number = match.capturedView(1).toInt(&numeric);
    if (input.size() > 512 || !url.isValid() || url.scheme() != "https" || url.host().isEmpty() ||
        !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || !numeric)
        return {};
    return {{"url", url.toString(QUrl::FullyEncoded)}, {"number", number}};
}

using Rounds = QMap<qint64, QJsonObject>;

int formatOf(const QJsonObject& record) {
    return record.value("standard").toBool() ? 0 : planning::sddVersion(record);
}

Rounds roundsOf(const Team& team) {
    Rounds rounds;
    for (const auto& value : team.standardPlanHistory) {
        const auto record = value.toObject();
        const auto number = record.value("number").toInteger();
        if (number > 0 && record.value("standard").toBool())
            rounds.insert(number, record);
    }
    for (const auto& value : team.planSddHistory) {
        const auto record = value.toObject();
        const auto number = record.value("number").toInteger();
        if (number > 0 && planning::sddVersion(record) > 0)
            rounds.insert(number, record);
    }
    if (team.planNumber > 0) {
        auto record = team.planSdd;
        if (record.isEmpty()) {
            record.insert("standard", true);
            record.insert("tracked", team.tracksStandardPlan);
            if (team.tracksStandardPlan)
                record.insert("standard_tasks", QJsonArray::fromStringList(team.standardPlanTasks));
        }
        record.insert("open", team.planningPullRequestOpen());
        if (!team.planPullRequest.isEmpty())
            record.insert("pull_request", team.planPullRequest);
        if (!team.planMergeCommit.isEmpty())
            record.insert("merge_commit", team.planMergeCommit);
        rounds.insert(team.planNumber, record);
    }
    return rounds;
}

QSet<QString> linkedTasks(const QJsonObject& record) {
    QSet<QString> tasks;
    if (record.value("tracked").toBool())
        for (const auto& item : record.value("standard_tasks").toArray())
            if (identifier(item.toString()))
                tasks.insert(item.toString());
    const auto links = record.value("task_links").toObject();
    for (const auto& value : links) {
        const auto id = value.toObject().value("task").toString();
        if (identifier(id))
            tasks.insert(id);
    }
    return tasks;
}

QJsonObject identity(qint64 round, const QJsonObject& record) {
    const auto format = formatOf(record);
    QJsonObject result{{"round", round}, {"workflow", format ? "spec_driven" : "standard"}};
    if (format) {
        result.insert("format", format);
        const auto revision = record.value("revision");
        if (revision.isDouble() && (revision.toInteger() > 0 || format == 2))
            result.insert("revision", revision);
        const auto feature = record.value(format == 2 ? "feature_id" : "change_id").toString();
        if (identifier(feature))
            result.insert("feature", feature);
    }
    return result;
}

QJsonObject taskCounts(const Team& team, const QSet<QString>& links,
                       const ArchivedState& archivedState) {
    QJsonObject counts{{"total", 0},       {"done", 0}, {"ready", 0},   {"in_review", 0},
                       {"in_progress", 0}, {"todo", 0}, {"blocked", 0}, {"archived", 0}};
    for (const auto& id : links) {
        const auto* task = team.task(id);
        const auto state = task ? task->state : archivedState ? archivedState(id) : QString{};
        if (!counts.contains(state) || state == "total" || state == "archived")
            continue;
        counts.insert(state, counts.value(state).toInt() + 1);
        counts.insert("total", counts.value("total").toInt() + 1);
        if (!task)
            counts.insert("archived", counts.value("archived").toInt() + 1);
    }
    return counts;
}

struct TaskProgress {
    QJsonObject counts;
    bool known;
};

bool approvedPlan(const QJsonObject& record, int format) {
    const auto status = record.value("state");
    return commitId(record.value("merge_commit")) &&
           (!format || status == "approved" || status == "archived");
}

TaskProgress taskProgress(const Team& team, const QJsonObject& record, int format,
                          const ArchivedState& archivedState) {
    const auto links = linkedTasks(record);
    auto counts = taskCounts(team, links, archivedState);
    const auto total = counts.value("total").toInt();
    const bool recorded = format || record.value("tracked").toBool() ||
                          record.value("open").toBool() || total || record.contains("task_links");
    // An approved Standard round cannot use a partial count as its full task set.
    const bool known =
        recorded && (format || !approvedPlan(record, format) || total == links.size());
    return {std::move(counts), known};
}

QString gapMessage(const QJsonValue& reason) {
    if (reason == "criteria_unmet")
        return QStringLiteral("Some acceptance criteria are incomplete.");
    if (reason == "mapping_changed" || reason == "unexpected_mapping")
        return QStringLiteral("A linked task no longer matches the approved plan.");
    if (reason == "manifest_incomplete")
        return QStringLiteral("The approved plan has an incomplete delivery record.");
    return QStringLiteral("Missing delivery evidence.");
}

QJsonArray gapsOf(const Team& team, const QJsonObject& record, const ArchivedState& archivedState) {
    const auto links = record.value("task_links").toObject();
    const auto convergence = record.value("convergence").toObject();
    QJsonArray gaps;
    for (const auto& value : convergence.value("gaps").toArray()) {
        const auto entry = value.toObject();
        const auto deliverable = entry.value("deliverable").toString();
        const auto taskId = links.value(deliverable).toObject().value("task").toString();
        auto sources = entry.value("source_ids").toArray();
        if (sources.isEmpty())
            sources.append(deliverable.isEmpty() ? QStringLiteral("delivery") : deliverable);
        for (const auto& source : sources) {
            const auto id = source.toString();
            if (!sourceIdentifier(id))
                continue;
            QJsonObject gap{{"id", id}, {"reason", gapMessage(entry.value("reason"))}};
            if (identifier(taskId)) {
                const auto* task = team.task(taskId);
                const bool archived = !task && archivedState && !archivedState(taskId).isEmpty();
                if (task || archived)
                    gap.insert("task_id", taskId);
                if (archived)
                    gap.insert("archived", true);
            }
            if (!gaps.contains(gap))
                gaps.append(gap);
        }
    }
    return gaps;
}

struct Progress {
    QString stage;
    QString code;
    QString who;
    QString documents{"waiting"};
    QString approval{"waiting"};
    QString tasks{"waiting"};
    QString delivery{"waiting"};
};

Progress progress(const QJsonObject& record, int format, bool hasPr, const TaskProgress& taskData) {
    const auto status = record.value("state");
    const auto archive = record.value("archive").toObject();
    const auto convergence = record.value("convergence").toObject();
    const auto handoff = record.value("handoff").toObject();
    const auto merge = record.value("merge_commit");
    if (approvedPlan(record, format)) {
        const int total = taskData.counts.value("total").toInt();
        const bool dispatched = handoff.value("state") == "dispatched" &&
                                handoff.value("planning_merge") == merge &&
                                handoff.value("revision") == record.value("revision");
        const bool tasksReady = format == 2 ? dispatched : total > 0;
        if (status == "archived" && archive.value("state") == "archived" &&
            commitId(archive.value("merge_commit")))
            return {"archived", "none", "none", "done", "done", "done", "done"};
        if (convergence.value("planning_merge") == merge &&
            convergence.value("revision") == record.value("revision")) {
            if (convergence.value("state") == "gaps")
                return {"gaps",   "close_gaps", "team", "done", "done", tasksReady ? "done" : "now",
                        "problem"};
            if (convergence.value("state") == "verified" && dispatched &&
                !convergence.value("evidence").toArray().isEmpty())
                return {"delivered", "none", "none", "done", "done", "done", "done"};
        }
        if (!format && taskData.counts.value("done").toInt() == total) {
            if (!taskData.known)
                return {"in_progress", "none", "none", "done", "done"};
            if (total > 0)
                return {"in_progress", "none", "none", "done", "done", "done"};
        }
        if (!tasksReady)
            return {"in_progress", "create_tasks", "leader", "done", "done", "now"};
        return {"in_progress", "complete_tasks", "team", "done", "done", "done", "now"};
    }
    if (!record.value("open").toBool() || status == "cancelled" || status == "ended_manually")
        return {"ended", "none", "none"};
    if (status == "invalid")
        return {"needs_changes", "fix_documents", "leader", "problem"};
    if (status == "checked" && !record.value("merge_problem").toString().isEmpty())
        return {"needs_check", "check_pr_head", "leader", "problem"};
    if (hasPr && (!format || status == "checked"))
        return {"waiting_owner", "review_plan", "owner", "done", "now"};
    return {"writing", "write_plan", "leader", "now", format ? "waiting" : "now"};
}

QJsonObject view(const Team& team, qint64 round, const QJsonObject& record, bool onlyDocuments,
                 const ArchivedState& archivedState) {
    auto result = identity(round, record);
    const auto format = result.value("format").toInt();
    const auto docs = format ? documents(record, format) : Documents{};
    if (format) {
        result.insert("documents", docs.rows);
        result.insert("document_issues", docs.groups);
    }
    if (onlyDocuments)
        return result;
    const auto pr = pullRequest(record.value("pull_request"));
    if (!pr.isEmpty())
        result.insert("pull_request", pr);
    const auto taskData = taskProgress(team, record, format, archivedState);
    const auto total = taskData.counts.value("total").toInt();
    const auto state = progress(record, format, !pr.isEmpty(), taskData);
    result.insert("stage", state.stage);
    if (format && record.value("state") == "ended_manually" &&
        !record.value("manual_end_source").toObject().isEmpty())
        result.insert("recovery_candidate", true);
    result.insert("next", QJsonObject{{"code", state.code}, {"who", state.who}});
    if (taskData.known)
        result.insert("tasks", taskData.counts);
    QJsonArray steps;
    if (format) {
        QJsonObject step{{"id", "documents"}, {"state", state.documents}};
        if (docs.state != "not_checked" && !(format == 1 && state.stage == "archived")) {
            step.insert("done", docs.ready);
            step.insert("total", docs.total);
            if (docs.issues)
                step.insert("issues", docs.issues);
        }
        steps.append(step);
    }
    steps.append(QJsonObject{{"id", "approval"}, {"state", state.approval}});
    QJsonObject tasks{{"id", "tasks"}, {"state", state.tasks}};
    QJsonObject delivery{{"id", "delivery"}, {"state", state.delivery}};
    if (taskData.known && total && state.stage == "in_progress")
        tasks.insert("total", total);
    if (format && total && state.stage == "in_progress") {
        delivery.insert("total", total);
        delivery.insert("done",
                        record.value("convergence").toObject().value("evidence").toArray().size());
    }
    if (state.stage == "gaps") {
        const auto gaps = gapsOf(team, record, archivedState);
        delivery.insert("issues", gaps.size());
        result.insert("gaps", gaps);
    }
    steps.append(tasks);
    steps.append(delivery);
    result.insert("steps", steps);
    return result;
}

QJsonObject error(const QString& code, const QString& text) {
    return {{"ok", false}, {"error_code", code}, {"error_message", text}};
}

QJsonObject bounded(QJsonObject response) {
    if (QJsonDocument(response).toJson(QJsonDocument::Compact).size() <= resultLimit)
        return response;
    return error("response_too_large", "There are too many Planning details to show.");
}

QJsonArray revisions(const QJsonObject& record) {
    QMap<qint64, QJsonObject> checks;
    const auto history = record.value(planning::sddHistoryKey).toObject();
    for (auto it = history.constBegin(); it != history.constEnd(); ++it) {
        const auto check = it.value().toObject();
        const auto revision = check.value("revision").toInteger();
        if (revision > 0 && it.key() == QString::number(revision) && check.contains("validation"))
            checks.insert(revision, check);
    }
    const auto current = record.value("revision").toInteger();
    if (current > 0 && record.contains("validation"))
        checks.insert(current, record);
    QJsonArray result;
    for (auto it = checks.constEnd(); it != checks.constBegin();) {
        --it;
        const auto docs = documents(it.value(), planning::sddVersion(record));
        result.append(QJsonObject{
            {"revision", it.key()}, {"document_state", docs.state}, {"issues", docs.issues}});
    }
    return result;
}

QJsonObject history(const Team& team, const Rounds& rounds, qint64 before, int limit,
                    const ArchivedState& archivedState) {
    QJsonArray page;
    qint64 oldest = 0;
    bool more = false;
    auto it = before ? rounds.lowerBound(before) : rounds.constEnd();
    while (it != rounds.constBegin()) {
        --it;
        if (page.size() == limit) {
            more = true;
            break;
        }
        const auto full = view(team, it.key(), it.value(), false, archivedState);
        auto item = identity(it.key(), it.value());
        item.remove("revision");
        item.insert("stage", full.value("stage"));
        if (full.contains("tasks"))
            item.insert("tasks_total", full.value("tasks").toObject().value("total"));
        if (full.contains("pull_request"))
            item.insert("pull_request", full.value("pull_request"));
        item.insert("revisions", revisions(it.value()));
        page.append(item);
        if (QJsonDocument(page).toJson(QJsonDocument::Compact).size() > resultLimit - 128) {
            if (page.size() == 1)
                return error("response_too_large", "There are too many Planning details to show.");
            page.removeLast();
            more = true;
            break;
        }
        oldest = it.key();
    }
    QJsonObject result{{"ok", true}, {"rounds", page}, {"has_more", more}};
    if (more)
        result.insert("next_before", oldest);
    return result;
}

} // namespace

bool isRead(const QString& command) {
    return command == "team.planning.overview" || command == "team.planning.history" ||
           command == "team.planning.round.get";
}

QJsonObject read(const Team* team, const QString& command, const QJsonObject& request,
                 const ArchivedState& archivedState) {
    const bool isHistory = command == "team.planning.history";
    const bool isRound = command == "team.planning.round.get";
    const auto invalid = [] {
        return error("invalid_payload", "The Planning request is invalid.");
    };
    for (auto it = request.constBegin(); it != request.constEnd(); ++it) {
        if (it.key() == "team_id")
            continue;
        if ((isHistory && (it.key() == "before" || it.key() == "limit")) ||
            (isRound && (it.key() == "round" || it.key() == "revision"))) {
            if (it.value().toInteger() > 0)
                continue;
        }
        return invalid();
    }
    if (!team)
        return error("team_not_found", "This team is unavailable.");
    const auto rounds = roundsOf(*team);
    if (isHistory) {
        const auto limit = request.value("limit").toInteger(20);
        if (limit > 50)
            return invalid();
        return history(*team, rounds, request.value("before").toInteger(), static_cast<int>(limit),
                       archivedState);
    }
    if (!isRound) {
        const QJsonValue latest =
            rounds.isEmpty()
                ? QJsonValue(QJsonValue::Null)
                : QJsonValue(view(*team, rounds.lastKey(), rounds.last(), false, archivedState));
        return bounded({{"ok", true}, {"planning", latest}});
    }
    const auto number = request.value("round").toInteger();
    if (number <= 0)
        return invalid();
    const auto it = rounds.constFind(number);
    if (it == rounds.constEnd())
        return error("planning_round_not_found", "This Planning round is unavailable.");
    auto record = it.value();
    const auto revision = request.value("revision").toInteger();
    const bool older = revision > 0 && revision != record.value("revision").toInteger();
    if (older) {
        const auto retained = record.value(planning::sddHistoryKey).toObject();
        auto check = retained.value(QString::number(revision)).toObject();
        if (check.value("revision").toInteger() != revision || !check.contains("validation"))
            return error("planning_revision_not_found", "This Planning revision is unavailable.");
        check.insert(planning::sddVersionKey, planning::sddVersion(record));
        record = check;
    }
    return bounded({{"ok", true}, {"planning", view(*team, number, record, older, archivedState)}});
}

QJsonValue summary(const Team& team, const ArchivedState& archivedState) {
    const auto rounds = roundsOf(team);
    if (rounds.isEmpty())
        return QJsonValue::Null;
    const auto& record = rounds.last();
    const auto format = formatOf(record);
    const auto state =
        progress(record, format, !pullRequest(record.value("pull_request")).isEmpty(),
                 taskProgress(team, record, format, archivedState));
    return QJsonObject{{"round", rounds.lastKey()}, {"stage", state.stage}};
}

QHash<QString, qint64> taskRounds(const Team& team, const ArchivedState& archivedState) {
    QHash<QString, qint64> result;
    const auto rounds = roundsOf(team);
    for (auto it = rounds.cbegin(); it != rounds.cend(); ++it)
        for (const auto& id : linkedTasks(it.value()))
            if (team.task(id) || (archivedState && !archivedState(id).isEmpty()))
                result.insert(id, it.key());
    return result;
}

qint64 taskRound(const Team& team, const QString& taskId) {
    const auto rounds = roundsOf(team);
    // Use the most recent verified link, just as taskRounds does.
    for (auto it = rounds.constEnd(); it != rounds.constBegin();) {
        --it;
        if (linkedTasks(it.value()).contains(taskId))
            return it.key();
    }
    return 0;
}

} // namespace faifocode::daemon::teams::planning_view
