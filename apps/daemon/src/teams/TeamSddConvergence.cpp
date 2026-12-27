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

namespace {

QString sourceDigest(QJsonObject link) {
    link.remove("shape");
    link.remove("task");
    link.remove("checkout_base");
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

bool mappedTask(const Team& team, const QJsonObject& round, const Task& task,
                const QJsonObject& link) {
    const auto scope = taskScope(team, task);
    return scope.repository == round.value("repository").toString() &&
           scope.integrationBranch == round.value("integration_branch").toString() &&
           task.description.isEmpty() && sddTaskShape(task) == link.value("shape").toObject();
}

bool refreshRound(const Team& team, QJsonObject& round) {
    if (planning::sddVersion(round) != 2 || round.value("state") != "approved")
        return false;
    const auto manifest = round.value("convergence_manifest").toObject();
    const auto links = round.value("task_links").toObject();
    if (manifest.isEmpty() && links.isEmpty())
        return false;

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
    for (auto it = manifest.begin(); it != manifest.end(); ++it) {
        const auto id = it.key();
        const auto source = it.value().toObject();
        const auto link = links.value(id).toObject();
        if (link.isEmpty()) {
            waiting.append(QJsonObject{{"deliverable", id},
                                       {"reason", "dispatch_pending"},
                                       {"source_ids", source.value("source_ids")}});
            continue;
        }
        const auto* task = team.task(link.value("task").toString());
        if (!task || seen.contains(task->id) || link.value("deliverable") != id ||
            source.value("digest") != sourceDigest(link) || !mappedTask(team, round, *task, link)) {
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
            gap(id, problem, source);
        } else if (task->state == state::done) {
            auto reference = proof;
            reference.insert("deliverable", id);
            reference.insert("source_ids", source.value("source_ids"));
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
    handoff.insert("state", !manifest.isEmpty() && dispatched.size() == manifest.size()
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

bool refreshSddConvergence(Team& team) {
    bool changed = refreshRound(team, team.planSdd);
    for (qsizetype i = 0; i < team.planSddHistory.size(); ++i) {
        auto round = team.planSddHistory.at(i).toObject();
        if (refreshRound(team, round)) {
            team.planSddHistory.replace(i, round);
            changed = true;
        }
    }
    return changed;
}
} // namespace faifocode::daemon::teams
