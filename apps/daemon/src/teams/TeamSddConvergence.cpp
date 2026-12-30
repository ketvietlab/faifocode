// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamSddConvergence.h"

#include "teams/Team.h"
#include "teams/TeamCompletionPolicy.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace faifocode::daemon::teams {
QJsonObject sddTaskShape(const Task& task) {
    QJsonArray steps;
    QJsonArray criteria;
    for (const auto& step : task.steps)
        steps.append(QJsonObject{{"title", step.title}, {"kind", step.kind}});
    for (const auto& criterion : task.criteria)
        criteria.append(QJsonObject{{"text", criterion.text}, {"step", criterion.step}});
    return {{"title", task.title},
            {"lane", task.lane},
            {"steps", steps},
            {"criteria", criteria},
            {"depends_on", QJsonArray::fromStringList(task.dependsOn)}};
}

bool sddKeepsApprovedShape(const Task& task, const QJsonObject& approved) {
    auto shape = sddTaskShape(task);
    for (const auto& key : {QStringLiteral("steps"), QStringLiteral("criteria")}) {
        auto kept = shape.value(key).toArray();
        const auto count = approved.value(key).toArray().size();
        while (kept.size() > count)
            kept.removeLast();
        shape.insert(key, kept);
    }
    // The title is a label. The team rewords and translates it.
    shape.insert("title", approved.value("title"));
    return shape == approved;
}

