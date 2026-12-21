#include "runtime/SessionHost.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/TeamGit.h"

#include <QFileInfo>
#include <QPointer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

bool turnActive(const QString& state) {
    return state == "starting" || state == "running" || state == "waiting_for_input" ||
           state == "stopping";
}

QJsonObject refusal(const QString& code, const QString& reason) {
    return {{"ok", false}, {"error_code", code}, {"error_message", reason}};
}

QJsonObject checkoutBlocked(const QString& branch, const QString& reason) {
    return refusal("team_checkout_blocked",
                   QStringLiteral("The leader's copy of integration branch %1 is not ready. %2")
                       .arg(branch, reason));
}

// Whether `worktree` is a checkout of `repository` on the leader's own branch.
bool onLeaderBranch(const QString& worktree, const QString& repository, const QString& branch) {
    if (worktree.isEmpty() || checkoutBranch(worktree) != branch)
        return false;
    const QString common = worktreeCommonDirectory(worktree);
    return !common.isEmpty() && (common == worktreeCommonDirectory(repository) ||
                                 common == QFileInfo(repository).canonicalFilePath());
}

} // namespace

QString SessionHost::leaderIntegrationBranch(const teams::Team& team) const {
    if (team.integrationBranch.isEmpty())
        return {};
    const auto repository = sidebarRepositoryAtCreation(team.repository);
    if (repository == std::optional<QString>(QString{}) &&
        team.sidebarRepository.value_or(QString{}).isEmpty())
        return {};
    return team.integrationBranch;
}

const teams::Team* SessionHost::leaderIntegrationTeam(const QString& sessionId) const {
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const auto* leader = team ? team->memberWithRole(teams::role::leader) : nullptr;
    return leader && leader->sessionId == sessionId && !leaderIntegrationBranch(*team).isEmpty()
               ? team
               : nullptr;
}

void SessionHost::noteLeaderCheckoutResult(Session& session, const QString& notice,
                                           const bool turnRuns) {
    session.leaderCheckoutUnsynced = turnRuns ? notice : QString{};
    if (notice == session.leaderCheckoutWarning)
        return;
    session.leaderCheckoutWarning = notice;
    if (notice.isEmpty())
        appendEvent(session, "conversation.checkout_ready", {});
    else if (turnRuns)
        appendEvent(session, "conversation.checkout_blocked",
                    {{"reason", notice}, {"turn_runs", true}});
    else
        appendEvent(session, "conversation.checkout_blocked", {{"reason", notice}});
}

QString SessionHost::leaderCheckoutNote(const Session& session) const {
    if (session.leaderCheckoutUnsynced.isEmpty())
        return {};
    if (const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
        team && team->planningDocument)
        return QStringLiteral(
                   "FaifoCode: your checkout was not updated to the integration branch: %1 It is "
                   "the team's copy of that branch and must stay clean. Plans go in a plan pull "
                   "request while planning is open, and code changes go through tasks: remove "
                   "such files from your checkout.")
            .arg(session.leaderCheckoutUnsynced);
    return QStringLiteral(
               "FaifoCode: your checkout was not updated to the integration branch: %1 It is the "
               "team's copy of that branch and must stay clean. Keep plans and notes in the team "
               "plan (team_plan_write) and route code changes through tasks, then remove such "
               "files from your checkout.")
        .arg(session.leaderCheckoutUnsynced);
}

QSet<QString> SessionHost::busyIntegrationCheckouts() const {
    QSet<QString> paths;
    for (const auto& session : sessions_)
        if (session.startingTurn || session.interruptPending || turnActive(session.stored.state) ||
            hasLiveBackgroundTasks(session))
            paths.insert(session.stored.worktreePath);
    return paths;
}

