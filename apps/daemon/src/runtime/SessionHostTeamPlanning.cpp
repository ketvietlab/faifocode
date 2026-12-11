#include "runtime/SessionHost.h"

#include "runtime/TeamGit.h"
#include "runtime/TeamPlanningPullRequest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QPointer>
#include <QUrl>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject written(const teams::planning::Round& round, const QString& commit,
                    const qint64 revision) {
    const auto url = QUrl::fromLocalFile(QDir(round.worktree).filePath(round.path()));
    return {{"ok", true},
            {"round_id", round.id},
            {"commit", commit},
            {"revision", revision},
            {"plan_link", QStringLiteral("[Plan](<%1>)").arg(url.toString(QUrl::FullyEncoded))}};
}

QJsonObject result(const teams::TeamCoordinator& coordinator, const teams::TeamResult& applied) {
    if (!applied.ok())
        return refused(applied.error->code, applied.error->message);
    const auto* team = coordinator.team(applied.teamId);
    return {{"ok", true}, {"team", team ? coordinator.teamJson(*team) : QJsonObject{}}};
}

} // namespace

void SessionHost::writePlanningArtifact(const QString& sessionId, const qint64 generation,
                                        const QJsonObject& payload, CommandCallback done) {
    const auto conversation = sessions_.constFind(sessionId);
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const auto* member = team ? team->member(sessionId) : nullptr;
    if (conversation == sessions_.cend() || conversation->stored.generation != generation ||
        !member || member->role != teams::role::leader) {
        done(refused("forbidden", "Only the authenticated team leader writes the plan."));
        return;
    }
    const auto roundId = payload.value("round_id").toString();
    const auto revision = payload.value("expected_revision").toInteger(-1);
    const auto request = payload.value("request_id").toString();
    const auto markdown = payload.value("markdown").toString();
    if (payload.size() != 4 || roundId.isEmpty() || revision < 0 || request.isEmpty() ||
        request.size() > 128 || request.trimmed() != request ||
        !payload.value("markdown").isString()) {
        done(refused("invalid_payload",
                     "Supply the round, exact revision, request ID and Markdown."));
        return;
    }
    if (const auto error = team_git::planningMarkdownError(markdown); !error.isEmpty()) {
        done(refused("invalid_payload", error));
        return;
    }
    const auto fingerprint = QString::fromLatin1(
        QCryptographicHash::hash(markdown.toUtf8(), QCryptographicHash::Sha256).toHex());
    for (const auto& round : team->planningRounds) {
        if (round.id != roundId)
            continue;
        for (const auto& item : round.writeReceipts) {
            const auto receipt = item.toObject();
            if (receipt.value("request_id") != request || receipt.value("actor") != sessionId)
                continue;
            if (receipt.value("fingerprint") != fingerprint ||
                receipt.value("expected_revision").toInteger(-1) != revision)
                done(refused("planning_conflict", "The request ID was already used."));
            else
                done(written(round, receipt.value("commit").toString(),
                             receipt.value("revision").toInteger()));
            return;
        }
        break;
    }
    const auto* round = team->activePlanningRound();
    if (!round || round->id != roundId || round->revision != revision) {
        done(refused("stale_revision", "The Planning round or revision changed."));
        return;
    }
    if (round->state == teams::planning::State::merging || round->worktree.isEmpty() ||
        conversation->stored.worktreePath != round->worktree ||
        planningOperations_.contains(team->id)) {
        done(refused("planning_conflict",
                     "Wait for the registered Planning checkout or pending write."));
        return;
    }
    const auto occupants = conversationsIn(round->worktree);
    for (const auto& occupant : occupants)
        if (occupant.sessionId != sessionId) {
            done(refused("planning_conflict", "Another conversation uses the Planning checkout."));
            return;
        }
    const teams::Team scope{.id = team->id,
                            .repository = team->repository,
                            .integrationBranch = team->integrationBranch};
    const QJsonObject receipt{{"actor", sessionId},
                              {"request_id", request},
                              {"fingerprint", fingerprint},
                              {"expected_revision", revision}};
    planningOperations_.insert(scope.id);
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, round = *round, markdown, sessionId,
                    generation, receipt, done = std::move(done)] {
        const auto artifact = team_git::writePlanningArtifact(scope, round, markdown);
        QMetaObject::invokeMethod(
            guard,
            [guard, teamId = scope.id, round, artifact, sessionId, generation, receipt, done] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(teamId);
                const auto caller = guard->sessions_.constFind(sessionId);
                if (caller == guard->sessions_.cend() || caller->stored.generation != generation) {
                    done(refused("forbidden", "The authoring session expired."));
                    return;
                }
                if (!artifact.error.isEmpty()) {
                    done(refused("planning_checkout_blocked", artifact.error));
                    return;
                }
                if (const auto failed = guard->teams_->recordPlanningWrite(
                        teamId, sessionId, round.id, round.revision, artifact.commit, receipt)) {
                    done(refused(failed->code, failed->message));
                    return;
                }
                done(written(round, artifact.commit,
                             round.revision + (round.commit != artifact.commit ? 1 : 0)));
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::planningTool(const QString& sessionId, const qint64 generation,
                               const QString& action, const QJsonObject& payload,
                               CommandCallback done) {
    const auto conversation = sessions_.constFind(sessionId);
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (conversation == sessions_.cend() || conversation->stored.generation != generation ||
        !team) {
        done(refused("forbidden", "The Planning member session expired."));
        return;
    }
    if (action == "write") {
        writePlanningArtifact(sessionId, generation, payload, std::move(done));
        return;
    }
    if (action == "review" || action == "merge") {
        planningHostAction(team->id, action, sessionId, payload, std::move(done));
        return;
    }
    if (action == "prepare") {
        const auto* round = team->activePlanningRound();
        if (team->member(sessionId)->role != teams::role::leader || !round ||
            round->id != payload.value("round_id").toString()) {
            done(refused("forbidden", "Only the active round's leader prepares its checkout."));
            return;
        }
        const bool ready =
            team_git::isPlanningCheckout(*team, *round, conversation->stored.worktreePath);
        if (!ready)
            refreshLeaderIntegrationCheckout(sessionId);
        done({{"ok", true},
              {"checkout_ready", ready},
              {"round", teams::planning::summary(*round, team->id)}});
        return;
    }
    if (action == "present" || action == "verdict") {
        if (planningOperations_.contains(team->id))
            done(refused("planning_conflict", "Wait for the pending Planning operation."));
        else
            done(result(*teams_, teams_->planningAction(team->id, action, payload, sessionId)));
        return;
    }
    if (action != "read") {
        done(refused("invalid_payload", "Unknown Planning agent operation."));
        return;
    }
    const auto* round = team->activePlanningRound();
    const QString role = team->member(sessionId)->role;
    const auto mayRead = [&](const teams::planning::Round& plan) {
        return role == teams::role::leader ||
               (plan.state == teams::planning::State::waitingReview && plan.reviewer == sessionId &&
                plan.reviewRequest == payload.value("review_request").toString());
    };
    if (!round || !mayRead(*round) || round->id != payload.value("round_id").toString() ||
        round->revision != payload.value("expected_revision").toInteger(-1) ||
        round->commit.isEmpty()) {
        done(refused("stale_revision", "Use the current Planning or assigned review revision."));
        return;
    }
    const teams::Team scope{.id = team->id,
                            .repository = team->repository,
                            .integrationBranch = team->integrationBranch};
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, snapshot = *round, sessionId,
                    generation, done = std::move(done)] {
        std::optional<QString> markdown;
        if (team_git::planningArtifact(scope, snapshot).commit == snapshot.commit)
            markdown = team_git::readPlanningMarkdown(scope.repository, snapshot, snapshot.commit);
        QMetaObject::invokeMethod(
            guard,
            [guard, scope, snapshot, markdown, sessionId, generation, done] {
                if (!guard)
                    return;
                const auto caller = guard->sessions_.constFind(sessionId);
                const auto* team = guard->teams_->teamOf(sessionId);
                const auto* round = team ? team->activePlanningRound() : nullptr;
                if (!markdown || caller == guard->sessions_.cend() ||
                    caller->stored.generation != generation || !round || team->id != scope.id ||
                    round->id != snapshot.id || round->revision != snapshot.revision ||
                    round->reviewRequest != snapshot.reviewRequest) {
                    done(refused("stale_revision",
                                 "The exact Planning artifact could not be read."));
                    return;
                }
                done({{"ok", true},
                      {"commit", round->commit},
                      {"path", round->path()},
                      {"markdown", *markdown}});
            },
            Qt::QueuedConnection);
    });
}