namespace {

QString sourceDigest(QJsonObject link) {
    link.remove("shape");
    link.remove("task");
    link.remove("checkout_base");
    link.remove("inherited_from");
    link.remove("replaces_task");
    link.remove("adopted");
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(link).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

bool fullCommit(const QJsonValue& value) {
    static const QRegularExpression commit(QStringLiteral("^[0-9a-fA-F]{40}$"));
    return commit.match(value.toString()).hasMatch();
}

QJsonObject mergeEvidence(const Team& team, const QJsonObject& round, const Task& task) {
    auto accepted = task;
    accepted.state = state::ready;
    if (!completion::canFinish(team, accepted))
        return {};
    const auto receipt =
        std::find_if(task.history.crbegin(), task.history.crend(), [](const HistoryEntry& entry) {
            return entry.actor == "daemon" && entry.kind == "merged";
        });
    if (receipt == task.history.crend())
        return {};
    const auto& data = receipt->data;
    if (data.value("repository_id") != round.value("repository_id") ||
        data.value("repository_id") != task.acceptance->repositoryId ||
        completion::repositoryId(task.pullRequest) != task.acceptance->repositoryId ||
        data.value("pull_request") != task.pullRequest ||
        data.value("accepted_head") != task.headCommit ||
        data.value("accepted_branch") != task.branch ||
        data.value("integration_branch") != round.value("integration_branch") ||
        data.value("acceptance_source") != task.acceptance->source ||
        !fullCommit(data.value("merge_commit")))
        return {};
    return {{"task_id", task.id},
            {"pull_request", data.value("pull_request")},
            {"accepted_head", data.value("accepted_head")},
            {"merge_commit", data.value("merge_commit")},
            {"acceptance_source", data.value("acceptance_source")}};
}

QString evidenceGap(const Task& task, const QJsonObject& proof) {
    if (task.state != state::done) {
        const auto latest = std::find_if(
            task.history.crbegin(), task.history.crend(), [](const HistoryEntry& entry) {
                return entry.actor == "daemon" && entry.kind == "pull_request";
            });
        if (latest != task.history.crend() &&
            latest->data.value("reason") == "completion_unverified")
            return QStringLiteral("merge_unverified");
        return {};
    }
    if (std::any_of(task.criteria.cbegin(), task.criteria.cend(),
                    [](const Criterion& criterion) { return !criterion.met; }))
        return QStringLiteral("criteria_unmet");
    if (proof.isEmpty())
        return QStringLiteral("merge_evidence_missing");
    return {};
}

QJsonArray unmetSources(const Task& task, const QJsonObject& link) {
    const auto items = link.value("items").toObject();
    const auto steps = link.value("steps").toArray();
    QSet<QString> missing;
    for (qsizetype index = 0; index < task.criteria.size(); ++index) {
        const auto& criterion = task.criteria.at(index);
        if (criterion.met || criterion.step < 0 || criterion.step >= steps.size())
            continue;
        for (const auto& value : steps.at(criterion.step).toObject().value("criteria").toArray()) {
            const auto mapping = value.toObject();
            if (mapping.value("criterion").toInteger(-1) != index)
                continue;
            const auto item = mapping.value("item").toString();
            missing.insert(item);
            for (const auto& pair : items.value(item).toArray())
                missing.insert(pair.toString());
        }
    }
    auto ids = missing.values();
    ids.sort();
    return QJsonArray::fromStringList(ids);
}

bool mappedTask(const Team& team, const QJsonObject& round, const Task& task,
                const QJsonObject& link) {
    const auto scope = taskScope(team, task);
    return scope.repository == round.value("repository").toString() &&
           scope.integrationBranch == round.value("integration_branch").toString() &&
           sddKeepsApprovedShape(task, link.value("shape").toObject());
}

QJsonObject inheritedArchivedEvidence(const Team& team, const QJsonObject& link) {
    const auto source = link.value("inherited_from").toObject();
    if (source.isEmpty())
        return {};
    const auto id = link.value("task");
    const auto group = link.value("deliverable").toString();
    for (const auto& value : team.planSddHistory) {
        const auto prior = value.toObject();
        if (prior.value("number") != source.value("round") ||
            prior.value("revision") != source.value("revision") ||
            prior.value("merge_commit") != source.value("merge_commit") ||
            prior.value("repository_id").toString().isEmpty() ||
            prior.value("task_links")[group]["task"] != id)
            continue;
        const auto convergence = prior.value("convergence").toObject();
        if (convergence.value("revision") != prior.value("revision") ||
            convergence.value("planning_merge") != prior.value("merge_commit"))
            return {};
        for (const auto& item : convergence.value("evidence").toArray()) {
            const auto proof = item.toObject();
            if (proof.value("task_id") == id && proof.value("deliverable") == group &&
                fullCommit(proof.value("merge_commit")))
                return proof;
        }
        return {};
    }
    return {};
}

bool refreshRound(const Team& team, QJsonObject& round,
                  const std::function<bool(const QString&)>& archived) {
    if (planning::sddVersion(round) != 2 || round.value("state") != "approved")
        return false;
    const auto expected = round.value("expected_deliverables");
    const auto manifest = round.value("convergence_manifest").toObject();
    const auto links = round.value("task_links").toObject();
    // Refresh keeps linked tasks of unresolved rounds on the board. A verified result
    // survives removal only when every missing link points to a real Refresh archive.
    if (round.value("convergence")["state"] == "verified") {
        QStringList missing;
        for (const auto& link : links) {
            const auto id = link.toObject().value("task").toString();
            if (!team.task(id))
                missing.append(id);
        }
        if (archived && !missing.isEmpty() && std::ranges::all_of(missing, archived))
            return false;
    }
    if (expected.isUndefined() && manifest.isEmpty() && links.isEmpty() &&
        !round.contains("handoff") && !round.contains("convergence"))
        return false; // Approved, but handoff has not started.
    const auto expectedIds = expected.toArray();
    QSet<QString> deliverables;
    for (const auto& id : expectedIds)
        if (!id.toString().isEmpty())
            deliverables.insert(id.toString());

    QJsonArray gaps;
    QJsonArray waiting;
    QJsonArray evidence;
    QJsonObject dispatched;
    QSet<QString> seen;
    const auto gap = [&gaps](const QString& id, const QString& reason, const QJsonObject& source) {
        gaps.append(QJsonObject{{"deliverable", id},
                                {"reason", reason},
                                {"source_ids", source.value("source_ids").toArray()}});
    };
    if (deliverables.isEmpty() || deliverables.size() != expectedIds.size())
        gap({}, QStringLiteral("manifest_incomplete"), {});
    for (const auto& value : expectedIds) {
        const auto id = value.toString();
        if (!id.isEmpty() && !manifest.contains(id))
            gap(id, QStringLiteral("manifest_incomplete"),
                sddSourceManifest(links.value(id).toObject()));
    }
    for (auto it = manifest.begin(); it != manifest.end(); ++it) {
        const auto id = it.key();
        const auto source = it.value().toObject();
        const auto link = links.value(id).toObject();
        if (!deliverables.contains(id) || source.value("source_ids").toArray().isEmpty() ||
            source.value("digest").toString().isEmpty()) {
            gap(id, QStringLiteral("manifest_incomplete"), source);
            continue;
        }
        if (link.isEmpty() && links.contains(id)) {
            gap(id, QStringLiteral("mapping_changed"), source);
            continue;
        }
        if (link.isEmpty()) {
            waiting.append(QJsonObject{{"deliverable", id},
                                       {"reason", "dispatch_pending"},
                                       {"source_ids", source.value("source_ids")}});
            continue;
        }
        const auto taskId = link.value("task").toString();
        const auto* task = team.task(taskId);
        if (!task && !seen.contains(taskId) && archived && archived(taskId) &&
            link.value("deliverable") == id && source == sddSourceManifest(link)) {
            auto proof = inheritedArchivedEvidence(team, link);
            if (!proof.isEmpty()) {
                proof.insert("source_ids", source.value("source_ids"));
                proof.insert("inherited_from", link.value("inherited_from"));
                evidence.append(proof);
                seen.insert(taskId);
                dispatched.insert(id, taskId);
                continue;
            }
        }
        if (!task || seen.contains(task->id) || link.value("deliverable") != id ||
            source != sddSourceManifest(link) || !mappedTask(team, round, *task, link)) {
            gap(id, QStringLiteral("mapping_changed"), source);
            continue;
        }
        seen.insert(task->id);
        if (!task->owner.isEmpty())
            dispatched.insert(id, task->id);
        const auto proof =
            task->state == state::done ? mergeEvidence(team, round, *task) : QJsonObject{};
        const auto problem = evidenceGap(*task, proof);
        if (!problem.isEmpty()) {
            const auto missing =
                problem == "criteria_unmet" ? unmetSources(*task, link) : QJsonArray{};
            gap(id, problem, missing.isEmpty() ? source : QJsonObject{{"source_ids", missing}});
        } else if (task->state == state::done) {
            auto reference = proof;
            reference.insert("deliverable", id);
            reference.insert("source_ids", source.value("source_ids"));
            if (link.contains("inherited_from"))
                reference.insert("inherited_from", link.value("inherited_from"));
            evidence.append(reference);
        } else {
            waiting.append(QJsonObject{
                {"deliverable", id},
                {"reason", task->owner.isEmpty() ? "dispatch_pending" : "delivery_pending"},
                {"source_ids", source.value("source_ids")}});
        }
    }
    for (auto it = links.begin(); it != links.end(); ++it)
        if (!manifest.contains(it.key()))
            gap(it.key(), QStringLiteral("unexpected_mapping"),
                sddSourceManifest(it.value().toObject()));

    const QJsonObject identity{{"revision", round.value("revision")},
                               {"planning_merge", round.value("merge_commit")}};
    auto handoff = identity;
    handoff.insert("tasks", dispatched);
    handoff.insert("state", !deliverables.isEmpty() && dispatched.size() == deliverables.size()
                                ? "dispatched"
                                : "pending");
    auto convergence = identity;
    convergence.insert("state", !gaps.isEmpty() ? "gaps"
                                : waiting.isEmpty() && !evidence.isEmpty() &&
                                        handoff.value("state") == "dispatched" &&
                                        fullCommit(round.value("merge_commit"))
                                    ? "verified"
                                    : "pending");
    convergence.insert("gaps", gaps);
    convergence.insert("waiting", waiting);
    convergence.insert("evidence", evidence);
    if (round.value("convergence") == convergence && round.value("handoff") == handoff)
        return false;
    round.insert("convergence", convergence);
    round.insert("handoff", handoff);
    round.insert("convergence_revision", round.value("convergence_revision").toInteger() + 1);
    return true;
}

} // namespace

QJsonObject sddSourceManifest(const QJsonObject& link) {
    QSet<QString> sources;
    const auto items = link.value("items").toObject();
    for (auto it = items.begin(); it != items.end(); ++it) {
        sources.insert(it.key());
        for (const auto& pair : it.value().toArray())
            sources.insert(pair.toString());
    }
    auto ids = sources.values();
    ids.sort();
    return {{"digest", sourceDigest(link)}, {"source_ids", QJsonArray::fromStringList(ids)}};
}

bool refreshSddConvergence(Team& team, const std::function<bool(const QString&)>& archived) {
    bool changed = refreshRound(team, team.planSdd, archived);
    for (qsizetype i = 0; i < team.planSddHistory.size(); ++i) {
        auto round = team.planSddHistory.at(i).toObject();
        if (refreshRound(team, round, archived)) {
            team.planSddHistory.replace(i, round);
            changed = true;
        }
    }
    return changed;
}
} // namespace faifocode::daemon::teams
