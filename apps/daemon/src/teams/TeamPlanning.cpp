#include "teams/TeamPlanning.h"

#include "protocol/DaemonProtocol.h"
#include "teams/TeamCompletionPolicy.h"

#include <QRegularExpression>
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

bool validWorkflow(const QJsonValue& choice) {
    return choice.isUndefined() || choice == standardWorkflow || choice == specDrivenWorkflow;
}

bool validSddVersion(const QJsonValue& workflow, const QJsonValue& version) {
    return version.isUndefined() ||
           (workflow == specDrivenWorkflow && (version == 1 || version == 2));
}

bool canStartSddVersion(const QJsonValue& version) {
    return version != 2 || protocol::features(protocol::currentMinor)
                               .contains(QStringLiteral("teams.planning_sdd/2"));
}

int sddVersion(const QJsonObject& record) {
    const auto version = record.value(sddVersionKey);
    if (version.isUndefined() || version == 1)
        return 1;
    return version == 2 ? 2 : 0;
}

QJsonObject sddRecordAt(const QJsonObject& record, const QJsonValue& revision) {
    if (revision.isUndefined() || record.value("revision") == revision)
        return record;
    const auto history = record.value(sddHistoryKey).toObject();
    return history.value(QString::number(revision.toInteger(-1))).toObject();
}

QJsonObject sddDetails(QJsonObject record, qint64 number) {
    record.remove(sddHistoryKey);
    record.remove("recovery_confirmation");
    record.insert("number", number);
    record.insert("head", record.value("head").toString());
    if (sddVersion(record) == 2) {
        record.remove("artifacts");
        record.remove("baselines");
        record.remove("task_links");
        record.remove("convergence_manifest");
        record.remove("repository");
        record.remove("repository_id");
        record.remove("checked_artifacts");
        record.remove("checked_baselines");
        if (auto request = record.value("handoff_request").toObject(); !request.isEmpty()) {
            request.remove("repository_id");
            request.remove("integration_branch");
            record.insert("handoff_request", request);
        }
        if (!record.contains("convergence"))
            record.insert("convergence", QJsonObject{{"state", "pending"}});
    }
    return record;
}

QJsonObject newSpecDrivenRound(const QJsonValue& version) {
    QJsonObject record{{"revision", 0}, {"state", "undeclared"}};
    if (version == 2)
        record.insert(sddVersionKey, version);
    return record;
}

QString Round::branch(const qint64 teamId) const {
    return QStringLiteral("team/%1/planning/%2").arg(teamId).arg(id);
}

QString Round::path() const { return QStringLiteral("docs/team-plans/%1.md").arg(id); }

Round create(const qint64 number, const QString& integrationBranch) {
    return {.id = QUuid::createUuid().toString(QUuid::WithoutBraces),
            .number = number,
            .integrationBranch = integrationBranch};
}

bool fromBranch(const PullRequest& fact, const QString& repositoryId, const QString& branch) {
    return fact.error.isEmpty() && !repositoryId.isEmpty() && !branch.isEmpty() &&
           !fact.url.isEmpty() && completion::repositoryId(fact.url) == repositoryId &&
           fact.repositoryId == repositoryId && fact.headRepositoryId == repositoryId &&
           fact.headBranch == branch;
}

bool matchesPullRequest(const Round& round, const qint64 teamId, const PullRequest& fact) {
    return fromBranch(fact, round.repositoryId, round.branch(teamId)) &&
           (round.pullRequest.isEmpty() || round.pullRequest == fact.url);
}

bool matches(const Round& round, const qint64 teamId, const PullRequest& fact) {
    return matchesPullRequest(round, teamId, fact) && !round.commit.isEmpty() &&
           fact.head == round.commit && fact.baseBranch == round.integrationBranch;
}

bool approved(const Round& round) {
    return !round.commit.isEmpty() && round.scopeCommit == round.commit;
}

void invalidateReview(Round& round) {
    round.scopeCommit.clear();
    round.reviewRequest.clear();
    round.reviewedCommit.clear();
    round.findings = {};
    // The hold belongs to the PR, not to a draft or its approvals.
    if (round.mergeBlock.isEmpty())
        round.mergeError.clear();
    round.impacts = {};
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
            {"write_receipts", round.writeReceipts},
            {"scope_commit", round.scopeCommit},
            {"author", round.author},
            {"reviewer", round.reviewer},
            {"pull_request", round.pullRequest},
            {"review_request", round.reviewRequest},
            {"review_passes", round.reviewPasses},
            {"reviewed_commit", round.reviewedCommit},
            {"findings", round.findings},
            {"merge_commit", round.mergeCommit},
            {"merge_error", round.mergeError},
            {"merge_block", round.mergeBlock},
            {"action_receipts", round.actionReceipts},
            {"continuing_tasks", QJsonArray::fromStringList(round.continuingTasks)},
            {"impacts", round.impacts},
            {"repository", round.repository}};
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
            {"checkout_ready", !round.worktree.isEmpty()},
            {"scope_locked", !round.commit.isEmpty() && round.scopeCommit == round.commit},
            {"reviewer", round.reviewer},
            {"pull_request", round.pullRequest},
            {"review_request", round.reviewRequest},
            {"review_passes", round.reviewPasses},
            {"review_approved", approved(round)},
            {"findings_count", round.findings.size()},
            {"merge_commit", round.mergeCommit},
            {"merge_error", round.mergeError},
            {"merge_block", round.mergeBlock},
            {"continuing_tasks", QJsonArray::fromStringList(round.continuingTasks)},
            {"impacts", round.impacts}};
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
    QStringList continuing;
    for (const auto& value : json.value("continuing_tasks").toArray())
        if (value.isString())
            continuing.append(value.toString());
    Round round{.id = id,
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
                .writeReceipts = json.value("write_receipts").toArray(),
                .scopeCommit = json.value("scope_commit").toString(),
                .author = json.value("author").toString(),
                .reviewer = json.value("reviewer").toString(),
                .pullRequest = json.value("pull_request").toString(),
                .reviewRequest = json.value("review_request").toString(),
                .reviewPasses = json.value("review_passes").toInt(),
                .reviewedCommit = json.value("reviewed_commit").toString(),
                .findings = json.value("findings").toArray(),
                .mergeCommit = json.value("merge_commit").toString(),
                .mergeError = json.value("merge_error").toString(),
                .mergeBlock = json.value("merge_block").toObject(),
                .actionReceipts = json.value("action_receipts").toArray(),
                .continuingTasks = continuing,
                .impacts = json.value("impacts").toObject(),
                .repository = json.value("repository").toString()};
    // Legacy review requests have no role in finalization. Keep their findings for history.
    if (round.state == State::changesRequested) {
        round.scopeCommit.clear();
        round.state = State::waitingOwner;
    } else if (round.state == State::waitingReview || round.state == State::waitingOwner) {
        round.state = approved(round) ? State::approved : State::waitingOwner;
    }
    return round;
}

} // namespace faifocode::daemon::teams::planning
