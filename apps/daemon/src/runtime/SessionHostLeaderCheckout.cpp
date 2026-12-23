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

bool fetchDue(const teams::Team& team) {
    return !team_git::recentlyFetched(
        team_git::integrationFreshness(team.repository, team.integrationBranch).attempted);
}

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

struct SessionHost::LeaderPreparation final {
    QString sessionId;
    // What git needs of the team; its repository and integration branch are the scope.
    teams::Team team;
    std::optional<teams::planning::Round> round;
    QString branch;
    QString previous;
    qint64 generation{};
    qint64 revision{};
};

bool SessionHost::leaderBusy(const Session& session) {
    return session.startingTurn || session.interruptPending || turnActive(session.stored.state) ||
           hasLiveBackgroundTasks(session);
}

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

QSet<QString> SessionHost::busyIntegrationCheckouts() const {
    QSet<QString> paths;
    for (const auto& session : sessions_)
        if (leaderBusy(session))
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
    // The IPC replay or broker retry may use the worker's answer. These checks read only
    // checkout metadata files, never launch Git on the daemon thread.
    const bool checkoutExists = leaderCheckoutMatches(session, *team);
    if (!session.leaderCheckoutReady.hasExpired() && checkoutExists)
        return {};
    const QString branch = team->integrationBranch;
    if (leaderBusy(session)) {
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
    runLeaderPreparation({.sessionId = sessionId,
                          .team = integration,
                          .round = round ? std::optional(*round) : std::nullopt,
                          .branch = leaderCheckoutBranch(*team),
                          .previous = session.stored.worktreePath,
                          .generation = session.stored.generation,
                          .revision = session.stored.contextRevision},
                         checkoutExists);
    return pending;
}

// An existing checkout is only brought to what was last fetched, on a thread no other team's git
// and no remote holds. Any other one is fetched for, checked and made in the order of the team's
// other git, so a removal queued before it is over.
void SessionHost::runLeaderPreparation(const LeaderPreparation& preparation,
                                       const bool checkoutExists) {
    (checkoutExists ? leaderCheckouts_ : teamGit_)
        .start([guard = QPointer<SessionHost>(this), preparation, checkoutExists,
                busy = busyIntegrationCheckouts()] {
            const auto& [sessionId, team, round, branch, previous, generation, revision] =
                preparation;
            std::optional<team_git::LeaderCheckout> ready;
            if (checkoutExists)
                ready = round ? team_git::readyPlanningCheckout(team, *round, previous, busy)
                              : team_git::updateLeaderCheckout(team, previous, busy);
            else
                ready = round ? team_git::preparePlanningCheckout(team, *round, previous, busy)
                              : team_git::prepareLeaderCheckout(team, previous, busy);
            if (!ready) {
                QMetaObject::invokeMethod(
                    guard,
                    [guard, preparation] { guard->runLeaderPreparation(preparation, false); },
                    Qt::QueuedConnection);
                return;
            }
            if (ready->error.isEmpty() &&
                (round ? !team_git::isPlanningCheckout(team, *round, ready->worktree)
                       : !onLeaderBranch(ready->worktree, team.repository, branch))) {
                ready->error = QStringLiteral("The checkout changed while Git was preparing it.");
                ready->notice = ready->error;
            }
            QMetaObject::invokeMethod(
                guard,
                [guard, preparation, ready = *ready] {
                    guard->finishLeaderPreparation(preparation, ready);
                },
                Qt::QueuedConnection);
        });
}

void SessionHost::finishLeaderPreparation(const LeaderPreparation& preparation,
                                          const team_git::LeaderCheckout& ready) {
    const QPointer<SessionHost> guard(this);
    const auto& sessionId = preparation.sessionId;
    const auto& repository = preparation.team.repository;
    const auto& branch = preparation.team.integrationBranch;
    const auto& previous = preparation.previous;
    const auto teamId = preparation.team.id;
    const auto roundId = preparation.round ? preparation.round->id : QString{};
    const auto current = sessions_.find(sessionId);
    const auto* team = leaderIntegrationTeam(sessionId);
    const auto* round = team ? team->activePlanningRound() : nullptr;
    QJsonObject result;
    QString notice;
    const bool scopeChanged = !team || team->id != teamId || team->repository != repository ||
                              team->integrationBranch != branch || current == sessions_.end() ||
                              current->stored.generation != preparation.generation ||
                              current->stored.contextRevision != preparation.revision ||
                              current->stored.worktreePath != previous ||
                              (round ? round->id : QString{}) != roundId ||
                              leaderCheckoutBranch(*team) != preparation.branch;
    if (scopeChanged) {
        result =
            refusal("stale_context", QStringLiteral("The leader's execution context changed."));
    } else if (leaderBusy(*current)) {
        result = refusal("session_busy", QStringLiteral("The leader is busy."));
    } else if (!ready.error.isEmpty()) {
        result = checkoutBlocked(branch, ready.error);
        notice = ready.notice;
    } else {
        // An unsynced checkout still takes the turn, which is told why.
        if (ready.unsynced)
            notice = ready.notice;
        if (round) {
            const auto sessions = conversationsIn(ready.worktree);
            if (std::any_of(sessions.cbegin(), sessions.cend(),
                            [&](const auto& entry) { return entry.sessionId != sessionId; })) {
                notice = QStringLiteral("Another conversation uses the Planning checkout.");
            } else if (const auto failed = teams_->recordPlanningCheckout(
                           teamId, roundId, ready.worktree, ready.baseCommit, ready.repositoryId)) {
                notice = failed->message;
            }
            if (!notice.isEmpty())
                result = checkoutBlocked(branch, notice);
        }
        if (result.isEmpty() && previous != ready.worktree) {
            const auto moved =
                moveSessionWorktree(*current, ready.worktree, {}, preparation.branch);
            if (!moved.value("ok").toBool()) {
                result = moved;
                notice = QStringLiteral("FaifoEngine could not save the checkout change.");
            } else {
                const auto historic =
                    std::find_if(team->planningRounds.cbegin(), team->planningRounds.cend(),
                                 [&](const auto& past) {
                                     return past.worktree == previous &&
                                            past.state == teams::planning::State::merged;
                                 });
                if (historic != team->planningRounds.cend() &&
                    conversationsIn(previous).isEmpty() &&
                    !workspaceWorktreeRemovalPending(previous)) {
                    const teams::Team scope{
                        .id = teamId, .repository = repository, .integrationBranch = branch};
                    workspaceWorktreesBeingRemoved_.insert(previous);
                    teamGit_.start([guard, scope, past = *historic, previous] {
                        team_git::removeMergedPlanningCheckout(scope, past);
                        if (guard)
                            QMetaObject::invokeMethod(
                                guard,
                                [guard, previous] {
                                    if (guard)
                                        guard->workspaceWorktreesBeingRemoved_.remove(previous);
                                },
                                Qt::QueuedConnection);
                    });
                } else {
                    unusedLeaderCheckouts_.insert(previous);
                }
            }
        }
    }
    if (!scopeChanged && result.value("error_code") != "session_busy") {
        if (result.isEmpty()) {
            current->leaderCheckoutReady = QDeadlineTimer(team_git::preparationLastsMs);
            current->leaderCheckoutFollowsOrigin = ready.followsOrigin;
            current->leaderCheckoutUpdateWaits = ready.updateWaits;
        }
        noteLeaderCheckoutResult(*current, notice, result.isEmpty() && ready.unsynced);
    }
    if (ready.created && roundId.isEmpty())
        unusedLeaderCheckouts_.insert(ready.worktree);
    const auto waiters = leaderCheckoutWaiters_.take(sessionId);
    const auto asked = current == sessions_.end() ? QDateTime{} : current->leaderTurnAsked;
    for (const auto& done : waiters) {
        done(result);
        if (!guard)
            return;
    }
    // Messages that waited for the checkout go now, while it counts as ready.
    if (result.isEmpty() && agents_)
        agents_->checkoutReady(sessionId);
    if (scopeChanged)
        refreshLeaderIntegrationCheckout(sessionId);
    cleanUnusedLeaderCheckouts();
    // A turn that did not wait for the remote asks it now, after its own Git is done.
    if (const auto* scope = leaderIntegrationTeam(sessionId);
        !waiters.isEmpty() && scope &&
        !(team_git::integrationFreshness(scope->repository, scope->integrationBranch).begun >=
          asked))
        fetchLeaderIntegration(sessionId, /*again=*/true);
}

void SessionHost::fetchLeaderIntegration(const QString& sessionId, const bool again) {
    const auto session = sessions_.constFind(sessionId);
    const auto* team = leaderIntegrationTeam(sessionId);
    if (!team || session == sessions_.cend() || !leaderCheckoutMatches(*session, *team))
        return;
    // A Planning round keeps its base. Only its hosted repository may still be missing.
    const auto* round = team->activePlanningRound();
    if (round && !round->repositoryId.isEmpty())
        return;
    const teams::Team scope{.id = team->id,
                            .repository = team->repository,
                            .integrationBranch = team->integrationBranch};
    const QString key = scope.repository + u'\n' + scope.integrationBranch;
    // The running fetch may have read origin already: a turn's own fetch follows it.
    if (const auto running = integrationFetchesRunning_.find(key);
        running != integrationFetchesRunning_.end()) {
        if (again)
            *running = sessionId;
        return;
    }
    integrationFetchesRunning_.insert(key, {});
    integrationFetches_.start([guard = QPointer<SessionHost>(this), key, scope,
                               planning = round ? std::optional(*round) : std::nullopt,
                               current = session->stored.worktreePath,
                               busy = busyIntegrationCheckouts()] {
        if (planning)
            // Only the round's registration changes, never its files.
            (void)team_git::preparePlanningCheckout(scope, *planning, current, busy);
        else
            (void)team_git::syncIntegration(scope, busy);
        QMetaObject::invokeMethod(
            guard,
            [guard, key, scope] {
                const QString next = guard->integrationFetchesRunning_.take(key);
                // Every idle leader on this branch follows it now. A busy one does before a
                // later turn.
                for (const auto* other : guard->teams_->teams())
                    if (const auto* leader = other->memberWithRole(teams::role::leader);
                        leader && other->repository == scope.repository &&
                        other->integrationBranch == scope.integrationBranch)
                        guard->refreshLeaderIntegrationCheckout(leader->sessionId);
                if (!next.isEmpty())
                    guard->fetchLeaderIntegration(next);
            },
            Qt::QueuedConnection);
    });
}

// Every minute: a leader's checkout follows the integration branch.
void SessionHost::syncLeaderIntegration(const QString& sessionId) {
    const auto session = sessions_.constFind(sessionId);
    const auto* team = leaderIntegrationTeam(sessionId);
    if (!team || session == sessions_.cend())
        return;
    const auto* round = team->activePlanningRound();
    if (leaderCheckoutMatches(*session, *team) && (!round || round->repositoryId.isEmpty()))
        fetchLeaderIntegration(sessionId);
    else
        refreshLeaderIntegrationCheckout(sessionId);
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
    if (session != sessions_.end() && !leaderBusy(*session)) {
        session->leaderCheckoutReady = QDeadlineTimer(0);
        (void)prepareLeaderIntegrationCheckout(*session);
    }
}

bool SessionHost::prepareAgentTurnCheckout(const QString& sessionId) {
    auto session = sessions_.find(sessionId);
    if (session == sessions_.end())
        return false;
    // A message or a wake may be about a merge the checkout does not have yet, and nobody waits
    // at the keyboard: it goes after a fetch, which never holds up a turn the user starts.
    const auto* team = leaderIntegrationTeam(sessionId);
    if (team && !team->activePlanningRound() && !leaderBusy(*session) &&
        leaderCheckoutMatches(*session, *team) && fetchDue(*team)) {
        fetchLeaderIntegration(sessionId);
        return false;
    }
    return prepareLeaderIntegrationCheckout(*session).isEmpty();
}

void SessionHost::startLeaderTurnDeferred(const QJsonObject& request, const QString& clientId,
                                          CommandCallback done) {
    const auto sessionId = request.value("session_id").toString();
    if (auto session = sessions_.find(sessionId); session != sessions_.end()) {
        session->leaderCheckoutReady = QDeadlineTimer(0);
        session->leaderTurnAsked = QDateTime::currentDateTimeUtc();
    }
    // Turns the team starts later do not count from this message.
    const auto settled = [this, sessionId] {
        if (auto session = sessions_.find(sessionId); session != sessions_.end())
            session->leaderTurnAsked = {};
    };
    const auto result = handleCommand(request, clientId);
    if (result.value("error_code") != "team_checkout_preparing") {
        settled();
        done(result);
        return;
    }
    leaderCheckoutWaiters_[sessionId].append([this, request, clientId, sessionId, settled,
                                              done = std::move(done)](const QJsonObject& result) {
        if (!result.isEmpty()) {
            settled();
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
            const auto answered = handleCommand(request, clientId);
            settled();
            done(answered);
            return;
        }
        auto payload = request.value("payload").toObject();
        // Only a turn names its checkout. session.compact refuses every field it does not know.
        if (request.value("message_type") == "session.start_turn")
            payload.insert("worktree_path", session->stored.worktreePath);
        payload.insert("expected_context_revision", session->stored.contextRevision);
        auto adjusted = request;
        adjusted.insert("payload", payload);
        const auto answered = handleCommand(adjusted, clientId);
        settled();
        done(answered);
    });
}

} // namespace faifocode::daemon
