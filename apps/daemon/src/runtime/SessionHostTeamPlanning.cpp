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

QJsonObject planDocument(const teams::Team& team) {
    return {{"ok", true},
            {"revision", team.planRevision},
            {"markdown", team.planMarkdown},
            {"file_name", "team-plan.md"}};
}

} // namespace

void SessionHost::teamPlanDocument(qint64 teamId, const QString& actor, bool write,
                                   const QJsonObject& payload, CommandCallback done) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team || !team->planningDocument) {
        done(refused("plan_unavailable", "This team has no Markdown plan."));
        return;
    }
    const auto* member = team->member(actor);
    if (actor != "user" && (!member || member->role != teams::role::leader)) {
        done(refused("forbidden", "Only the owner and the leader can access the plan."));
        return;
    }
    if (write) {
        if (!payload.value("markdown").isString()) {
            done(refused("invalid_payload", "Supply plan Markdown."));
            return;
        }
        const auto applied =
            teams_->savePlanDocument(teamId, payload.value("expected_revision").toInteger(-1),
                                     payload.value("markdown").toString(), actor);
        done(applied.ok() ? planDocument(*teams_->team(teamId))
                          : refused(applied.error->code, applied.error->message));
        return;
    }
    if (team->planRevision == 0) {
        for (auto it = team->planningRounds.crbegin(); it != team->planningRounds.crend(); ++it) {
            if (it->commit.isEmpty() || it->repository.isEmpty())
                continue;
            readDesktopPlan(
                teamId, {{"round_id", it->id}, {"expected_revision", it->revision}},
                [this, teamId, actor, done](const QJsonObject& previous) {
                    const auto* current = teams_->team(teamId);
                    const auto* member = current ? current->member(actor) : nullptr;
                    if (!current || !current->planningDocument ||
                        (actor != "user" && (!member || member->role != teams::role::leader))) {
                        done(refused("forbidden", "The plan or team membership changed."));
                        return;
                    }
                    auto document = planDocument(*current);
                    if (current->planRevision == 0) {
                        if (previous.value("ok").toBool())
                            document.insert("markdown", previous.value("markdown"));
                        else
                            document.insert("previous_unavailable", true);
                    }
                    done(document);
                });
            return;
        }
    }
    done(planDocument(*team));
}

