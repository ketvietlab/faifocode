// SPDX-License-Identifier: MPL-2.0
#include "runtime/SessionHost.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamPullRequests.h"
#include "runtime/TeamSddSnapshot.h"
#include "teams/TeamCompletionPolicy.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QString verificationMessage(const QString& code) {
    if (code == "wrong_repository")
        return QStringLiteral(
            "The PR and the recorded checkout must share the same repository. "
            "Open and check Planning in the correct repository to approve there.");
    if (code == "wrong_base")
        return QStringLiteral("The PR targets a different integration branch. Check and approve "
                              "the plan again against the intended branch.");
    if (code == "wrong_head" || code == "snapshot_changed")
        return QStringLiteral("The checked head and the merged snapshot do not match. Check and "
                              "approve the exact snapshot in a new Planning round.");
    return QStringLiteral("The merged PR could not be verified (%1). Retry after the repository "
                          "and its Git history are available, or check and approve a new round.")
        .arg(code);
}

QString previewId(const QJsonObject& evidence) {
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(evidence).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

QJsonObject matchingRecovery(const teams::Team& team, qint64 number, const QJsonObject& payload) {
    auto record = team.planSdd;
    if (team.planNumber != number) {
        record = {};
        for (const auto& prior : team.planSddHistory)
            if (prior.toObject().value("number").toInteger() == number) {
                record = prior.toObject();
                break;
            }
    }
    const QJsonObject confirmation{{"preview_id", payload.value("preview_id")},
                                   {"choices", payload.value("choices")}};
    if (record.value("recovered_from") == "ended_manually" &&
        record.value("pull_request") == payload.value("pull_request") &&
        record.value("recovery_confirmation") == confirmation)
        return {{"ok", true}, {"round", number}, {"merge_commit", record.value("merge_commit")}};
    return {};
}

} // namespace

void SessionHost::recoverSddPlanning(const QJsonObject& payload, bool confirming,
                                     CommandCallback done) {
    const auto teamId = payload.value("team_id").toString().toLongLong();
    const auto number = payload.value("round").toInteger(-1);
    const auto url = payload.value("pull_request").toString().trimmed();
    static const QRegularExpression github(QStringLiteral(
        "\\Ahttps://github\\.com/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/pull/[1-9][0-9]{0,18}\\z"));
    if (!teamId || number <= 0 || url.size() > 512 || !github.match(url).hasMatch() ||
        payload.size() != (confirming ? 5 : 3) ||
        (confirming && (payload.value("preview_id").toString().size() != 64 ||
                        !payload.value("choices").isObject())))
        return done(failure("invalid_payload", "Supply the round and a GitHub pull request URL."));
    if (updateHeld_)
        return done(heldForUpdateError());
    if (teams_ && !teams_->isLoaded())
        loadTeams();
    const auto* team = teams_ && teams_->isLoaded() ? teams_->team(teamId) : nullptr;
    if (team && teams_->isDeleting(teamId))
        return done(failure("team_deleting", "This team is being deleted."));
    if (confirming && team) {
        const auto replay = matchingRecovery(*team, number, payload);
        if (!replay.isEmpty())
            return done(replay);
    }
    const auto round =
        team ? teams::TeamCoordinator::sddRecoveryRound(*team, number) : std::nullopt;
    if (!round)
        return done(
            failure("round_not_recoverable",
                    "Recovery needs a manually ended Spec-driven round with a successful "
                    "check. The current round also needs its original repository and "
                    "integration branch. Restore that scope or check and approve a new round."));
    if (teams::completion::repositoryId(url) != round->planSdd.value("repository_id").toString())
        return done(failure("wrong_repository", verificationMessage("wrong_repository")));
    if (planningOperations_.contains(teamId))
        return done(failure("planning_busy", "Another Planning operation is still running."));
    planningOperations_.insert(teamId);
    const auto snapshot = *team;
    auto scope = *round;
    const auto savedSource = scope.planPullRequest;
    scope.planPullRequest = url;
    const auto stop = teamRemoteStopping_;
    teamRemote_.start([guard = QPointer<SessionHost>(this), scope, snapshot, payload, savedSource,
                       stop, confirming, done = std::move(done)] {
        auto fact =
            team_pull_requests::ask(scope.repository, {scope.planPullRequest}, {}, {}, stop.get())
                .value(scope.planPullRequest);
        fact.originRepository = scope.repository;
        fact.originId = team_git::completionOrigin(scope.repository);
        auto problem = team_git::attachRecoveredSddMerge(scope, fact);
        teams::sdd::Validation validation;
        if (problem.isEmpty()) {
            const bool v2 = teams::planning::sddVersion(scope.planSdd) == 2;
            const auto identity = scope.planSdd.value(v2 ? "feature_id" : "change_id").toString();
            const auto read = v2 ? team_git::readSpecKitSnapshot : team_git::readSddSnapshot;
            const auto tree = read(scope, fact.mergeCommit, identity);
            if (!tree.valid || tree.artifacts != fact.sddMerge.value("artifacts").toObject() ||
                tree.baselines != fact.sddMerge.value("baselines").toObject())
                problem = "snapshot_changed";
            else
                validation = tree.feature ? teams::sdd::spec_kit::describeHandoff(*tree.feature)
                                          : tree.validation;
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, scope, snapshot, payload, savedSource, confirming, done, fact, problem,
             validation] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(scope.id);
                if (guard->teams_->isDeleting(scope.id))
                    return done(failure("team_deleting", "This team is being deleted."));
                if (guard->updateHeld_)
                    return done(guard->heldForUpdateError());
                const auto* live = guard->teams_->team(scope.id);
                if (!live || live->revision != snapshot.revision)
                    return done(
                        failure("stale_revision", "Planning or its tasks changed. Preview again."));
                if (!problem.isEmpty())
                    return done(failure(problem, verificationMessage(problem)));
                const auto reconciliation = teams::TeamCoordinator::sddRecoveryLinks(
                    *live, scope, validation, payload.value("choices").toObject(), confirming);
                QJsonObject evidence{
                    {"round", scope.planNumber},
                    {"team_id", QString::number(scope.id)},
                    {"team_revision", snapshot.revision},
                    {"pull_request", fact.url},
                    {"previous_pull_request", savedSource},
                    {"branch", fact.headBranch},
                    {"expected_branch", scope.planBranch()},
                    {"base", fact.baseBranch},
                    {"head", fact.headCommit},
                    {"merge_commit", fact.mergeCommit},
                    {"feature", fact.sddMerge.value("feature_id")
                                    .toString(fact.sddMerge.value("change_id").toString())},
                    {"groups", reconciliation.value("groups")}};
                const auto id = previewId(evidence);
                if (!confirming) {
                    evidence.insert("preview_id", id);
                    return done({{"ok", true}, {"preview", evidence}});
                }
                if (payload.value("preview_id") != id)
                    return done(failure("stale_revision",
                                        "The source or task list changed. Preview again."));
                const auto unresolved = reconciliation.value("problems").toArray();
                if (!unresolved.isEmpty())
                    return done(
                        {{"ok", false},
                         {"error_code", "sdd_recovery_conflict"},
                         {"error_message", "Resolve the listed task mappings before recovery."},
                         {"deliverables", unresolved}});
                const auto result = guard->teams_->recoverSddApproval(
                    snapshot, scope.planNumber, fact, reconciliation.value("links").toObject(),
                    {{"preview_id", id}, {"choices", payload.value("choices")}});
                if (!result.ok())
                    return done(failure(result.error->code, result.error->message));
                done({{"ok", true},
                      {"round", scope.planNumber},
                      {"merge_commit", fact.mergeCommit}});
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
