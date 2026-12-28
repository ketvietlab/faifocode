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
    const auto checkout = taskScope(team, task).repository;
    if (repository.isEmpty() || (checkout == repository) != (kind == "independent"))
        return TeamError{"wrong_follow_up_repository",
                         "The selected repository does not match the work type."};
    const auto sameId = [&](const QJsonObject& existing) { return existing.value("id") == id; };
    const auto archived = journal_->teamRoundItemsOfKind(team.id, QStringLiteral("task"));
    if (std::any_of(team.tasks.cbegin(), team.tasks.cend(),
                    [&](const Task& existing) { return sameId(existing.sddFollowUp); }) ||
        std::any_of(archived.cbegin(), archived.cend(), [&](const TeamRoundItem& item) {
            return sameId(item.document.value("sdd_follow_up").toObject());
        }))
        return TeamError{"duplicate_follow_up", "The source ID already belongs to a task."};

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
