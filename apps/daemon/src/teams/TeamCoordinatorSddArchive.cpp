// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamCoordinator.h"

#include "teams/TeamCompletionPolicy.h"
#include "teams/sdd/ArtifactReader.h"

#include <QDateTime>

namespace faifocode::daemon::teams {

QJsonObject TeamCoordinator::sddArchiveEvidence(const Team& team, const QJsonObject& round) {
    const auto links = round.value("task_links").toObject();
    const auto expected = round.value("expected_deliverables").toArray();
    if (expected.isEmpty() || expected != QJsonArray::fromStringList(links.keys()))
        return {};
    const auto repositoryId = round.value("repository_id").toString();
    QJsonObject evidence;
    for (auto it = links.begin(); it != links.end(); ++it) {
        const auto link = it.value().toObject();
        const auto* task = team.task(link.value("task").toString());
        if (!task || task->state != state::done || evidence.contains(task->id) ||
            !sddAssignmentMatches(team, *task) ||
            sddTaskRevision(team, *task) != round.value("merge_commit").toString() ||
            link.value("items").toObject().isEmpty())
            return {};
        for (const auto& criterion : task->criteria)
            if (!criterion.met)
                return {};
        const auto merge = mergeEvidence(team, *task);
        // Done preserves the sealed acceptance. Recheck it against the current policy,
        // requirements and dependencies at the delivered head.
        auto accepted = *task;
        accepted.state = state::ready;
        if (repositoryId.isEmpty() || merge.value("repository_id") != repositoryId ||
            !completion::canFinish(team, accepted) ||
            accepted.acceptance->repositoryId != repositoryId ||
            merge.value("acceptance_source") != accepted.acceptance->source)
            return {};
        evidence.insert(task->id, merge);
    }
    return evidence;
}

QJsonObject TeamCoordinator::sddArchiveRound(const Team& team, const QString& taskId) {
    const auto belongs = [&](const QJsonObject& record) {
        return !taskId.isEmpty() && record.value("archive").toObject().value("task_id") == taskId;
    };
    if (belongs(team.planSdd)) {
        auto record = team.planSdd;
        record.insert("number", team.planNumber);
        return record;
    }
    for (const auto& value : team.planSddHistory)
        if (belongs(value.toObject()))
            return value.toObject();
    return {};
}

QSet<QString> TeamCoordinator::sddArchiveItems(const Team& team, const QJsonObject& round) {
    if (sddArchiveEvidence(team, round).isEmpty())
        return {};
    QSet<QString> items;
    const auto links = round.value("task_links").toObject();
    for (const auto& link : links) {
        const auto source = link.toObject().value("items").toObject();
        for (const auto& id : source.keys()) {
            if (items.contains(id))
                return {};
            items.insert(id);
        }
    }
    return items;
}

QStringList TeamCoordinator::sddArchiveDeliveryMerges(const Team& team, const QJsonObject& round) {
    QStringList commits;
    const auto evidence = sddArchiveEvidence(team, round);
    for (const auto& item : evidence)
        commits.append(item.toObject().value("merge_commit").toString());
    return commits;
}

void TeamCoordinator::setSddArchive(Team& team, const QString& taskId, const QJsonObject& archive,
                                    bool archived) {
    const auto update = [&](QJsonObject& round) {
        if (round.value("archive").toObject().value("task_id") != taskId)
            return false;
        round.insert("archive", archive);
        if (archived)
            round.insert("state", "archived");
        return true;
    };
    if (update(team.planSdd))
        return;
    for (qsizetype i = 0; i < team.planSddHistory.size(); ++i) {
        auto round = team.planSddHistory.at(i).toObject();
        if (update(round)) {
            team.planSddHistory.replace(i, round);
            return;
        }
    }
}

bool TeamCoordinator::sddArchiveFactMatches(const Team& team, const Task& task,
                                            const PullRequestFact& fact) {
    const auto round = sddArchiveRound(team, task.id);
    if (round.isEmpty())
        return true;
    const auto archive = round.value("archive").toObject();
    const auto& proof = fact.archiveEvidence;
    return !proof.isEmpty() && !sddArchiveItems(team, round).isEmpty() &&
           fact.repositoryId == round.value("repository_id") &&
           fact.fromFork == std::optional(false) &&
           proof.value("number") == round.value("number") &&
           proof.value("revision") == round.value("revision") &&
           proof.value("change_id") == round.value("change_id") &&
           proof.value("base_commit") == archive.value("base_commit") &&
           proof.value("path") == archive.value("path") && proof.value("head") == task.headCommit &&
           proof.value("merge_commit") == fact.mergeCommit;
}

TeamResult TeamCoordinator::prepareSddArchive(qint64 teamId, const QString& taskId,
                                              const QString& actor, const QJsonObject& round,
                                              const QString& base) {
    auto* live = mutableTeam(teamId);
    const auto* task = live ? live->task(taskId) : nullptr;
    if (!task || (actor != "user" && actor != task->owner) || task->state != state::inProgress)
        return {.error = TeamError{"forbidden",
                                   "Only the owner or active developer can prepare the archive."}};
    if (round.isEmpty() || round != sddArchiveRound(*live, taskId) ||
        sddArchiveItems(*live, round).isEmpty())
        return {.error =
                    TeamError{"sdd_archive_not_ready", "The approved delivery evidence changed."}};
    const Team before = *live;
    auto archive = round.value("archive").toObject();
    archive.insert("state", "in_progress");
    archive.insert("base_commit", base);
    setSddArchive(*live, taskId, archive);
    if (const auto failure = commit(*live, before, actor, {}, true))
        return {.error = failure};
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::createSddArchiveTask(qint64 teamId, qint64 number, qint64 revision,
                                                 const QString& approvedMerge, const QString& actor,
                                                 QString* taskId) {
    const auto* live = team(teamId);
    if (!live || (actor != "user" &&
                  (actorRole(*live, actor) != role::leader || !live->leaderWritesRequirements)))
        return {.error =
                    TeamError{"forbidden",
                              "Only the owner or empowered leader may create the archive task."}};
    QJsonObject round;
    qsizetype index = -1;
    if (number == live->planNumber) {
        round = live->planSdd;
    } else {
        for (qsizetype i = 0; i < live->planSddHistory.size(); ++i) {
            const auto prior = live->planSddHistory.at(i).toObject();
            if (prior.value("number").toInteger(-1) == number) {
                round = prior;
                index = i;
                break;
            }
        }
    }
    const auto change = round.value("change_id").toString();
    if (approvedMerge.isEmpty() || round.value("merge_commit") != approvedMerge ||
        round.value("revision").toInteger(-1) != revision || !sdd::detail::validId(change) ||
        (round.value("state") != "approved" && round.value("state") != "archived") ||
        round.value("repository") != live->repository ||
        round.value("integration_branch") != live->integrationBranch)
        return {.error = TeamError{"stale_revision", "Use the exact approved Planning round."}};
    const auto archive = round.value("archive").toObject();
    if (!archive.isEmpty()) {
        const auto id = archive.value("task_id").toString();
        if (!live->task(id))
            return {.error =
                        TeamError{"sdd_archive_conflict", "The reserved archive task is missing."}};
        *taskId = id;
        return {.teamId = teamId};
    }
    const auto evidence = sddArchiveEvidence(*live, round);
    if (evidence.isEmpty())
        return {.error =
                    TeamError{"sdd_archive_not_ready", "Every implementation task needs Done and "
                                                       "verified acceptance of its merged head."}};
    const auto date = QDateTime::currentDateTimeUtc().date().toString(Qt::ISODate);
    const auto path = QStringLiteral("openspec/changes/archive/%1-%2").arg(date, change);
    const TaskDraft draft{
        .title = QStringLiteral("Archive Spec-driven change %1").arg(change),
        .dependsOn = evidence.keys(),
        .criteria = {QStringLiteral("Apply the approved spec deltas, check the evidenced items, "
                                    "and archive the change using the daemon's verified update.")},
        .branchType = "docs",
        .branchSlug = "sdd-archive"};
    return createTaskWithSddLink(teamId, draft, actor, taskId, {},
                                 {{"state", "pending"}, {"path", path}, {"date", date}}, index);
}

} // namespace faifocode::daemon::teams
