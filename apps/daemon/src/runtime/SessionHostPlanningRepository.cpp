// SPDX-License-Identifier: MPL-2.0
#include "runtime/SessionHost.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/TeamGit.h"
#include "runtime/TeamPullRequests.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QUrl>

#include <algorithm>
#include <limits>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QString previewId(const teams::Team& target, const qint64 revision, const QString& source,
                  const QJsonArray& documents, const QString& identity) {
    const auto data = QJsonDocument(QJsonObject{{"team", target.id},
                                                {"revision", revision},
                                                {"source", source},
                                                {"repository", target.repository},
                                                {"destination_identity", identity},
                                                {"integration_branch", target.integrationBranch},
                                                {"documents", documents}})
                          .toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

} // namespace

void SessionHost::switchPlanningRepository(const qint64 teamId, const QString& actor,
                                           QJsonObject payload, CommandCallback done,
                                           const bool preview) {
    if (updateHeld_)
        return done(heldForUpdateError());
    const auto* current = teams_ ? teams_->team(teamId) : nullptr;
    if (!current || !current->planningPullRequestOpen())
        return done(refused("planning_conflict", "There is no open PR Planning round to switch."));
    const auto* leader = current->memberWithRole(teams::role::leader);
    if (actor != "user" && (!leader || actor != leader->sessionId))
        return done(refused("forbidden", "Only the owner or leader can switch Planning."));
    static const QSet<QString> fields{"team_id",   "repository",      "integration_branch",
                                      "reason",    "planning_switch", "expected_revision",
                                      "documents", "preview_id"};
    for (auto it = payload.constBegin(); it != payload.constEnd(); ++it)
        if (!fields.contains(it.key()))
            return done(refused("invalid_payload", "Send the Planning destination alone."));
    const auto selection = payload.value("documents");
    if ((!selection.isUndefined() && !selection.isArray()) ||
        (actor != "user" &&
         (preview || !selection.isUndefined() || payload.contains("preview_id"))))
        return done(
            refused("forbidden", "Only the owner can preview and carry selected documents."));
    if (preview && selection.toArray().isEmpty())
        return done(refused("invalid_payload", "Choose the Planning documents to preview."));

    const auto path = payload.value("repository").toString().trimmed();
    const auto branch = payload.contains("integration_branch")
                            ? payload.value("integration_branch").toString().trimmed()
                            : current->integrationBranch;
    const auto reason = payload.value("reason").toString().trimmed();
    if (const auto error = teams::rules::validBranch(branch))
        return done(refused(error->code, error->message));
    if (branch.isEmpty() || path.isEmpty() || reason.size() > 2000 ||
        (reason.isEmpty() && actor != "user"))
        return done(refused("invalid_payload",
                            "Give the destination and integration branch, with a reason "
                            "of at most 2,000 characters (required for the leader)."));

    if (planningRepositorySwitches_.contains(teamId))
        return done(refused("planning_conflict",
                            "A Planning repository switch is already being prepared."));
    const auto leaderId = leader ? leader->sessionId : QString{};
    const auto session = sessions_.constFind(leaderId);
    const auto previous = session == sessions_.cend() ? StoredSession{} : session->stored;
    const bool busy = session != sessions_.cend() && ((actor == "user" && leaderBusy(*session)) ||
                                                      hasLiveBackgroundTasks(*session) ||
                                                      leaderCheckoutWaiters_.contains(leaderId));
    const bool stale = current->revision != payload.value("expected_revision").toInteger(-1);
    const auto plan = current->planBranch();
    const auto sourcePath = previous.worktreePath;
    const auto common = worktreeCommonDirectory(sourcePath);
    const bool onPlan = !common.isEmpty() &&
                        common == worktreeCommonDirectory(current->repository) &&
                        checkoutBranch(sourcePath) == plan;
    const auto source = sourcePath == current->planSwitchSource || onPlan ? sourcePath : QString{};
    const auto sourceGit = worktreeGitDirectory(sourcePath);
    const bool unrelatedCheckout = source.isEmpty() && !sourceGit.isEmpty() &&
                                   QFileInfo(QDir(sourceGit).filePath("commondir")).isFile();
    const auto repo = current->repository;
    const auto integration = current->integrationBranch;
    const bool hasPullRequest = !current->planPullRequest.isEmpty();
    const auto revision = current->revision;
    if (current->planNumber == std::numeric_limits<qint64>::max())
        return done(refused("planning_conflict", "The Planning round number is out of range."));
    teams::Team destination{
        .id = teamId, .integrationBranch = branch, .planNumber = current->planNumber + 1};
    planningRepositorySwitches_.insert(teamId);
    teamGit_.start([guard = QPointer<SessionHost>(this), teamId, actor, payload, path, repo,
                    integration, destination, source, previous, leaderId, revision, busy, stale,
                    hasPullRequest, unrelatedCheckout, onPlan, preview, selection, plan,
                    stopping = teamRemoteStopping_, use = checkoutUse(),
                    done = std::move(done)]() mutable {
        const auto checked = team_git::checkRepository(path, destination.integrationBranch);
        destination.repository = checked.repository;
        const bool same =
            repo == checked.repository && integration == destination.integrationBranch;
        QString code;
        QString message;
        team_git::LeaderCheckout ready;
        QJsonArray documents;
        QString confirmation;
        if (!checked.error.isEmpty()) {
            code = "invalid_repository";
            message = checked.error;
        } else if (!same) {
            if (stale) {
                code = "stale_revision";
                message = "Planning changed. Reopen its repository settings.";
            } else if (hasPullRequest) {
                code = "planning_conflict";
                message = "Close this round's pull request and wait for Planning to refresh before "
                          "switching.";
            } else if (unrelatedCheckout) {
                code = "team_checkout_blocked";
                message = "Move the leader to the current Planning checkout before switching "
                          "repositories.";
            } else if (busy) {
                code = "team_checkout_blocked";
                message = "Wait for the leader's turn, jobs or checkout preparation to finish.";
            } else {
                const auto selected =
                    onPlan || selection.toArray().isEmpty()
                        ? team_git::readPlanningDocuments(source, selection.toArray())
                        : team_git::PlanningDocuments{
                              .error =
                                  "Open the current Planning checkout before choosing documents."};
                for (auto it = selected.files.cbegin(); it != selected.files.cend(); ++it)
                    documents.append(QJsonObject{
                        {"path", it.key()},
                        {"text", QString::fromUtf8(it.value())},
                        {"digest", QString::fromLatin1(QCryptographicHash::hash(
                                                           it.value(), QCryptographicHash::Sha256)
                                                           .toHex())}});
                const auto identity = team_git::planningDestinationIdentity(destination.repository);
                if (!documents.isEmpty())
                    confirmation = previewId(destination, revision, source, documents, identity);
                if (!selected.error.isEmpty()) {
                    code = "planning_documents_unavailable";
                    message = selected.error;
                } else if (identity.isEmpty()) {
                    code = "invalid_repository";
                    message = "The destination origin could not be verified.";
                } else if (!preview && confirmation != payload.value("preview_id").toString()) {
                    code = "planning_documents_changed";
                    message = "Preview the selected documents and confirm the destination before "
                              "switching.";
                } else if (!preview) {
                    const auto origin = team_git::output(repo, {"remote", "get-url", "origin"})
                                            .value_or(QString{})
                                            .trimmed();
                    const bool localOrigin =
                        QDir::isAbsolutePath(origin) || QUrl(origin).isLocalFile();
                    const auto link =
                        localOrigin || origin.isEmpty()
                            ? teams::PullRequestLink{}
                            : team_pull_requests::findLinks({{.taskId = "plan",
                                                              .directory = repo,
                                                              .branch = plan,
                                                              .integration = integration}},
                                                            {}, {}, stopping.get())
                                  .value("plan");
                    if (origin.isEmpty() || link.unanswered ||
                        (!link.problem.isEmpty() && !link.quiet) || stopping->load()) {
                        code = "planning_conflict";
                        message =
                            link.problem.isEmpty()
                                ? QStringLiteral(
                                      "Could not verify the source Planning branch has no open "
                                      "pull request. Try again when its origin is reachable.")
                                : link.problem;
                    } else if (!link.url.isEmpty()) {
                        code = "planning_conflict";
                        message =
                            "Close the open Planning pull request before switching repositories.";
                    } else {
                        ready = team_git::preparePlanningDestination(destination, *use, selected,
                                                                     identity);
                    }
                }
                if (code.isEmpty() && !ready.error.isEmpty()) {
                    code = "team_checkout_blocked";
                    message = ready.error;
                }
            }
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, teamId, actor, payload, destination, source, previous, leaderId, revision, same,
             ready, code, message, preview, documents, confirmation, done = std::move(done)] {
                if (!guard)
                    return;
                guard->planningRepositorySwitches_.remove(teamId);
                if (!code.isEmpty())
                    return done(refused(code, message));
                if (guard->updateHeld_)
                    return done(guard->heldForUpdateError());
                const auto live = guard->teams_->team(teamId);
                // Startup and the PR monitor can advance the revision while Git validates a
                // replay. Return the live round when the requested scope is still its scope.
                const auto* liveMember = live ? live->member(actor) : nullptr;
                if (same && !preview && live && live->planningPullRequestOpen() &&
                    live->repository == destination.repository &&
                    live->integrationBranch == destination.integrationBranch &&
                    (actor == "user" || (liveMember && liveMember->role == teams::role::leader)))
                    return done({{"ok", true}, {"team", guard->teams_->teamJson(*live)}});
                if (!live || !live->planningPullRequestOpen() || live->revision != revision)
                    return done(refused("stale_revision",
                                        "Planning changed while the checkout was prepared."));
                const auto session = guard->sessions_.constFind(leaderId);
                if (!same && session != guard->sessions_.cend() &&
                    (session->stored.generation != previous.generation ||
                     session->stored.contextRevision != previous.contextRevision ||
                     (actor == "user" && leaderBusy(*session)) || hasLiveBackgroundTasks(*session)))
                    return done(
                        refused("stale_context",
                                "The leader's execution context changed. Try the switch again."));
                if (!same && std::any_of(guard->sessions_.cbegin(), guard->sessions_.cend(),
                                         [&](const auto& entry) {
                                             return entry.stored.worktreePath == ready.worktree;
                                         }))
                    return done(refused("team_checkout_blocked",
                                        "A conversation uses the destination checkout."));
                if (preview) {
                    if (same)
                        return done(
                            refused("invalid_repository",
                                    "Choose a different repository or integration branch."));
                    return done({{"ok", true},
                                 {"repository", destination.repository},
                                 {"integration_branch", destination.integrationBranch},
                                 {"documents", documents},
                                 {"preview_id", confirmation}});
                }
                const teams::PlanningRepositoryCheckout prepared{
                    .repository = destination.repository,
                    .integrationBranch = destination.integrationBranch,
                    .worktree = ready.worktree,
                    .source = source};
                const auto result = guard->teams_->update(teamId, payload, actor, &prepared);
                done(result.ok() ? QJsonObject{{"ok", true},
                                               {"team", guard->teams_->teamJson(
                                                            *guard->teams_->team(teamId))}}
                                 : refused(result.error->code, result.error->message));
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