void SessionHost::writePlanningArtifact(const QString& sessionId, const qint64 generation,
                                        const QJsonObject& payload, CommandCallback done) {
    // Git writes the plan off the event loop, which an update must not cut into.
    if (updateHeld_) {
        done(heldForUpdateError());
        return;
    }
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

namespace {

// A malformed argument is named here, so it never reads as a stale round. Nothing is filled in
// for the caller.
QString planningNumberProblem(const QJsonObject& payload) {
    if (payload.value("number").toInteger(-1) >= 1)
        return {};
    return QStringLiteral("%1Set \"number\" to the integer plan_pull_request.number from team_get.")
        .arg(payload.contains("round") ? QStringLiteral("There is no \"round\" argument. ")
                                       : QString{});
}

QString planningTargetArgumentProblem(const QJsonObject& payload) {
    const QUrl repository(payload.value("repository").toString(), QUrl::StrictMode);
    if (!repository.isValid() || repository.scheme() != "https" || repository.host().isEmpty() ||
        !repository.userInfo().isEmpty() ||
        repository.path().split(u'/', Qt::SkipEmptyParts).size() != 2)
        return QStringLiteral(
                   "%1Set \"repository\" to the full HTTPS URL of the repository, such as "
                   "https://host/owner/name.")
            .arg(payload.contains("repository_url")
                     ? QStringLiteral("There is no \"repository_url\" argument. ")
                     : QString{});
    for (const auto* branch : {"head", "base"})
        if (payload.value(branch).toString().isEmpty())
            return QStringLiteral("Set \"%1\" to a branch name.").arg(branch);
    return {};
}

} // namespace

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
    if (action.startsWith("sdd_")) {
        sddPlanningTool(sessionId, generation, action.sliced(4), payload, std::move(done));
        return;
    }
    if (action == "review_offer") {
        // Anyone else, or a closed Planning, is refused by offerPlanReview whatever they send.
        if (team->planningPullRequestOpen() &&
            team->member(sessionId)->role == teams::role::leader) {
            if (const auto problem = planningNumberProblem(payload); !problem.isEmpty()) {
                done(refused("invalid_payload", problem));
                return;
            }
        }
        const qint64 teamId = team->id;
        teams_->offerPlanReview(
            sessionId, payload.value("number").toInteger(-1),
            payload.value("head_commit").toString(),
            [teamId, done = std::move(done)](const std::optional<teams::TeamError>& error,
                                             const QString& decisionId) {
                done(error ? refused(error->code, error->message)
                           : QJsonObject{{"ok", true},
                                         {"team_id", QString::number(teamId)},
                                         {"decision_id", decisionId}});
            });
        return;
    }
    if (action == "pr_preflight") {
        if (!team->planningPullRequestOpen() ||
            team->member(sessionId)->role != teams::role::leader) {
            done(refused("forbidden",
                         "Only the active PR Planning leader can check its pull request target."));
            return;
        }
        auto problem = planningNumberProblem(payload);
        if (problem.isEmpty())
            problem = planningTargetArgumentProblem(payload);
        if (!problem.isEmpty()) {
            done(refused("invalid_payload", problem));
            return;
        }
        if (payload.value("number").toInteger() != team->planNumber) {
            done(refused("stale_revision", "\"number\" is not the current Planning round. Read "
                                           "plan_pull_request.number with team_get."));
            return;
        }
        const auto snapshot = *team;
        const auto checkout = conversation->stored.worktreePath;
        const auto contextRevision = conversation->stored.contextRevision;
        teamGit_.start([guard = QPointer<SessionHost>(this), snapshot, checkout, contextRevision,
                        sessionId, generation, payload, done = std::move(done)] {
            const auto problem =
                team_git::checkPlanningPullRequestTarget(snapshot, checkout, payload);
            if (!guard)
                return;
            QMetaObject::invokeMethod(
                guard,
                [guard, snapshot, contextRevision, sessionId, generation, problem,
                 done = std::move(done)] {
                    if (!guard)
                        return;
                    const auto* live = guard->teams_->teamOf(sessionId);
                    const auto session = guard->sessions_.constFind(sessionId);
                    if (!live || live->id != snapshot.id || !live->planningPullRequestOpen() ||
                        live->planNumber != snapshot.planNumber ||
                        live->repository != snapshot.repository ||
                        live->integrationBranch != snapshot.integrationBranch ||
                        live->planSdd.value("repository_id") !=
                            snapshot.planSdd.value("repository_id") ||
                        session == guard->sessions_.cend() ||
                        session->stored.generation != generation ||
                        session->stored.contextRevision != contextRevision ||
                        live->member(sessionId)->role != teams::role::leader)
                        return done(refused(
                            "stale_context",
                            "Planning changed. Check the current round and checkout again."));
                    done(problem.isEmpty() ? QJsonObject{{"ok", true}}
                                           : refused("wrong_planning_target", problem));
                },
                Qt::QueuedConnection);
        });
        return;
    }
    if (team->planningDocument) {
        done(refused("planning_retired", "Plans are pull requests: the owner opens planning "
                                         "and you commit the plan on its branch. Task commands "
                                         "apply directly."));
        return;
    }
    if (action == "write") {
        writePlanningArtifact(sessionId, generation, payload, std::move(done));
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
    if (action == "present") {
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
    if (team->member(sessionId)->role != teams::role::leader) {
        done(refused("forbidden", "Only the active round's leader reads the plan as an agent."));
        return;
    }
    if (!round || round->id != payload.value("round_id").toString() ||
        round->revision != payload.value("expected_revision").toInteger(-1) ||
        round->commit.isEmpty()) {
        done(refused("stale_revision", "Use the current Planning revision."));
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
                    round->commit != snapshot.commit ||
                    team->member(sessionId)->role != teams::role::leader) {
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

void SessionHost::finalizePlanning(const qint64 teamId, const QJsonObject& payload,
                                   CommandCallback done) {
    // Refused before the merge intent is recorded: the owner asks again after the update.
    if (updateHeld_) {
        done(heldForUpdateError());
        return;
    }
    if (!teams_ || planningOperations_.contains(teamId)) {
        done(refused("planning_conflict", "Wait for the pending Planning operation."));
        return;
    }
    // Mark the operation live before publishing the durable merge intent.
    planningOperations_.insert(teamId);
    const auto preflight = teams_->planningAction(teamId, "merge", payload, "user");
    const auto* team = teams_->team(teamId);
    const auto* round = team ? team->activePlanningRound() : nullptr;
    if (!preflight.ok() || !round || round->id != payload.value("round_id").toString() ||
        round->revision != payload.value("expected_revision").toInteger(-1) ||
        round->state != teams::planning::State::merging) {
        planningOperations_.remove(teamId);
        done(result(*teams_, preflight));
        return;
    }
    const teams::Team scope{
        .id = teamId, .repository = team->repository, .integrationBranch = team->integrationBranch};
    teamGit_.start(
        [guard = QPointer<SessionHost>(this), scope, snapshot = *round, done = std::move(done)] {
            const auto fact = team_git::readPlanningMergePreflight(scope, snapshot);
            QMetaObject::invokeMethod(
                guard,
                [guard, scope, snapshot, fact, done] {
                    if (guard)
                        guard->applyPlanningMergePreflight(scope, snapshot, fact, done);
                },
                Qt::QueuedConnection);
        });
}

void SessionHost::applyPlanningMergePreflight(const teams::Team& scope,
                                              const teams::planning::Round& snapshot,
                                              const teams::planning::PullRequest& fact,
                                              CommandCallback done) {
    // Save the discovered PR identity before any merge request can reach the host.
    if (const auto error =
            teams_->beginPlanningMergeSubmission(scope.id, snapshot.id, snapshot.revision, fact)) {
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
    auto pinned = snapshot;
    if (pinned.pullRequest.isEmpty())
        pinned.pullRequest = fact.url;
    if (fact.state != "open" || !teams::planning::matches(pinned, scope.id, fact)) {
        finish(fact);
        return;
    }
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, pinned, fact, finish] {
        const auto outcome = team_git::submitPlanningMerge(scope, pinned, fact);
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