bool SessionHost::leaderCheckoutMatches(const Session& session, const teams::Team& team) const {
    if (!team.planningDocument && !team.unreadablePlanningRounds.isUndefined())
        return false;
    const auto& path = session.stored.worktreePath;
    const auto* round = team.activePlanningRound();
    return round ? team_git::isPlanningCheckout(team, *round, path)
                 : onLeaderBranch(path, team.repository, leaderCheckoutBranch(team));
}

QString SessionHost::leaderCheckoutBranch(const teams::Team& team) {
    if (const auto* round = team.activePlanningRound())
        return round->branch(team.id);
    return team.planningPullRequestOpen() ? team.planBranch() : team_git::leaderBranch(team.id);
}

QJsonObject SessionHost::prepareLeaderIntegrationCheckout(Session& session) {
    const auto* team = leaderIntegrationTeam(session.stored.id);
    if (!team) {
        noteLeaderCheckoutResult(session, {});
        return {};
    }
    const auto* round = team->activePlanningRound();
    if (!team->planningDocument && !team->unreadablePlanningRounds.isUndefined())
        return refusal("planning_conflict",
                       QStringLiteral("The Planning round could not be read."));
    const auto roundId = round ? round->id : QString{};
    const auto checkoutBranchName = leaderCheckoutBranch(*team);
    // The IPC replay or broker retry may use the worker's answer. These checks read only
    // checkout metadata files, never launch Git on the daemon thread.
    if (!session.leaderCheckoutReady.hasExpired() && leaderCheckoutMatches(session, *team))
        return {};
    const QString branch = team->integrationBranch;
    if (session.startingTurn || session.interruptPending || turnActive(session.stored.state) ||
        hasLiveBackgroundTasks(session)) {
        const QString notice =
            QStringLiteral("Wait for the leader's active turn or background tasks.");
        noteLeaderCheckoutResult(session, notice);
        return checkoutBlocked(branch, notice);
    }

    const QJsonObject pending =
        refusal("team_checkout_preparing", QStringLiteral("Preparing the team leader's checkout."));
    const auto sessionId = session.stored.id;
    if (leaderCheckoutWaiters_.contains(sessionId))
        return pending;
    leaderCheckoutWaiters_.insert(sessionId, {});

    teams::Team integration{
        .id = team->id, .repository = team->repository, .integrationBranch = branch};
    // Planning by pull request: the checkout follows the plan branch, and a merged plan's head
    // may be left.
    integration.planning = team->planning;
    integration.planningByPullRequest = team->planningByPullRequest;
    integration.planNumber = team->planNumber;
    integration.planHead = team->planHead;
    integration.planMergeCommit = team->planMergeCommit;
    const auto historical = std::find_if(team->planningRounds.cbegin(), team->planningRounds.cend(),
                                         [&](const auto& past) {
                                             return past.worktree == session.stored.worktreePath &&
                                                    past.state == teams::planning::State::merged;
                                         });
    if (historical != team->planningRounds.cend())
        integration.planningRounds.append(*historical);
    const auto repository = integration.repository;
    const auto teamId = team->id;
    const auto generation = session.stored.generation;
    const auto revision = session.stored.contextRevision;
    const auto previous = session.stored.worktreePath;
    const auto planning = round ? std::optional(*round) : std::nullopt;
    teamGit_.start([guard = QPointer<SessionHost>(this), sessionId, teamId, generation, revision,
                    previous, repository, branch, integration, planning, roundId,
                    checkoutBranchName, busy = busyIntegrationCheckouts()] {
        auto ready = planning
                         ? team_git::preparePlanningCheckout(integration, *planning, previous, busy)
                         : team_git::prepareLeaderCheckout(integration, previous, busy);
        if (ready.error.isEmpty() &&
            (planning ? !team_git::isPlanningCheckout(integration, *planning, ready.worktree)
                      : !onLeaderBranch(ready.worktree, repository, checkoutBranchName))) {
            ready.error = QStringLiteral("The checkout changed while Git was preparing it.");
            ready.notice = ready.error;
        }
        QMetaObject::invokeMethod(
            guard,
            [guard, sessionId, teamId, generation, revision, previous, repository, branch, ready,
             roundId, checkoutBranchName] {
                const auto current = guard->sessions_.find(sessionId);
                const auto* team = guard->leaderIntegrationTeam(sessionId);
                const auto* round = team ? team->activePlanningRound() : nullptr;
                QJsonObject result;
                QString notice;
                const bool scopeChanged =
                    !team || team->id != teamId || team->repository != repository ||
                    team->integrationBranch != branch || current == guard->sessions_.end() ||
                    current->stored.generation != generation ||
                    current->stored.contextRevision != revision ||
                    current->stored.worktreePath != previous ||
                    (round ? round->id : QString{}) != roundId ||
                    leaderCheckoutBranch(*team) != checkoutBranchName;
                if (scopeChanged) {
                    result = refusal("stale_context",
                                     QStringLiteral("The leader's execution context changed."));
                } else if (current->startingTurn || current->interruptPending ||
                           turnActive(current->stored.state) || hasLiveBackgroundTasks(*current)) {
                    result = refusal("session_busy", QStringLiteral("The leader is busy."));
                } else if (!ready.error.isEmpty()) {
                    result = checkoutBlocked(branch, ready.error);
                    notice = ready.notice;
                } else {
                    // An unsynced checkout still takes the turn, which is told why.
                    if (ready.unsynced)
                        notice = ready.notice;
                    if (round) {
                        const auto sessions = guard->conversationsIn(ready.worktree);
                        if (std::any_of(sessions.cbegin(), sessions.cend(), [&](const auto& entry) {
                                return entry.sessionId != sessionId;
                            })) {
                            notice =
                                QStringLiteral("Another conversation uses the Planning checkout.");
                        } else if (const auto failed = guard->teams_->recordPlanningCheckout(
                                       teamId, roundId, ready.worktree, ready.baseCommit,
                                       ready.repositoryId)) {
                            notice = failed->message;
                        }
                        if (!notice.isEmpty())
                            result = checkoutBlocked(branch, notice);
                    }
                    if (result.isEmpty() && previous != ready.worktree) {
                        const auto moved = guard->moveSessionWorktree(*current, ready.worktree, {},
                                                                      checkoutBranchName);
                        if (!moved.value("ok").toBool()) {
                            result = moved;
                            notice =
                                QStringLiteral("FaifoEngine could not save the checkout change.");
                        } else {
                            const auto historic = std::find_if(
                                team->planningRounds.cbegin(), team->planningRounds.cend(),
                                [&](const auto& past) {
                                    return past.worktree == previous &&
                                           past.state == teams::planning::State::merged;
                                });
                            if (historic != team->planningRounds.cend() &&
                                guard->conversationsIn(previous).isEmpty() &&
                                !guard->workspaceWorktreeRemovalPending(previous)) {
                                const teams::Team scope{.id = teamId,
                                                        .repository = repository,
                                                        .integrationBranch = branch};
                                guard->workspaceWorktreesBeingRemoved_.insert(previous);
                                guard->teamGit_.start([guard, scope, past = *historic, previous] {
                                    team_git::removeMergedPlanningCheckout(scope, past);
                                    if (guard)
                                        QMetaObject::invokeMethod(
                                            guard,
                                            [guard, previous] {
                                                if (guard)
                                                    guard->workspaceWorktreesBeingRemoved_.remove(
                                                        previous);
                                            },
                                            Qt::QueuedConnection);
                                });
                            } else {
                                guard->unusedLeaderCheckouts_.insert(previous);
                            }
                        }
                    }
                }
                if (!scopeChanged && result.value("error_code") != "session_busy") {
                    if (result.isEmpty())
                        current->leaderCheckoutReady = QDeadlineTimer(10000);
                    guard->noteLeaderCheckoutResult(*current, notice,
                                                    result.isEmpty() && ready.unsynced);
                }
                if (ready.created && roundId.isEmpty())
                    guard->unusedLeaderCheckouts_.insert(ready.worktree);
                const auto waiters = guard->leaderCheckoutWaiters_.take(sessionId);
                for (const auto& done : waiters) {
                    done(result);
                    if (!guard)
                        return;
                }
                // Messages that waited for the checkout go now, while it counts as ready.
                if (result.isEmpty() && guard->agents_)
                    guard->agents_->checkoutReady(sessionId);
                if (scopeChanged)
                    guard->refreshLeaderIntegrationCheckout(sessionId);
                guard->cleanUnusedLeaderCheckouts();
            },
            Qt::QueuedConnection);
    });
    return pending;
}

