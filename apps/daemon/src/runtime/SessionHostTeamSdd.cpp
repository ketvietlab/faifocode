// SPDX-License-Identifier: MPL-2.0
#include "runtime/SessionHost.h"

#include "runtime/TeamGit.h"
#include "runtime/TeamSddSnapshot.h"
#include "teams/sdd/ArtifactReader.h"

#include <QDir>
#include <QJsonArray>
#include <QPointer>

namespace faifocode::daemon {
namespace {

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
        diagnostics.append(
            QJsonObject{{"path", path}, {"line", line}, {"message", diagnostic.value("message")}});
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
    if ((!declare && !read && action != "check") || payload.size() != (declare ? 4
                                                                       : read  ? 2
                                                                               : 3)) {
        done(refused("invalid_payload", "Supply the round number, revision and exact head."));
        return;
    }
    if (!team->planningPullRequestOpen() || team->planSdd.isEmpty() ||
        team->planNumber != payload.value("number").toInteger(-1) ||
        team->planSdd.value("revision").toInteger() !=
            payload.value("expected_revision").toInteger(-1)) {
        done(refused("stale_revision", "Use the current Spec-driven Planning round."));
        return;
    }
    if (read) {
        auto record = team->planSdd;
        record.remove("validation");
        done({{"ok", true}, {"number", team->planNumber}, {"sdd", record}});
        return;
    }
    if (updateHeld_) {
        done(heldForUpdateError());
        return;
    }
    const auto change = declare ? payload.value("change_id").toString()
                                : team->planSdd.value("change_id").toString();
    const auto head = payload.value("head_commit").toString();
    if (!teams::sdd::detail::validId(change)) {
        done(refused("invalid_payload", "Select one change using a valid change ID."));
        return;
    }
    const auto checkout = caller->stored.worktreePath;
    if (planningOperations_.contains(team->id)) {
        done(refused("planning_conflict", "Wait for the pending Planning operation."));
        return;
    }
    planningOperations_.insert(team->id);
    teamGit_.start([guard = QPointer<SessionHost>(this), snapshot = *team, sessionId, generation,
                    checkout, change, head, declare, done = std::move(done)] {
        auto error = team_git::checkSddCheckout(snapshot, checkout, head);
        auto identity =
            error.isEmpty() ? team_git::completionOrigin(snapshot.repository) : std::nullopt;
        team_git::SddSnapshot inspection;
        if (error.isEmpty() && !declare) {
            inspection = team_git::readSddSnapshot(snapshot, head, change);
            error = inspection.error;
        }
        if (error.isEmpty())
            error = team_git::checkSddCheckout(snapshot, checkout, head);
        if (error.isEmpty() && team_git::completionOrigin(snapshot.repository) != identity)
            error = "wrong_repository";
        QMetaObject::invokeMethod(
            guard,
            [guard, snapshot, sessionId, generation, checkout, change, head, declare, done,
             identity, inspection, error] {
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
                    ownerValidation(inspection.status));
                if (!result.ok()) {
                    done(refused(result.error->code, result.error->message));
                    return;
                }
                const auto* team = guard->teams_->team(snapshot.id);
                auto record = team->planSdd;
                record.remove("validation");
                done({{"ok", true},
                      {"number", team->planNumber},
                      {"sdd", record},
                      {"validation", inspection.status}});
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::sddHandoff(qint64 teamId, const QString& actor, qint64 generation,
                             const QJsonObject& payload, CommandCallback done) {
    const auto* team = teams_ ? teams_->team(teamId) : nullptr;
    if (!team || team->planning || team->planSdd.value("state") != "approved" ||
        team->planNumber != payload.value("number").toInteger(-1) ||
        team->planSdd.value("revision").toInteger() !=
            payload.value("expected_revision").toInteger(-1) ||
        team->planSdd.value("merge_commit") != payload.value("merge_commit"))
        return done(refused("stale_revision", "Use the exact approved Planning round."));
    if (actor != "user" && !team->leaderWritesRequirements)
        return done(refused("forbidden", "The owner must confirm the approved handoff."));
    if (updateHeld_)
        return done(heldForUpdateError());
    if (planningOperations_.contains(teamId))
        return done(refused("planning_conflict", "Wait for the pending Planning operation."));
    planningOperations_.insert(teamId);
    const auto snapshot = *team;
    const QPointer<SessionHost> guard(this);
    teamGit_.start([guard, snapshot, actor, generation, done] {
        const auto record = snapshot.planSdd;
        const auto pinned = record.value("repository_id").toString();
        const auto origin = team_git::completionOrigin(snapshot.repository);
        const bool bound = !pinned.isEmpty() && origin == std::optional(pinned);
        const auto inspection =
            bound ? team_git::readSddSnapshot(snapshot, record.value("merge_commit").toString(),
                                              record.value("change_id").toString())
                  : team_git::SddSnapshot{};
        const auto integrationRef =
            QStringLiteral("refs/remotes/origin/%1").arg(snapshot.integrationBranch);
        const auto observedHead =
            bound
                ? team_git::inspect(snapshot.repository, {"rev-parse", "--verify", integrationRef})
                      .value_or(QString{})
                      .trimmed()
                : QString{};
        const auto merge = record.value("merge_commit").toString();
        QString snapshotProblem;
        if (!observedHead.isEmpty() && observedHead != merge && inspection.error.isEmpty()) {
            const auto behind = team_git::isAncestor(snapshot.repository, observedHead, merge);
            if (behind != std::optional(true)) {
                const auto ahead = team_git::isAncestor(snapshot.repository, merge, observedHead);
                if (ahead != std::optional(true)) {
                    snapshotProblem =
                        QStringLiteral("Cannot verify integration ancestry between %1 and %2.")
                            .arg(merge, observedHead);
                } else {
                    const auto current = team_git::readSddSnapshot(
                        snapshot, observedHead, record.value("change_id").toString());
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
                    }
                }
            }
        }
        const bool sameOrigin = bound && team_git::completionOrigin(snapshot.repository) == origin;
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, snapshot, actor, generation, done, inspection, sameOrigin, snapshotProblem] {
                if (!guard)
                    return;
                guard->planningOperations_.remove(snapshot.id);
                if (actor != "user") {
                    const auto session = guard->sessions_.constFind(actor);
                    if (session == guard->sessions_.cend() ||
                        session->stored.generation != generation)
                        return done(refused("forbidden", "The Planning member session expired."));
                }
                if (guard->updateHeld_)
                    return done(guard->heldForUpdateError());
                if (!sameOrigin)
                    return done(refused("wrong_repository",
                                        "The origin differs from the approved repository."));
                if (!snapshotProblem.isEmpty())
                    return done(refused("snapshot_changed", snapshotProblem));
                if (!inspection.error.isEmpty())
                    return done(
                        refused(inspection.error, "The approved Git snapshot is unavailable."));
                if (inspection.artifacts != snapshot.planSdd.value("artifacts").toObject() ||
                    inspection.baselines != snapshot.planSdd.value("baselines").toObject())
                    return done(
                        refused("snapshot_changed",
                                "The spec or checklist differs from the approved snapshot."));
                if (!inspection.valid)
                    return done({{"ok", false},
                                 {"error_code", "sdd_invalid_handoff"},
                                 {"error_message",
                                  "The approved checklist no longer maps to valid Team tasks."},
                                 {"validation", inspection.status}});
                const auto result =
                    guard->teams_->handoffSdd(snapshot, actor, inspection.validation);
                if (!result.ok())
                    return done(refused(result.error->code, result.error->message));
                done({{"ok", true},
                      {"task_links",
                       guard->teams_->team(snapshot.id)->planSdd.value("task_links")}});
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
