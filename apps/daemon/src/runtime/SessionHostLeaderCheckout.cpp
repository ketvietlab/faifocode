#include "runtime/SessionHost.h"

#include "runtime/TeamGit.h"

namespace ketplus::daemon {
namespace {

bool turnActive(const QString& state) {
    return state == "starting" || state == "running" || state == "waiting_for_input" ||
           state == "stopping";
}

} // namespace

const teams::Team* SessionHost::leaderIntegrationTeam(const QString& sessionId) const {
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    if (!team || team->integrationBranch.isEmpty())
        return nullptr;
    const auto* leader = team->memberWithRole(teams::role::leader);
    if (!leader || leader->sessionId != sessionId)
        return nullptr;
    // A team can also live in an ordinary folder. Such a team has no checkout to lock.
    if (team->sidebarRepository.value_or(QString{}).isEmpty() &&
        sidebarRepositoryAtCreation(team->repository) == std::optional<QString>(QString{}))
        return nullptr;
    return team;
}

QJsonObject SessionHost::prepareLeaderIntegrationCheckout(Session& session) {
    const auto* team = leaderIntegrationTeam(session.stored.id);
    if (!team)
        return {};
    const bool busy = session.startingTurn || session.interruptPending ||
                      turnActive(session.stored.state) || hasLiveBackgroundTasks(session);
    // The local checkout is ready for a later fetch/fast-forward step before admitting the turn.
    const auto ready = team_git::prepareLeaderCheckout(team->repository, team->integrationBranch,
                                                       session.stored.worktreePath, busy);
    if (!ready.error.isEmpty())
        return {{"ok", false},
                {"error_code", "team_checkout_blocked"},
                {"error_message", QStringLiteral("The leader needs integration branch %1. %2")
                                      .arg(team->integrationBranch, ready.error)}};
    const auto moved = moveSessionWorktree(session, ready.worktree, {}, team->integrationBranch);
    return moved.value("ok").toBool() ? QJsonObject{} : moved;
}

void SessionHost::refreshLeaderIntegrationCheckout(const QString& sessionId) {
    auto session = sessions_.find(sessionId);
    // A running turn retains its submitted checkout. The next turn will check the new scope.
    if (session == sessions_.end() || session->startingTurn || turnActive(session->stored.state) ||
        session->interruptPending)
        return;
    const auto refused = prepareLeaderIntegrationCheckout(*session);
    if (!refused.isEmpty())
        appendEvent(*session, "conversation.checkout_blocked",
                    {{"reason", refused.value("error_message")}});
}

} // namespace ketplus::daemon
