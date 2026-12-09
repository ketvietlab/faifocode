#include "teams/TeamPlanning.h"

#include <QUuid>

#include <array>
#include <utility>

namespace faifocode::daemon::teams::planning {
namespace {

constexpr std::array names{
    std::pair{State::empty, "empty"},
    std::pair{State::draft, "draft"},
    std::pair{State::waitingOwner, "waiting_owner"},
    std::pair{State::waitingReview, "waiting_review"},
    std::pair{State::changesRequested, "changes_requested"},
    std::pair{State::approved, "approved"},
    std::pair{State::merging, "merging"},
    std::pair{State::mergeFailed, "merge_failed"},
    std::pair{State::merged, "merged"},
};

QString stateName(const State state) {
    for (const auto& [key, name] : names)
        if (key == state)
            return QString::fromLatin1(name);
    return {};
}

std::optional<State> readState(const QString& state) {
    for (const auto& [key, name] : names)
        if (state == QLatin1StringView(name))
            return key;
    return std::nullopt;
}

} // namespace

QString Round::branch(const qint64 teamId) const {
    return QStringLiteral("team/%1/planning/%2").arg(teamId).arg(id);
}

QString Round::path() const { return QStringLiteral("docs/team-plans/%1.md").arg(id); }

Round create(const qint64 number, const QString& integrationBranch) {
    return {.id = QUuid::createUuid().toString(QUuid::WithoutBraces),
            .number = number,
            .integrationBranch = integrationBranch};
}

QJsonObject toJson(const Round& round) {
    return {{"id", round.id},
            {"number", round.number},
            {"revision", round.revision},
            {"state", stateName(round.state)},
            {"integration_branch", round.integrationBranch},
            {"repository_id", round.repositoryId},
            {"base_commit", round.baseCommit},
            {"commit", round.commit},
            {"worktree", round.worktree},
            {"start_request_id", round.startRequestId},
            {"start_team_revision", round.startTeamRevision},
            {"write_receipts", round.writeReceipts}};
}

QJsonObject summary(const Round& round, const qint64 teamId) {
    return {{"id", round.id},
            {"number", round.number},
            {"revision", round.revision},
            {"state", stateName(round.state)},
            {"path", round.path()},
            {"commit", round.commit},
            {"branch", round.branch(teamId)},
            {"integration_branch", round.integrationBranch},
            {"checkout_ready", !round.worktree.isEmpty()}};
}

std::optional<Round> fromJson(const QJsonValue& value) {
    if (!value.isObject())
        return std::nullopt;
    const auto json = value.toObject();
    const auto id = json.value("id").toString();
    const QUuid uuid(id);
    const auto number = json.value("number").toInteger(-1);
    const auto revision = json.value("revision").toInteger(-1);
    const auto state = readState(json.value("state").toString());
    const auto target = json.value("integration_branch").toString();
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != id || number <= 0 || revision < 0 ||
        !state || target.isEmpty())
        return std::nullopt;
    return Round{.id = id,
                 .number = number,
                 .revision = revision,
                 .state = *state,
                 .integrationBranch = target,
                 .repositoryId = json.value("repository_id").toString(),
                 .baseCommit = json.value("base_commit").toString(),
                 .commit = json.value("commit").toString(),
                 .worktree = json.value("worktree").toString(),
                 .startRequestId = json.value("start_request_id").toString(),
                 .startTeamRevision = json.value("start_team_revision").toInteger(-1),
                 .writeReceipts = json.value("write_receipts").toArray()};
}

} // namespace faifocode::daemon::teams::planning
