// ADR 0114: a leader's integration branch is fetched behind its turns, and no checkout moves under
// the turn or the job that works in it.
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"
#include "runtime/TeamGit.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>

#include <utility>

namespace faifocode::daemon {
namespace {

// The checkouts `directory` is in: a job may work below the root of its checkout, or in a
// repository inside another one.
QSet<QString> checkoutsOf(const QString& directory) {
    QSet<QString> paths;
    const QString path = QFileInfo(directory).canonicalFilePath();
    if (path.isEmpty())
        return paths;
    QDir folder(path);
    do {
        if (folder.exists(QStringLiteral(".git")))
            paths.insert(folder.path());
    } while (folder.cdUp());
    return paths;
}

} // namespace

QSet<QString> SessionHost::busyIntegrationCheckouts() const {
    QSet<QString> paths;
    for (const auto& session : sessions_)
        if (leaderBusy(session))
            paths.insert(session.stored.worktreePath);
    return paths;
}

QSet<QString> SessionHost::checkoutsInUse() const {
    auto paths = busyIntegrationCheckouts();
    if (!managedTasks_)
        return paths;
    const auto directories = managedTasks_->liveJobDirectories();
    if (!directories) {
        // Unknown: no conversation's checkout moves until the jobs can be read again.
        for (const auto& session : sessions_)
            paths.insert(session.stored.worktreePath);
        return paths;
    }
    for (const auto& directory : *directories)
        paths.unite(checkoutsOf(directory));
    return paths;
}

std::shared_ptr<const CheckoutUse> SessionHost::checkoutUse() {
    checkoutUses_.removeIf([](const auto& use) { return use.expired(); });
    auto use = std::make_shared<const CheckoutUse>(checkoutsInUse());
    checkoutUses_.append(use);
    return use;
}

bool SessionHost::waitForCheckoutMove(const QString& directory, std::function<void()> start) {
    checkoutUses_.removeIf([](const auto& use) { return use.expired(); });
    if (checkoutUses_.isEmpty())
        return false;
    const auto checkouts = checkoutsOf(directory);
    const auto moved = [guard = QPointer<SessionHost>(this), directory, start = std::move(start)] {
        QMetaObject::invokeMethod(
            guard,
            [guard, directory, start] {
                // Another checkout around it may be moving too.
                if (!guard->waitForCheckoutMove(directory, start))
                    start();
            },
            Qt::QueuedConnection);
    };
    // Every Git that may move them later leaves them alone; only the first one wakes the work.
    bool waits = false;
    for (const auto& known : std::as_const(checkoutUses_))
        if (const auto use = known.lock())
            waits = use->enter(checkouts, waits ? std::function<void()>([] {}) : moved) || waits;
    return waits;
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
        bool fetched = false;
        if (planning)
            // Only the round's registration changes, never its files.
            (void)team_git::preparePlanningCheckout(scope, *planning, current, busy);
        else
            fetched = team_git::fetchIntegration(scope) == team_git::IntegrationFetch::fetched;
        QMetaObject::invokeMethod(
            guard,
            [guard, key, scope, fetched] {
                if (!fetched) {
                    guard->finishLeaderFetch(key, scope);
                    return;
                }
                // Asked now: a turn or a job may have started while the remote answered.
                guard->integrationFetches_.start([guard, key, scope, busy = guard->checkoutUse()] {
                    (void)team_git::syncLocalIntegration(scope, *busy);
                    QMetaObject::invokeMethod(
                        guard, [guard, key, scope] { guard->finishLeaderFetch(key, scope); },
                        Qt::QueuedConnection);
                });
            },
            Qt::QueuedConnection);
    });
}

void SessionHost::finishLeaderFetch(const QString& key, const teams::Team& scope) {
    const QString next = integrationFetchesRunning_.take(key);
    const bool fetched =
        !team_git::integrationFreshness(scope.repository, scope.integrationBranch).failed;
    // Every idle leader on this branch follows it now. A busy one does before a later turn.
    for (const auto* other : teams_->teams())
        if (const auto* leader = other->memberWithRole(teams::role::leader);
            leader && other->repository == scope.repository &&
            other->integrationBranch == scope.integrationBranch) {
            // The next failure of the remote is a new one.
            // The next failure is told again, and the journal says so after a restart. A notice
            // about something else stays.
            if (const auto session = sessions_.find(leader->sessionId);
                fetched && session != sessions_.end()) {
                auto& shown = shownLeaderNotice(*session);
                if (shown.fetchFailed || (shown.fetchTold && shown.reason.isEmpty())) {
                    shown = {};
                    appendEvent(*session, "conversation.checkout_ready", {});
                } else if (shown.fetchTold) {
                    shown.fetchTold = false;
                    appendEvent(*session, "conversation.checkout_fetched", {});
                }
            }
            refreshLeaderIntegrationCheckout(leader->sessionId);
        }
    if (!next.isEmpty())
        fetchLeaderIntegration(next);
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

} // namespace faifocode::daemon