void SessionHost::cleanUnusedLeaderCheckouts() {
    // Wait for all selections to settle: another team may have selected the same checkout.
    if (!leaderCheckoutWaiters_.isEmpty())
        return;
    for (const auto& path : std::exchange(unusedLeaderCheckouts_, {})) {
        if (conversationsIn(path).isEmpty())
            teamGit_.start([path] { team_git::removeUnusedLeaderCheckout(path); });
    }
}

void SessionHost::refreshLeaderIntegrationCheckout(const QString& sessionId) {
    auto session = sessions_.find(sessionId);
    // A running turn retains its submitted checkout. The next turn will check the new scope.
    if (session != sessions_.end() && !session->startingTurn &&
        !turnActive(session->stored.state) && !session->interruptPending &&
        !hasLiveBackgroundTasks(*session)) {
        session->leaderCheckoutReady = QDeadlineTimer(0);
        (void)prepareLeaderIntegrationCheckout(*session);
    }
}

bool SessionHost::prepareAgentTurnCheckout(const QString& sessionId) {
    auto session = sessions_.find(sessionId);
    return session != sessions_.end() && prepareLeaderIntegrationCheckout(*session).isEmpty();
}

void SessionHost::startLeaderTurnDeferred(const QJsonObject& request, const QString& clientId,
                                          CommandCallback done) {
    const auto sessionId = request.value("session_id").toString();
    if (auto session = sessions_.find(sessionId); session != sessions_.end())
        session->leaderCheckoutReady = QDeadlineTimer(0);
    const auto result = handleCommand(request, clientId);
    if (result.value("error_code") != "team_checkout_preparing") {
        done(result);
        return;
    }
    leaderCheckoutWaiters_[sessionId].append(
        [this, request, clientId, sessionId, done = std::move(done)](const QJsonObject& result) {
            if (!result.isEmpty()) {
                if (clientId == "cloud-control-v2" &&
                    result.value("error_code") == "team_checkout_blocked") {
                    // The paired client receives actionable details in the path-free event.
                    done(refusal("team_checkout_blocked",
                                 QStringLiteral("The integration checkout is blocked.")));
                } else {
                    done(result);
                }
                return;
            }
            const auto session = sessions_.constFind(sessionId);
            if (session == sessions_.cend()) {
                done(refusal("session_not_found", QStringLiteral("The conversation was closed.")));
                return;
            }
            // startTurn validated the original scope before asking Git. Follow the move it
            // just made, keeping the incoming generation and idempotency key.
            if (request.value("message_type") == "session.decision.answer") {
                // An approval is not transferable to a checkout that preparation moved.
                done(handleCommand(request, clientId));
                return;
            }
            auto payload = request.value("payload").toObject();
            // Only a turn names its checkout. session.compact refuses every field it does not know.
            if (request.value("message_type") == "session.start_turn")
                payload.insert("worktree_path", session->stored.worktreePath);
            payload.insert("expected_context_revision", session->stored.contextRevision);
            auto adjusted = request;
            adjusted.insert("payload", payload);
            done(handleCommand(adjusted, clientId));
        });
}

} // namespace faifocode::daemon
