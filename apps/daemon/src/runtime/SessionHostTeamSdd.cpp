// SPDX-License-Identifier: MPL-2.0
#include "runtime/SessionHost.h"

#include "runtime/TeamGit.h"
#include "runtime/TeamSddSnapshot.h"
#include "teams/sdd/ArtifactReader.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

namespace faifocode::daemon {
namespace {

namespace planning = teams::planning;

QJsonObject refused(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QStringList changedPaths(const QJsonObject& before, const QJsonObject& after) {
    QStringList changed;
    for (const auto& path : before.keys() + after.keys())
        if (before.value(path) != after.value(path) && !changed.contains(path))
            changed.append(path);
    changed.sort();
    if (changed.size() > 8) {
        const auto more = changed.size() - 8;
        changed = changed.first(8);
        changed.append(QStringLiteral("and %1 more paths").arg(more));
    }
    return changed;
}

QJsonObject ownerValidation(const QJsonObject& status) {
    QJsonObject result = status;
    QJsonArray diagnostics;
    for (const auto& entry : status.value("diagnostics").toArray()) {
        const auto diagnostic = entry.toObject();
        const auto path = diagnostic.value("path").toString();
        const auto line = diagnostic.value("line").toInteger(-1);
        // The reader bounds both file content and diagnostic count. Keep only locations in
        // the checkout and omit raw byte offsets from the owner-facing record.
        if (path.isEmpty() || QDir::isAbsolutePath(path) || QDir::cleanPath(path) != path ||
            path == "." || path == ".." || path.startsWith("../") || path.contains(u'\\') ||
            line < 0 || line > teams::sdd::detail::maximumLines)
            continue;
        QJsonObject item{{"path", path}, {"line", line}};
        for (const auto* key : {"id", "remedy", "message"})
            if (diagnostic.contains(key))
                item.insert(key, diagnostic.value(key));
        diagnostics.append(item);
    }
    result.insert("diagnostics", diagnostics);
    return result;
}

} // namespace

void SessionHost::sddPlanningTool(const QString& sessionId, qint64 generation,
                                  const QString& action, const QJsonObject& payload,
                                  CommandCallback done) {
    const auto caller = sessions_.constFind(sessionId);
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const auto* member = team ? team->member(sessionId) : nullptr;
    if (caller == sessions_.cend() || caller->stored.generation != generation || !member ||
        member->role != teams::role::leader) {
        done(refused("forbidden", "Only the authenticated Planning leader may check the change."));
        return;
    }
    if (action == "handoff") {
        sddHandoff(team->id, sessionId, generation, payload, std::move(done));
        return;
    }
    const bool declare = action == "declare";
    const bool read = action == "status";
    const auto requestVersion = payload.value(planning::sddVersionKey);
    const bool amended = payload.contains("amends_round") || payload.contains("amends_revision");
    const bool hasBindings = payload.contains("amends_bindings");
    if ((!declare && !read && action != "check") ||
        !planning::validSddVersion(planning::specDrivenWorkflow, requestVersion) ||
        (hasBindings && (!amended || !payload.value("amends_bindings").isObject())) ||
        (amended &&
         (!declare || requestVersion != 2 || payload.value("amends_round").toInteger() <= 0 ||
          payload.value("amends_revision").toInteger() <= 0)) ||
        payload.size() != (declare ? 4
                           : read  ? 2
                                   : 3) +
                              payload.contains(planning::sddVersionKey) + (amended ? 2 : 0) +
                              hasBindings) {
        done(refused("invalid_payload", "Supply the round number, revision and exact head."));
        return;
    }
    const bool v2 = requestVersion == 2;
    const auto number = payload.value("number").toInteger(-1);
    const auto revision = payload.value("expected_revision");
    QJsonObject record = team->planSdd;
    if (read && v2 && number > 0 && number != team->planNumber) {
        record = {};
        for (const auto& prior : team->planSddHistory)
            if (prior.toObject().value("number") == number) {
                record = prior.toObject();
                break;
            }
    }
    if (record.isEmpty() || number <= 0 || revision.toInteger(-1) < 0 ||
        ((!read || !v2) && (!team->planningPullRequestOpen() || team->planNumber != number))) {
        done(refused("stale_revision", "Use the current Spec-driven Planning round."));
        return;
    }
    if (planning::sddVersion(record) != (v2 ? 2 : 1)) {
        done(refused("sdd_version_mismatch", "Use the round's Spec-driven format."));
        return;
    }
    if (read) {
        record = planning::sddRecordAt(record, revision);
        if (record.isEmpty()) {
            done(refused("stale_revision", "That Spec-driven revision is unavailable."));
            return;
        }
        if (v2)
            record = planning::sddDetails(record, number);
        else
            record.remove("validation");
        done({{"ok", true}, {"number", number}, {"sdd", record}});
        return;
    }
    if (record.value("revision") != revision) {
        done(refused("stale_revision", "Use the current Spec-driven revision."));
        return;
    }
    if (updateHeld_) {
        done(heldForUpdateError());
        return;
    }
    const auto identityKey = v2 ? "feature_id" : "change_id";
    const auto change = (declare ? payload : record).value(identityKey).toString();
    const auto head = payload.value("head_commit").toString();
    if (!(v2 ? teams::sdd::spec_kit::validFeatureId(change)
             : teams::sdd::detail::validId(change))) {
        done(refused("invalid_payload", v2 ? "Select one valid Spec Kit feature ID."
                                           : "Select one change using a valid change ID."));
        return;
    }
    const auto checkout = caller->stored.worktreePath;
    const auto savedAmendment = record.value("amendment").toObject();
    const auto bindings =
        (declare ? payload.value("amends_bindings") : savedAmendment.value("bindings")).toObject();
    const auto baseRound =
        (declare ? payload.value("amends_round") : savedAmendment.value("round")).toInteger();
    const auto baseRevision =
        (declare ? payload.value("amends_revision") : savedAmendment.value("revision")).toInteger();
    const auto base = teams::TeamCoordinator::sddApprovedRound(*team, baseRound, baseRevision);
    if (baseRound > 0 &&
        (base.isEmpty() || baseRound >= number || base.value("repository") != team->repository ||
         base.value("integration_branch") != team->integrationBranch ||
         (!declare && base.value("merge_commit") != savedAmendment.value("merge_commit")))) {
        done(refused("invalid_amendment_base",
                     "Use an earlier approved Spec Kit revision in this repository."));
        return;
    }
    if (planningOperations_.contains(team->id)) {
        done(refused("planning_conflict", "Wait for the pending Planning operation."));
        return;
    }
    planningOperations_.insert(team->id);
    teamGit_.start([guard = QPointer<SessionHost>(this), snapshot = *team, sessionId, generation,
                    checkout, change, head, declare, v2, base, baseRound, bindings,
                    done = std::move(done)] {
        auto error = team_git::checkSddCheckout(snapshot, checkout, head);
        auto identity =
            error.isEmpty() ? team_git::completionOrigin(snapshot.repository) : std::nullopt;
        team_git::SddSnapshot inspection;
        QJsonObject amendment;
        if (!base.isEmpty()) {
            if (!identity || base.value("repository_id") != *identity) {
                error = "wrong_repository";
            } else {
                amendment = {{"round", baseRound},
                             {"revision", base.value("revision")},
                             {"feature_id", base.value("feature_id")},
                             {"merge_commit", base.value("merge_commit")}};
                if (!bindings.isEmpty())
                    amendment.insert("bindings", bindings);
            }
        }
        if (error.isEmpty() && (!declare || !bindings.isEmpty())) {
            inspection = v2 ? team_git::readSpecKitSnapshot(snapshot, head, change)
                            : team_git::readSddSnapshot(snapshot, head, change);
            error = inspection.error;
            if (!base.isEmpty() && inspection.valid && inspection.feature) {
                const auto prior =
                    team_git::readSpecKitSnapshot(snapshot, base.value("merge_commit").toString(),
                                                  base.value("feature_id").toString());
                if (!prior.valid || !prior.feature ||
                    prior.artifacts != base.value("artifacts").toObject() ||
                    prior.baselines != base.value("baselines").toObject()) {
                    error = "amendment_base_drift";
                } else {
                    auto preview = teams::sdd::spec_kit::describeAmendment(
                        *prior.feature, *inspection.feature,
                        prior.baselines != inspection.baselines);
                    auto groups = preview.value("groups").toArray();
                    const auto links = base.value("task_links").toObject();
                    for (qsizetype index = 0; index < groups.size(); ++index) {
                        auto group = groups.at(index).toObject();
                        const auto task =
                            links.value(group.value("id").toString()).toObject().value("task");
                        if (task.isString()) {
                            group.insert("previous_task", task);
                            if (const auto* current = snapshot.task(task.toString()))
                                group.insert("previous_state", current->state);
                        }
                        if (const auto proposed = bindings.value(group.value("id").toString());
                            proposed.isString())
                            group.insert("adopt_task", proposed);
                        groups.replace(index, group);
                    }
                    preview.insert("groups", groups);
                    amendment.insert("preview", preview);
                }
            }
        }
        if (error.isEmpty())
            error = team_git::checkSddCheckout(snapshot, checkout, head);
        if (error.isEmpty() && team_git::completionOrigin(snapshot.repository) != identity)
            error = "wrong_repository";
        QMetaObject::invokeMethod(
            guard,
            [guard, snapshot, sessionId, generation, checkout, change, head, declare, v2, done,
             identity, inspection, amendment, error] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(snapshot.id);
                const auto caller = guard->sessions_.constFind(sessionId);
                if (caller == guard->sessions_.cend() || caller->stored.generation != generation ||
                    caller->stored.worktreePath != checkout) {
                    done(refused("stale_checkout", "The Planning session or checkout changed."));
                    return;
                }
                if (!error.isEmpty()) {
                    done(refused(error, "The exact Spec-driven snapshot could not be read."));
                    return;
                }
                if (!identity) {
                    done(refused("origin_unavailable", "The repository origin could not be read."));
                    return;
                }
                const auto result = guard->teams_->recordSddCheck(
                    snapshot, sessionId, change, *identity, head, !declare, inspection.valid,
                    ownerValidation(inspection.status), inspection.artifacts, inspection.baselines,
                    amendment);
                if (!result.ok()) {
                    done(refused(result.error->code, result.error->message));
                    return;
                }
                const auto* team = guard->teams_->team(snapshot.id);
                auto record = team->planSdd;
                if (v2)
                    record = planning::sddDetails(record, team->planNumber);
                else
                    record.remove("validation");
                done({{"ok", true},
                      {"number", team->planNumber},
                      {"sdd", record},
                      {"validation", v2 ? ownerValidation(inspection.status) : inspection.status}});
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::dispatchApprovedSdd(qint64 teamId) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team || teams_->isDeleting(teamId))
        return;
    const auto request = teams::TeamCoordinator::approvedSddHandoffRequest(*team);
    if (request.value("state") != "pending")
        return;
    if (planningOperations_.contains(teamId)) {
        QTimer::singleShot(1000, this, [this, teamId] { dispatchApprovedSdd(teamId); });
        return;
    }
    if (!team->leaderWritesRequirements) {
        teams_->recordApprovedSddHandoffResult(
            teamId, request,
            refused("owner_required", "The owner must confirm the approved handoff."));
        return;
    }
    const auto* leader = team->memberWithRole(teams::role::leader);
    const auto conversation = leader ? teamConversation(leader->sessionId) : std::nullopt;
    if (!conversation) {
        teams_->recordApprovedSddHandoffResult(
            teamId, request, refused("leader_unavailable", "The Planning leader is unavailable."));
        return;
    }
    sddHandoff(teamId, conversation->sessionId, conversation->generation, request,
               [this, teamId, request](const QJsonObject& result) {
                   teams_->recordApprovedSddHandoffResult(teamId, request, result);
               });
}

void SessionHost::sddHandoff(qint64 teamId, const QString& actor, qint64 generation,
                             const QJsonObject& payload, CommandCallback done) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    if (team && teams_->isDeleting(teamId))
        return done(refused("team_deleting", "This team is being deleted."));
    const auto number = payload.value("number").toInteger(-1);
    const auto scope = team ? teams::TeamCoordinator::sddHandoffRound(*team, number) : std::nullopt;
    if (!scope ||
        scope->planSdd.value("revision").toInteger() !=
            payload.value("expected_revision").toInteger(-1) ||
        scope->planSdd.value("merge_commit") != payload.value("merge_commit"))
        return done(refused("stale_revision", "Use the exact approved Planning round."));
    const auto requestVersion = payload.value(planning::sddVersionKey);
    const auto version = planning::sddVersion(scope->planSdd);
    if (version == 0 || (requestVersion.isUndefined() ? version != 1 : requestVersion != version))
        return done(refused("sdd_version_mismatch", "Use the approved round's format."));
    if (actor != "user" && (!team->leaderWritesRequirements || number != team->planNumber))
        return done(refused("forbidden", "The owner must confirm the approved handoff."));
    if (updateHeld_)
        return done(heldForUpdateError());
    if (planningOperations_.contains(teamId))
        return done(refused("planning_conflict", "Wait for the pending Planning operation."));
    planningOperations_.insert(teamId);
    const auto snapshot = *scope;
    const QPointer<SessionHost> guard(this);
    teamGit_.start([guard, snapshot, actor, generation, version, done] {
        const auto record = snapshot.planSdd;
        const auto pinned = record.value("repository_id").toString();
        const auto origin = team_git::completionOrigin(snapshot.repository);
        const bool bound = !pinned.isEmpty() && origin == std::optional(pinned);
        const auto readSnapshot =
            version == 2 ? team_git::readSpecKitSnapshot : team_git::readSddSnapshot;
        const auto identity = record.value(version == 2 ? "feature_id" : "change_id").toString();
        const auto merge = record.value("merge_commit").toString();
        const auto inspection =
            bound ? readSnapshot(snapshot, merge, identity) : team_git::SddSnapshot{};
        const auto observedHead = bound ? team_git::taskIntegrationTip(snapshot) : QString{};
        auto verifiedBase = merge;
        QString snapshotProblem;
        if (bound && observedHead.isEmpty())
            snapshotProblem = QStringLiteral("Cannot resolve the task checkout integration tip.");
        if (!observedHead.isEmpty() && observedHead != merge && inspection.error.isEmpty()) {
            const auto behind = team_git::isAncestor(snapshot.repository, observedHead, merge);
            if (behind != std::optional(true)) {
                const auto ahead = team_git::isAncestor(snapshot.repository, merge, observedHead);
                if (ahead != std::optional(true)) {
                    snapshotProblem =
                        QStringLiteral("Cannot verify integration ancestry between %1 and %2.")
                            .arg(merge, observedHead);
                } else {
                    const auto current = readSnapshot(snapshot, observedHead, identity);
                    if (!current.error.isEmpty()) {
                        snapshotProblem =
                            QStringLiteral("Cannot read integration snapshot %1 (%2).")
                                .arg(observedHead, current.error);
                    } else {
                        const auto changed = changedPaths(inspection.artifacts, current.artifacts) +
                                             changedPaths(inspection.baselines, current.baselines);
                        if (!changed.isEmpty())
                            snapshotProblem = QStringLiteral("Integration snapshot %1 changes %2.")
                                                  .arg(observedHead, changed.join(", "));
                        else
                            verifiedBase = observedHead;
                    }
                }
            }
        }
        const bool sameOrigin = bound && team_git::completionOrigin(snapshot.repository) == origin;
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, snapshot, actor, generation, done, inspection, sameOrigin, snapshotProblem,
             verifiedBase, version] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(snapshot.id);
                if (guard->teams_->isDeleting(snapshot.id))
                    return done(refused("team_deleting", "This team is being deleted."));
                if (actor != "user") {
                    const auto session = guard->sessions_.constFind(actor);
                    const auto* live = guard->teams_->team(snapshot.id);
                    const auto* member = live ? live->member(actor) : nullptr;
                    if (session == guard->sessions_.cend() ||
                        session->stored.generation != generation || !member ||
                        member->role != teams::role::leader)
                        return done(refused("forbidden", "The Planning member session expired."));
                    if (!live->leaderWritesRequirements)
                        return done(
                            refused("forbidden", "The owner must confirm the approved handoff."));
                }
                if (guard->updateHeld_)
                    return done(guard->heldForUpdateError());
                const auto drift = [&](const QString& code, const QString& message) {
                    guard->teams_->noteSddHandoffDrift(snapshot, message);
                    done(refused(code, message));
                };
                if (!sameOrigin)
                    return drift("wrong_repository",
                                 "The origin differs from the approved repository.");
                if (!snapshotProblem.isEmpty())
                    return drift("snapshot_changed", snapshotProblem);
                if (!inspection.error.isEmpty())
                    return done(
                        refused(inspection.error, "The approved Git snapshot is unavailable."));
                if (inspection.artifacts != snapshot.planSdd.value("artifacts").toObject() ||
                    inspection.baselines != snapshot.planSdd.value("baselines").toObject())
                    return drift("snapshot_changed",
                                 "The files differ from the approved Git snapshot.");
                if (!inspection.valid) {
                    if (inspection.feature && !inspection.feature->issues.isEmpty()) {
                        const auto& issue = inspection.feature->issues.first();
                        guard->teams_->noteSddHandoffDrift(snapshot,
                                                           QStringLiteral("%1:%2 %3 %4")
                                                               .arg(issue.source.path)
                                                               .arg(issue.source.line)
                                                               .arg(issue.id, issue.remedy));
                    }
                    return done({{"ok", false},
                                 {"error_code", "sdd_invalid_handoff"},
                                 {"error_message",
                                  "The approved checklist no longer maps to valid Team tasks."},
                                 {"validation", inspection.status}});
                }
                const auto validation =
                    inspection.feature ? teams::sdd::spec_kit::describeHandoff(*inspection.feature)
                                       : inspection.validation;
                const auto result = guard->teams_->handoffSdd(
                    snapshot, actor, validation, version == 2 ? verifiedBase : QString{});
                if (!result.ok()) {
                    if (result.error->code == "sdd_handoff_conflict")
                        return drift(result.error->code, result.error->message);
                    return done(refused(result.error->code, result.error->message));
                }
                const auto* live = guard->teams_->team(snapshot.id);
                const auto completed =
                    live ? teams::TeamCoordinator::sddHandoffRound(*live, snapshot.planNumber)
                         : std::nullopt;
                if (!completed)
                    return done(refused("stale_revision", "The approved Planning round changed."));
                if (live->planNumber == snapshot.planNumber)
                    guard->teams_->recordApprovedSddHandoffResult(
                        snapshot.id, teams::TeamCoordinator::approvedSddHandoffRequest(snapshot),
                        {{"ok", true}});
                done({{"ok", true}, {"task_links", completed->planSdd.value("task_links")}});
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::prepareSddArchive(qint64 teamId, const QString& taskId, CommandCallback done) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    const auto* task = team ? team->task(taskId) : nullptr;
    if (!task || task->state != teams::state::inProgress || task->worktree.isEmpty())
        return done(
            refused("sdd_archive_not_ready", "Start the archive task in its own checkout."));
    const auto round = teams::TeamCoordinator::sddArchiveRound(*team, taskId);
    const auto items = teams::TeamCoordinator::sddArchiveItems(*team, round);
    if (items.isEmpty())
        return done(refused("sdd_archive_not_ready", "The approved delivery evidence is missing."));
    if (updateHeld_)
        return done(heldForUpdateError());
    if (planningOperations_.contains(teamId))
        return done(refused("planning_conflict", "Wait for the pending Planning operation."));
    planningOperations_.insert(teamId);
    teamGit_.start([guard = QPointer<SessionHost>(this), team = *team, task = *task, round, items,
                    use = checkoutUse(), done = std::move(done)] {
        const auto identity = round.value("repository_id").toString();
        const auto ref = QStringLiteral("refs/remotes/origin/%1").arg(team.integrationBranch);
        const auto integration = [&]() {
            return team_git::inspect(team.repository, {"rev-parse", "--verify", ref})
                .value_or(QString{})
                .trimmed();
        };
        QString problem, base, head;
        team_git::SddArchivePlan plan;
        if (identity.isEmpty() ||
            team_git::completionOrigin(team.repository) != std::optional(identity) ||
            team_git::fetchIntegration(team) != team_git::IntegrationFetch::fetched ||
            team_git::completionOrigin(team.repository) != std::optional(identity)) {
            problem = "archive_integration_unavailable";
        } else {
            base = integration();
            const auto deliveries = teams::TeamCoordinator::sddArchiveDeliveryMerges(team, round);
            for (const auto& merge : deliveries)
                if (team_git::isAncestor(team.repository, merge, base) != std::optional(true))
                    problem = "archive_delivery_missing";
            if (problem.isEmpty()) {
                plan = team_git::planSddArchive(team, round, base, items);
                problem = plan.error;
                head = team_git::inspect(task.worktree, {"rev-parse", "--verify", "HEAD"})
                           .value_or(QString{})
                           .trimmed();
                if (problem.isEmpty() && head != base)
                    problem = team_git::verifySddArchiveCommit(team.repository, base, head, plan);
            }
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, team, task, round, items, use, done, ref, base, head, plan, problem] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(team.id);
                if (!problem.isEmpty())
                    return done(
                        refused(problem, "The approved archive inputs could not be verified."));
                if (guard->updateHeld_)
                    return done(guard->heldForUpdateError());
                const auto* live = guard->teams_->team(team.id);
                const auto* current = live ? live->task(task.id) : nullptr;
                if (!current || current->worktree != task.worktree ||
                    current->branch != task.branch ||
                    teams::TeamCoordinator::sddArchiveRound(*live, task.id) != round ||
                    teams::TeamCoordinator::sddArchiveItems(*live, round) != items)
                    return done(refused("stale_revision", "The archive task or evidence changed."));
                if (QFileInfo(task.worktree).canonicalFilePath() != task.worktree ||
                    QFileInfo(team.repository).canonicalFilePath() == task.worktree ||
                    QFileInfo(team_git::repositoryOf(task.worktree)).canonicalFilePath() !=
                        QFileInfo(team.repository).canonicalFilePath())
                    return done(
                        refused("wrong_checkout", "Use the archive task's linked checkout."));
                const CheckoutUse::Move move(*use, task.worktree);
                if (!move.held())
                    return done(
                        refused("checkout_busy", "Wait until the archive checkout is idle."));
                const auto read = [](const QString& directory, const QStringList& arguments) {
                    return team_git::inspect(directory, arguments).value_or(QString{}).trimmed();
                };
                if (task.branch.isEmpty() ||
                    read(task.worktree, {"symbolic-ref", "--quiet", "HEAD"}) !=
                        "refs/heads/" + task.branch)
                    return done(refused("wrong_checkout", "Use the archive task's own branch."));
                if (read(task.worktree, {"rev-parse", "--verify", "HEAD"}) != head ||
                    read(team.repository, {"rev-parse", "--verify", ref}) != base ||
                    !team_git::inspect(task.worktree, {"diff", "--cached", "--quiet"}))
                    return done(refused(
                        "archive_base_changed",
                        "Update the archive branch to integration and clear staged changes."));
                const auto archive = round.value("archive").toObject();
                const bool alreadyCommitted = head != base;
                const bool retry = alreadyCommitted || archive.value("base_commit") == base;
                if (alreadyCommitted &&
                    !team_git::inspect(task.worktree, {"diff", "--quiet", "HEAD"}))
                    return done(refused("archive_worktree_changed",
                                        "Use the clean rebased archive commit."));
                auto error = team_git::writeSddArchive(task.worktree, plan, retry, true);
                if (!error.isEmpty())
                    return done(refused(error, "The archive worktree has unexpected contents."));
                const auto result =
                    guard->teams_->prepareSddArchive(team.id, task.id, "user", round, base);
                if (!result.ok())
                    return done(refused(result.error->code, result.error->message));
                if (!alreadyCommitted)
                    error = team_git::writeSddArchive(task.worktree, plan, retry);
                if (!error.isEmpty())
                    return done(
                        refused(error, "Retry preparation on the same base to resume the write."));
                done({{"ok", true},
                      {"task_id", task.id},
                      {"base_commit", base},
                      {"path", archive.value("path")}});
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
