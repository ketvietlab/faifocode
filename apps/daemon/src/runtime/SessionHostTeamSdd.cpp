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

} // namespace faifocode::daemon