bool SessionHost::canResumePlanningMerge(const qint64 teamId) const {
    return !planningOperations_.contains(teamId);
}

void SessionHost::planningHostAction(const qint64 teamId, const QString& action,
                                     const QString& actor, const QJsonObject& payload,
                                     CommandCallback done) {
    if (!teams_ || planningOperations_.contains(teamId)) {
        done(refused("planning_conflict", "Wait for the pending Planning operation."));
        return;
    }
    // planningAction publishes the new state synchronously. Mark the operation live
    // first so observers never mistake that initial merging event for a restart.
    planningOperations_.insert(teamId);
    bool replayed = false;
    const auto preflight =
        teams_->planningAction(teamId, action, payload, actor, std::nullopt, &replayed);
    if (!preflight.ok()) {
        planningOperations_.remove(teamId);
        done(result(*teams_, preflight));
        return;
    }
    const auto* team = teams_->team(teamId);
    const auto* round = team ? team->activePlanningRound() : nullptr;
    const bool publishing = action == "review";
    const bool validState =
        round && (publishing ? (round->state == teams::planning::State::waitingOwner ||
                                round->state == teams::planning::State::waitingReview)
                             : round->state == teams::planning::State::merging);
    if ((replayed && publishing) || !round || round->id != payload.value("round_id").toString() ||
        round->revision != payload.value("expected_revision").toInteger(-1) || !validState) {
        planningOperations_.remove(teamId);
        done(result(*teams_, preflight));
        return;
    }
    const teams::Team scope{
        .id = teamId, .repository = team->repository, .integrationBranch = team->integrationBranch};
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, snapshot = *round, publishing,
                    payload, actor, done = std::move(done)] {
        const auto fact = publishing ? team_git::publishPlanningPullRequest(scope, snapshot)
                                     : team_git::readPlanningMergePreflight(scope, snapshot);
        QMetaObject::invokeMethod(
            guard,
            [guard, scope, snapshot, publishing, payload, actor, fact, done] {
                if (!guard)
                    return;
                if (!publishing) {
                    guard->applyPlanningMergePreflight(scope, snapshot, actor, fact, done);
                    return;
                }
                guard->planningOperations_.remove(scope.id);
                if (!fact.error.isEmpty()) {
                    done(refused("planning_host_unavailable", fact.error));
                    return;
                }
                const auto applied =
                    guard->teams_->planningAction(scope.id, "review", payload, actor, fact);
                done(result(*guard->teams_, applied));
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::applyPlanningMergePreflight(const teams::Team& scope,
                                              const teams::planning::Round& snapshot,
                                              const QString& actor,
                                              const teams::planning::PullRequest& fact,
                                              CommandCallback done) {
    // The owner can change permissions while the read is in flight. Recheck the live
    // team now, then fence the local authorization only through submission and its receipt.
    if (const auto error =
            teams_->beginPlanningMergeSubmission(scope.id, snapshot.id, snapshot.revision, actor)) {
        planningOperations_.remove(scope.id);
        auto observed = fact;
        observed.error = error->message;
        const auto recorded =
            teams_->planningMergeResult(scope.id, snapshot.id, snapshot.revision, observed, false);
        auto reply = refused(error->code, error->message);
        if (recorded.ok())
            reply.insert("team", result(*teams_, recorded).value("team"));
        done(reply);
        return;
    }
    const auto finish = [guard = QPointer<SessionHost>(this), scope, snapshot,
                         done](const teams::planning::PullRequest& outcome) {
        if (!guard)
            return;
        const auto applied =
            guard->teams_->planningMergeResult(scope.id, snapshot.id, snapshot.revision, outcome);
        guard->teams_->endPlanningMergeSubmission(scope.id);
        guard->planningOperations_.remove(scope.id);
        done(result(*guard->teams_, applied));
    };
    if (fact.state != "open" || !teams::planning::matches(snapshot, scope.id, fact)) {
        finish(fact);
        return;
    }
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, snapshot, fact, finish] {
        const auto outcome = team_git::submitPlanningMerge(scope, snapshot, fact);
        QMetaObject::invokeMethod(
            guard, [finish, outcome] { finish(outcome); }, Qt::QueuedConnection);
    });
}

void SessionHost::readDesktopPlan(const qint64 teamId, const QJsonObject& payload,
                                  CommandCallback done) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    const auto* round =
        team ? team->planningRoundById(payload.value("round_id").toString()) : nullptr;
    if (!round || round->revision != payload.value("expected_revision").toInteger(-1) ||
        round->commit.isEmpty() || round->repository.isEmpty()) {
        done(refused("stale_revision",
                     "The recorded Planning artifact is unavailable at this revision."));
        return;
    }
    teamGit_.start([guard = QPointer<SessionHost>(this), teamId, snapshot = *round,
                    done = std::move(done)] {
        const auto markdown =
            team_git::readPlanningMarkdown(snapshot.repository, snapshot, snapshot.commit);
        QMetaObject::invokeMethod(
            guard,
            [guard, teamId, snapshot, markdown, done] {
                if (!guard)
                    return;
                const auto* currentTeam = guard->teams_->team(teamId);
                const auto* recorded =
                    currentTeam ? currentTeam->planningRoundById(snapshot.id) : nullptr;
                if (!markdown || !recorded || recorded->revision != snapshot.revision ||
                    recorded->commit != snapshot.commit) {
                    done(
                        refused("stale_revision",
                                "The recorded Planning artifact is unavailable at this revision."));
                    return;
                }
                done({{"ok", true},
                      {"commit", snapshot.commit},
                      {"path", snapshot.path()},
                      {"repository", snapshot.repository},
                      {"markdown", *markdown},
                      {"read_only", true}});
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
