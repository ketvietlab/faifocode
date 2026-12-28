#include "runtime/SessionHost.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/TeamGit.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <utility>

namespace faifocode::daemon {
namespace {

// How often a turn waits for another preparation when the checkout changed behind the last one.
constexpr int leaderCheckoutExtraWaits = 2;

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
    // How long the last retry waited for a busy repository.
    int retryMs{};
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

SessionHost::LeaderCheckoutNotice& SessionHost::shownLeaderNotice(Session& session) const {
    if (!session.leaderNotice) {
        const auto data =
            journal_->latestCheckoutNotice(session.stored.id, session.stored.generation);
        session.leaderNotice = LeaderCheckoutNotice{
            data.value("reason").toString(), data.value("turn_runs").toBool(),
            data.value("fetch_failed").toBool(), data.value("fetch_told").toBool()};
    }
    return *session.leaderNotice;
}

void SessionHost::noteLeaderCheckoutResult(Session& session, const QString& notice,
                                           const team_git::CheckoutDelay delay,
                                           const bool turnWaits, const bool turnRuns) {
    using team_git::CheckoutDelay;
    session.leaderCheckoutUnsynced = turnRuns ? notice : QString{};
    auto& shown = shownLeaderNotice(session);
    if (delay != CheckoutDelay::none) {
        // A passing reason leaves what was journaled before as it is.
        const bool fetchNotice = delay == CheckoutDelay::fetchFailed && turnWaits;
        // One failed fetch is told until one works, see finishLeaderFetch.
        if (turnRuns && fetchNotice && shown.fetchTold && !shown.fetchFailed)
            // Only the remote is in the way now: what was shown is over, and is new if it returns.
            shown = {{}, false, false, true};
        if (turnRuns ? !fetchNotice || shown.fetchTold : !turnWaits)
            return;
    }
    // The same words for a refused turn and for one that runs are two notices.
    if (notice == shown.reason && turnRuns == shown.turnRuns)
        return;
    const bool fetchFailed = delay == CheckoutDelay::fetchFailed;
    shown = {notice, turnRuns, fetchFailed, !notice.isEmpty() && (fetchFailed || shown.fetchTold)};
    if (notice.isEmpty()) {
        appendEvent(session, "conversation.checkout_ready", {});
        return;
    }
    QJsonObject data{{"reason", notice}, {"needs_attention", true}};
    if (shown.fetchFailed)
        data.insert("fetch_failed", true);
    if (shown.fetchTold)
        data.insert("fetch_told", true);
    if (turnRuns) {
        data.insert("turn_runs", true);
        if (const auto* team = leaderIntegrationTeam(session.stored.id)) {
            data.insert("branch", leaderCheckoutBranch(*team));
            data.insert("integration_branch", team->integrationBranch);
        }
    }
    appendEvent(session, "conversation.checkout_blocked", data);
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

QJsonObject SessionHost::prepareLeaderIntegrationCheckout(Session& session, const bool turnWaits) {
    const auto* team = leaderIntegrationTeam(session.stored.id);
    if (!team) {
        noteLeaderCheckoutResult(session, {}, team_git::CheckoutDelay::none, turnWaits);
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
        noteLeaderCheckoutResult(session, notice, team_git::CheckoutDelay::inUse, turnWaits);
        return checkoutBlocked(branch, notice);
    }

    const QJsonObject pending =
        refusal("team_checkout_preparing", QStringLiteral("Preparing the team leader's checkout."));
    const auto sessionId = session.stored.id;
    if (turnWaits)
        leaderTurnsWaiting_.insert(sessionId);
    if (leaderCheckoutWaiters_.contains(sessionId)) {
        if (turnWaits) {
            // A turn does not sit out the delay of a retry, nor the queue of idle leaders.
            if (const auto retry = leaderCheckoutRetries_.value(sessionId))
                retry->start(0);
            if (const auto queued = leaderSyncsQueued_.take(sessionId))
                leaderCheckouts_.start(queued);
        }
        return pending;
    }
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
    integration.planSwitchWorktree = team->planSwitchWorktree;
    integration.planSwitchSource = team->planSwitchSource;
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
    const auto id = preparation.sessionId;
    leaderSyncsQueued_.remove(id);
    std::function<void()> work =
        [guard = QPointer<SessionHost>(this), preparation, checkoutExists,
         // A job in a Planning checkout is in nobody's way: nothing updates that one.
         busy = preparation.round ? std::make_shared<const CheckoutUse>(busyIntegrationCheckouts())
                                  : checkoutUse()] {
            const auto& [sessionId, team, round, branch, previous, generation, revision, retryMs] =
                preparation;
            std::optional<team_git::LeaderCheckout> ready;
            if (!round && team.planningPullRequestOpen() && previous != team.planSwitchWorktree &&
                onLeaderBranch(team.planSwitchWorktree, team.repository, branch) &&
                (previous == team.planSwitchSource ||
                 !QFileInfo(QDir(worktreeGitDirectory(previous)).filePath("commondir")).isFile())) {
                ready = busy->contains(team.planSwitchWorktree)
                            ? team_git::LeaderCheckout{.error = QStringLiteral(
                                                           "The destination checkout is in use.")}
                            : team_git::LeaderCheckout{.worktree = team.planSwitchWorktree};
            } else if (checkoutExists)
                ready = round ? team_git::readyPlanningCheckout(team, *round, previous, *busy)
                              : team_git::updateLeaderCheckout(team, previous, *busy);
            else
                ready = round ? team_git::preparePlanningCheckout(team, *round, previous, *busy)
                              : team_git::prepareLeaderCheckout(
                                    team, previous == team.planSwitchSource ? QString{} : previous,
                                    *busy);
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
        };
    if (!checkoutExists) {
        teamGit_.start(std::move(work));
    } else if (leaderTurnsWaiting_.contains(id)) {
        leaderCheckouts_.start(std::move(work));
    } else {
        // Whichever of the two pools starts it first runs it.
        const std::function<void()> once = [claimed = std::make_shared<std::atomic_flag>(),
                                            work = std::move(work)] {
            if (!claimed->test_and_set())
                work();
        };
        leaderSyncsQueued_.insert(id, once);
        leaderSyncs_.start(once);
    }
}

void SessionHost::finishLeaderPreparation(const LeaderPreparation& preparation,
                                          const team_git::LeaderCheckout& ready) {
    const QPointer<SessionHost> guard(this);
    const auto& sessionId = preparation.sessionId;
    leaderSyncsQueued_.remove(sessionId);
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
    auto delay = team_git::CheckoutDelay::none;
    const bool scopeChanged = !team || team->id != teamId || team->repository != repository ||
                              team->integrationBranch != branch || current == sessions_.end() ||
                              current->stored.generation != preparation.generation ||
                              current->stored.contextRevision != preparation.revision ||
                              current->stored.worktreePath != previous ||
                              (round ? round->id : QString{}) != roundId ||
                              leaderCheckoutBranch(*team) != preparation.branch;
    // With no turn waiting, the checkout takes its turn at the repository however long that is,
    // without holding a thread another leader's turn may need.
    if (!scopeChanged && ready.delay == team_git::CheckoutDelay::repositoryBusy &&
        !leaderTurnsWaiting_.contains(sessionId) && !leaderBusy(*current)) {
        auto next = preparation;
        next.retryMs = std::clamp(preparation.retryMs * 2, 100, 1000);
        auto* retry = new QTimer(this);
        retry->setSingleShot(true);
        connect(retry, &QTimer::timeout, this, [this, sessionId, retry, next] {
            leaderCheckoutRetries_.remove(sessionId);
            retry->deleteLater();
            runLeaderPreparation(next, true);
        });
        leaderCheckoutRetries_.insert(sessionId, retry);
        retry->start(next.retryMs);
        return;
    }
    const bool turnWaits = leaderTurnsWaiting_.remove(sessionId);
    if (turnWaits && leaderPrepared_)
        leaderPrepared_();
    if (scopeChanged) {
        result =
            refusal("stale_context", QStringLiteral("The leader's execution context changed."));
    } else if (leaderBusy(*current)) {
        result = refusal("session_busy", QStringLiteral("The leader is busy."));
    } else if (!ready.error.isEmpty()) {
        result = checkoutBlocked(branch, ready.error);
        notice = ready.notice;
        delay = ready.delay;
    } else {
        // An unsynced checkout still takes the turn, which is told why.
        if (ready.unsynced) {
            notice = ready.notice;
            delay = ready.delay;
        }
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
                    !workspaceWorktreeRemovalPending(previous) &&
                    !checkoutsInUse().contains(previous)) {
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
                } else if (previous == team->planSwitchSource) {
                    unusedLeaderCheckouts_.remove(previous);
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
            current->leaderCheckoutUpdateWaits = ready.delay != team_git::CheckoutDelay::none;
        }
        noteLeaderCheckoutResult(*current, notice, delay, turnWaits,
                                 result.isEmpty() && ready.unsynced);
    }
    if (ready.created && roundId.isEmpty())
        unusedLeaderCheckouts_.insert(ready.worktree);
    const auto waiters = leaderCheckoutWaiters_.take(sessionId);
    QDateTime asked;
    for (const auto& waiter : waiters) {
        if (waiter.asked.isValid() && (!asked.isValid() || waiter.asked > asked))
            asked = waiter.asked;
        waiter.done(result);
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
        asked.isValid() && scope &&
        !(team_git::integrationFreshness(scope->repository, scope->integrationBranch).begun >=
          asked))
        fetchLeaderIntegration(sessionId, /*again=*/true);
}

void SessionHost::cleanUnusedLeaderCheckouts() {
    // Wait for all selections to settle: another team may have selected the same checkout.
    if (!leaderCheckoutWaiters_.isEmpty())
        return;
    if (unusedLeaderCheckouts_.isEmpty())
        return;
    const auto inUse = checkoutUse();
    for (const auto& path : std::exchange(unusedLeaderCheckouts_, {})) {
        if (inUse->contains(path)) // A job still works there: a later preparation looks again.
            unusedLeaderCheckouts_.insert(path);
        else if (conversationsIn(path).isEmpty())
            teamGit_.start([guard = QPointer<SessionHost>(this), path, inUse] {
                if (const CheckoutUse::Move removing(*inUse, path); removing.held())
                    team_git::removeUnusedLeaderCheckout(path);
                else // Work started there meanwhile.
                    QMetaObject::invokeMethod(
                        guard, [guard, path] { guard->unusedLeaderCheckouts_.insert(path); },
                        Qt::QueuedConnection);
            });
    }
}

void SessionHost::refreshLeaderIntegrationCheckout(const QString& sessionId) {
    auto session = sessions_.find(sessionId);
    // A running turn retains its submitted checkout. The next turn will check the new scope.
    if (session != sessions_.end() && !leaderBusy(*session)) {
        session->leaderCheckoutReady = QDeadlineTimer(0);
        (void)prepareLeaderIntegrationCheckout(*session, /*turnWaits=*/false);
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
    const auto asked = QDateTime::currentDateTimeUtc();
    if (auto session = sessions_.find(sessionId); session != sessions_.end())
        session->leaderCheckoutReady = QDeadlineTimer(0);
    // Only this request counts from its own time: another one may be refused or start while it
    // waits, and turns the team starts later do not count from any message.
    // Handling a command emits events, and whoever reads one may destroy the host.
    const QPointer<SessionHost> alive(this);
    const auto handle = [this, alive, sessionId, asked, clientId](const QJsonObject& command) {
        if (auto session = sessions_.find(sessionId); session != sessions_.end())
            session->leaderTurnAsked = asked;
        const auto answered = handleCommand(command, clientId);
        if (!alive)
            return answered;
        if (auto session = sessions_.find(sessionId); session != sessions_.end())
            session->leaderTurnAsked = {};
        return answered;
    };
    const auto result = handle(request);
    if (!alive || result.value("error_code") != "team_checkout_preparing") {
        done(result);
        return;
    }
    // The waiter passes itself on: a command sent again may have to wait for another preparation.
    auto start = [this, alive, request, clientId, sessionId, asked, handle, done = std::move(done)](
                     const auto& self, const QJsonObject& result, const int waits) -> void {
        // The paired client receives actionable details in the path-free event.
        const auto blocked = [&clientId](const QJsonObject& refused) {
            return clientId == "cloud-control-v2"
                       ? refusal("team_checkout_blocked",
                                 QStringLiteral("The integration checkout is blocked."))
                       : refused;
        };
        if (!result.isEmpty()) {
            done(result.value("error_code") == "team_checkout_blocked" ? blocked(result) : result);
            return;
        }
        const auto session = sessions_.constFind(sessionId);
        if (session == sessions_.cend()) {
            done(refusal("session_not_found", QStringLiteral("The conversation was closed.")));
            return;
        }
        QJsonObject answered;
        // An approval is not transferable to a checkout that preparation moved.
        if (request.value("message_type") == "session.decision.answer") {
            answered = handle(request);
        } else {
            // startTurn validated the original scope before asking Git. Follow the move it
            // just made, keeping the incoming generation and idempotency key.
            auto payload = request.value("payload").toObject();
            // Only a turn names its checkout. session.compact refuses every field it does not
            // know.
            if (request.value("message_type") == "session.start_turn")
                payload.insert("worktree_path", session->stored.worktreePath);
            payload.insert("expected_context_revision", session->stored.contextRevision);
            auto adjusted = request;
            adjusted.insert("payload", payload);
            answered = handle(adjusted);
        }
        if (!alive || answered.value("error_code") != "team_checkout_preparing") {
            done(answered);
            return;
        }
        // The checkout changed after Git prepared it, so another preparation has begun.
        if (waits < leaderCheckoutExtraWaits) {
            leaderCheckoutWaiters_[sessionId].append(
                {[self, waits](const QJsonObject& next) { self(self, next, waits + 1); }, asked});
            return;
        }
        const QString notice =
            QStringLiteral("The team leader's checkout keeps changing while it is prepared. Try "
                           "again when nothing else changes it.");
        const auto* team = leaderIntegrationTeam(sessionId);
        const auto refused =
            blocked(checkoutBlocked(team ? team->integrationBranch : QString{}, notice));
        if (const auto current = sessions_.find(sessionId); current != sessions_.end())
            noteLeaderCheckoutResult(*current, notice, team_git::CheckoutDelay::none,
                                     /*turnWaits=*/true);
        done(refused);
    };
    leaderCheckoutWaiters_[sessionId].append(
        {[start = std::move(start)](const QJsonObject& outcome) { start(start, outcome, 0); },
         asked});
}

} // namespace faifocode::daemon
