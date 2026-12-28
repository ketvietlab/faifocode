// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"

#include <QRegularExpression>

#include <algorithm>

namespace faifocode::daemon::teams {

QJsonObject TeamCoordinator::sddApprovedRound(const Team& team, qint64 number, qint64 revision) {
    if (number <= 0 || revision <= 0)
        return {};
    const auto history = sddHistoricalIndex(team, number);
    const auto record = number == team.planNumber ? team.planSdd
                        : history >= 0            ? team.planSddHistory.at(history).toObject()
                                                  : QJsonObject{};
    if (planning::sddVersion(record) == 2 && record.value("state") == "approved" &&
        record.value("revision").toInteger() == revision &&
        !record.value("merge_commit").toString().isEmpty())
        return record;
    return {};
}

bool TeamCoordinator::completedSddHandoff(const Team& team, const QJsonObject& record) const {
    const auto expected = record.value("expected_deliverables").toArray();
    const auto links = record.value("task_links").toObject();
    return !expected.isEmpty() && expected.size() == links.size() &&
           std::all_of(expected.cbegin(), expected.cend(), [&](const QJsonValue& group) {
               const auto id = links.value(group.toString())["task"].toString();
               if (id.isEmpty())
                   return false;
               if (const auto* task = team.task(id))
                   return !task->owner.isEmpty() || task->state == state::done;
               return archivedTaskState(team.id, id) == state::done;
           });
}

bool TeamCoordinator::validSddAmendmentBindings(const Team& team, const QJsonObject& amendment) {
    QSet<QString> eligible;
    for (const auto& value : amendment.value("preview")["groups"].toArray()) {
        const auto group = value.toObject();
        if (group.value("change") == "added" || group.value("change") == "changed")
            eligible.insert(group.value("id").toString());
    }
    QSet<QString> tasks;
    const auto bindings = amendment.value("bindings").toObject();
    for (auto entry = bindings.constBegin(); entry != bindings.constEnd(); ++entry) {
        const auto id = entry.value().toString();
        if (id.isEmpty() || !team.task(id) || !eligible.contains(entry.key()) || tasks.contains(id))
            return false;
        tasks.insert(id);
    }
    return true;
}

std::optional<TeamError> TeamCoordinator::setSddFollowUp(const Team& team, const QJsonValue& source,
                                                         Task& task) const {
    if (source.isUndefined())
        return std::nullopt;
    const auto fields = source.toObject();
    const auto id = fields.value("id").toString();
    const auto reason = fields.value("reason").toString().trimmed();
    const auto kind = fields.value("kind").toString();
    const auto number = fields.value("round").toInteger();
    const auto revision = fields.value("revision").toInteger();
    const auto group = fields.value("deliverable").toString();
    static const QRegularExpression identifier(
        QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._-]{0,79}\\z"));
    if (!source.isObject() || !identifier.match(id).hasMatch() || reason.isEmpty() ||
        reason.toUtf8().size() > 2000 || number <= 0 || revision <= 0 ||
        (fields.contains("deliverable") &&
         (!fields.value("deliverable").isString() || !identifier.match(group).hasMatch())))
        return TeamError{"invalid_follow_up", "Provide a source ID, reason, round and revision."};
    if (kind == "scope_change")
        return TeamError{"planning_required", "Propose requirement changes through Planning."};
    if (kind != "independent" && kind != "cross_repository")
        return TeamError{"invalid_follow_up", "Choose independent or cross-repository work."};

    const auto record = sddApprovedRound(team, number, revision);
    if (record.isEmpty())
        return TeamError{"stale_follow_up_source",
                         "Choose an approved Spec Kit round and revision."};
    if (!group.isEmpty() && !record.value("task_links").toObject().contains(group) &&
        !record.value("convergence_manifest").toObject().contains(group))
        return TeamError{"invalid_follow_up", "The approved round has no such deliverable."};
    const auto repository = record.value("repository").toString();
    const auto scope = taskScope(team, task);
    if (repository.isEmpty() || (scope.repository == repository) != (kind == "independent"))
        return TeamError{"wrong_follow_up_repository",
                         "The selected repository does not match the work type."};
    const auto sameId = [&](const QJsonObject& existing) { return existing.value("id") == id; };
    const auto matches = [&](const QJsonObject& direct, const QJsonArray& folded) {
        return sameId(direct) ||
               std::any_of(folded.cbegin(), folded.cend(),
                           [&](const auto& value) { return sameId(value.toObject()); });
    };
    const auto archived = journal_->teamRoundItemsOfKind(team.id, QStringLiteral("task"));
    if (std::any_of(team.tasks.cbegin(), team.tasks.cend(),
                    [&](const Task& existing) {
                        return matches(existing.sddFollowUp, existing.foldedSddFollowUps);
                    }) ||
        std::any_of(archived.cbegin(), archived.cend(), [&](const TeamRoundItem& item) {
            return matches(item.document.value("sdd_follow_up").toObject(),
                           item.document.value("folded_sdd_follow_ups").toArray());
        }))
        return TeamError{"duplicate_follow_up", "The source ID already belongs to a task."};

    // Follow-ups retain their creation scope even before their first checkout.
    task.repository = scope.repository;
    task.integrationBranch = scope.integrationBranch;
    task.sddFollowUp = {{"id", id},
                        {"kind", kind},
                        {"reason", reason},
                        {"round", number},
                        {"revision", revision},
                        {"feature_id", record.value("feature_id")},
                        {"merge_commit", record.value("merge_commit")}};
    if (!group.isEmpty())
        task.sddFollowUp.insert("deliverable", group);
    return std::nullopt;
}

} // namespace faifocode::daemon::teams
