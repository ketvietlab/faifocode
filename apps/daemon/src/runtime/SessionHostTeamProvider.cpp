// T-2: team.provider.set moves a team's members to another provider. Nothing is interrupted:
// each member keeps a pending switch in the team, and its next turn takes it through the
// provider handoff of startTurn (a fresh native context with the conversation's transcript).
#include "runtime/SessionHost.h"

#include "RetiredProviders.h"
#include "agents/ReviewerPolicy.h"
#include "teams/TeamRules.h"

#include <QSet>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

QString providerTitle(const QString& provider) {
    if (provider == QStringLiteral("codex"))
        return QStringLiteral("Codex");
    if (provider == QStringLiteral("claude"))
        return QStringLiteral("Claude");
    if (provider == QStringLiteral("cursor"))
        return QStringLiteral("Cursor");
    if (provider == QStringLiteral("copilot"))
        return QStringLiteral("Copilot");
    if (provider == QStringLiteral("grok"))
        return QStringLiteral("Grok Build");
    if (provider == QStringLiteral("antigravity"))
        return QStringLiteral("Antigravity");
    return provider;
}

// What a provider reported last that keeps every turn from starting (ADR 0110). A reached
// limit is left out: it resets on its own, and a turn says so when it still holds.
QString blockingState(const QString& state) {
    if (state == QStringLiteral("signed_out"))
        return QStringLiteral("it is signed out");
    if (state == QStringLiteral("expired"))
        return QStringLiteral("its sign-in has expired");
    if (state == QStringLiteral("key_rejected"))
        return QStringLiteral("its API key was rejected");
    return {};
}

// The role a switch is checked against: the leader of a team without a reviewer reviews its
// tasks, so it has to stay on an agent that can review. It runs under the team's policy, which
// for the agents that can review is the policy a reviewer would take.
QString reviewingRole(const teams::Team& team, const teams::Member& member) {
    return member.role == teams::role::leader && team.count(teams::role::reviewer) == 0
               ? teams::role::reviewer
               : member.role;
}

} // namespace

QJsonObject SessionHost::providerNotReady(const QString& provider) const {
    if (!teams::rules::knownProvider(provider))
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("Choose the agent the team works with."));
    if (retired_providers::contains(provider))
        return retired_providers::refusal(provider, false);
    if (availableProvider(provider) == nullptr)
        return failure(QStringLiteral("provider_unavailable"), missingProviderMessage(provider));
    if (const QString reason = blockingState(readiness_.reportedState(provider)); !reason.isEmpty())
        return failure(QStringLiteral("provider_not_ready"),
                       QStringLiteral("%1 is not ready: %2. Fix it in Settings → Providers, then "
                                      "try again.")
                           .arg(providerTitle(provider), reason));
    return {};
}

QJsonObject SessionHost::providerSwitchBlocker(const Session& session, const QString& role,
                                               const QString& provider,
                                               const QString& teamPolicy) const {
    // A handoff starts a fresh native context in the worktree the conversation is in now, so a
    // conversation that moved to another worktree takes any provider (startTurn).
    if (role == teams::role::reviewer &&
        !reviewer::supported(provider, reviewer::teamReviewerPolicy(provider, teamPolicy)))
        return {{QStringLiteral("error_code"), QStringLiteral("reviewer_unsupported")},
                {QStringLiteral("reason"), reviewer::unsupportedMessage(provider)}};
    return {};
}

QJsonObject SessionHost::setTeamProvider(const QJsonObject& payload) {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const teams::Team* team = teams_->team(teamId);
    if (!team)
        return failure(QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists."));
    // T-3: the change may give the team Full access, so that a reviewer can move to Codex. It
    // takes the acknowledgement team.create asks for, and is given only with the switch.
    const bool fullAccess = payload.contains(QStringLiteral("execution_policy"));
    if (fullAccess &&
        payload.value(QStringLiteral("execution_policy")).toString() != QStringLiteral("full"))
        return failure(QStringLiteral("invalid_payload"),
                       QStringLiteral("Only Full access can be given with a provider change."));
    if (fullAccess && !payload.value(QStringLiteral("risk_acknowledged")).toBool())
        return failure(QStringLiteral("execution_policy_denied"),
                       QStringLiteral("The requested permission was not authorized."));
    const QString teamPolicy = fullAccess ? QStringLiteral("full") : team->executionPolicy;
    const teams::ProviderSwitch target{
        .provider = payload.value(QStringLiteral("provider")).toString(),
        .model = payload.value(QStringLiteral("model")).toString().trimmed(),
        .effort = payload.value(QStringLiteral("effort")).toString().trimmed()};
    if (const QJsonObject refused = providerNotReady(target.provider); !refused.isEmpty())
        return refused;
    // Without "members" every member moves, and the provider becomes the team's own.
    const bool everyone = !payload.contains(QStringLiteral("members"));
    QStringList chosen;
    if (everyone) {
        chosen = team->memberSessions();
    } else {
        for (const QJsonValue& value : payload.value(QStringLiteral("members")).toArray()) {
            const QString sessionId = value.toString();
            if (!team->member(sessionId))
                return failure(QStringLiteral("not_member"),
                               QStringLiteral("Choose members of this team."));
            if (!chosen.contains(sessionId))
                chosen.append(sessionId);
        }
        if (chosen.isEmpty())
            return failure(QStringLiteral("invalid_payload"),
                           QStringLiteral("Choose at least one member."));
    }
    // A reviewer that could not review on the new provider refuses the whole change: the team
    // keeps its permissions, and Full access is the user's own choice, asked for separately.
    for (const QString& sessionId : std::as_const(chosen)) {
        const teams::Member* member = team->member(sessionId);
        if (reviewingRole(*team, *member) == teams::role::reviewer &&
            !reviewer::supported(target.provider,
                                 reviewer::teamReviewerPolicy(target.provider, teamPolicy))) {
            const bool leader = member->role == teams::role::leader;
            QJsonObject refused = failure(
                QStringLiteral("reviewer_unsupported"),
                reviewer::unsupportedMessage(target.provider) +
                    (leader ? QStringLiteral(" The leader reviews while the team has no "
                                             "reviewer: give the team Full access or a reviewer "
                                             "first, or keep the leader's agent.")
                            : QStringLiteral(" Give the team Full access first, or keep the "
                                             "reviewer's agent.")));
            refused.insert(QStringLiteral("role"), member->role);
            refused.insert(QStringLiteral("session_id"), sessionId);
            return refused;
        }
    }
    QStringList switching;
    QJsonArray skipped;
    QJsonArray results;
    for (const QString& sessionId : std::as_const(chosen)) {
        const teams::Member* member = team->member(sessionId);
        QJsonObject result{{QStringLiteral("session_id"), sessionId},
                           {QStringLiteral("name"), member->name},
                           {QStringLiteral("role"), member->role}};
        const auto session = sessions_.constFind(sessionId);
        QJsonObject blocker;
        if (session == sessions_.cend())
            blocker = {{QStringLiteral("error_code"), QStringLiteral("session_not_found")},
                       {QStringLiteral("reason"),
                        QStringLiteral("The member's conversation no longer exists.")}};
        else
            blocker = providerSwitchBlocker(*session, reviewingRole(*team, *member),
                                            target.provider, teamPolicy);
        if (!blocker.isEmpty()) {
            for (auto it = blocker.constBegin(); it != blocker.constEnd(); ++it)
                result.insert(it.key(), it.value());
            result.insert(QStringLiteral("status"), QStringLiteral("skipped"));
            skipped.append(QJsonObject{
                {QStringLiteral("session_id"), sessionId},
                {QStringLiteral("name"), member->name},
                {QStringLiteral("error_code"), blocker.value(QStringLiteral("error_code"))},
                {QStringLiteral("reason"), blocker.value(QStringLiteral("reason"))}});
            results.append(result);
            continue;
        }
        // Already there, with nothing else to change: nothing waits, and an earlier pending
        // switch is withdrawn.
        // An empty model or effort asks for no change; a given one must be what it runs.
        if (session->stored.adapter == target.provider &&
            (target.model.isEmpty() || session->stored.model == target.model) &&
            (target.effort.isEmpty() || session->stored.effort == target.effort)) {
            result.insert(QStringLiteral("status"), QStringLiteral("unchanged"));
            results.append(result);
            continue;
        }
        switching.append(sessionId);
        result.insert(QStringLiteral("status"), QStringLiteral("pending"));
        // A running turn, or one that waits for an approval, finishes on its provider first.
        result.insert(QStringLiteral("applies"), agentConversationOf(*session).idle
                                                     ? QStringLiteral("next_turn")
                                                     : QStringLiteral("after_current_turn"));
        results.append(result);
    }
    // Full access comes with a switch that holds for some member, never on its own.
    const auto changed =
        teams_->setProvider(teamId, target, chosen, switching, skipped, everyone,
                            QStringLiteral("user"), fullAccess && skipped.size() < chosen.size());
    if (!changed.ok())
        return failure(changed.error->code, changed.error->message);
    const teams::Team* now = teams_->team(teamId);
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("team"), now ? teams_->teamJson(*now) : QJsonObject{}},
            {QStringLiteral("results"), results}};
}

SessionHost::TeamProviderSwitch SessionHost::takeTeamProviderSwitch(const Session& session,
                                                                    QJsonObject& options) const {
    if (!teams_ || !teams_->isLoaded())
        return {};
    const teams::Team* team = teams_->teamOf(session.stored.id);
    const teams::Member* member = team ? team->member(session.stored.id) : nullptr;
    if (!member)
        return {};
    TeamProviderSwitch change{.policy = member->pendingPolicy};
    auto pending = member->pendingSwitch;
    // T-59: a composer may still hold an agent asked for earlier, so while a switch waits only
    // `agent_chosen` makes the turn's options the user's newer choice. With nothing waiting,
    // another agent than the running one is what the turn asks for.
    QString named = options.value(QStringLiteral("provider")).toString().trimmed().toLower();
    const bool explicitly = pending && options.value(QStringLiteral("agent_chosen")).toBool();
    if (explicitly && named.isEmpty())
        named = pending->provider;
    if (explicitly || (!pending && !named.isEmpty() && named != session.stored.adapter)) {
        change.chosen = true;
        options.insert(QStringLiteral("provider"), named);
        pending =
            teams::ProviderSwitch{.provider = named,
                                  .model = options.value(QStringLiteral("model")).toString(),
                                  .effort = options.value(QStringLiteral("effort")).toString()};
    }
    if (!pending)
        return change;
    // What held when the switch was asked may not hold now: the member may have moved to a
    // task worktree, or the provider may have signed out. It then stays where it is.
    QJsonObject blocker = providerSwitchBlocker(session, reviewingRole(*team, *member),
                                                pending->provider, team->executionPolicy);
    if (blocker.isEmpty())
        if (const QJsonObject refused = providerNotReady(pending->provider); !refused.isEmpty())
            blocker = {{QStringLiteral("error_code"), refused.value(QStringLiteral("error_code"))},
                       {QStringLiteral("reason"), refused.value(QStringLiteral("error_message"))}};
    if (change.chosen) {
        // The turn itself carries the choice: startTurn checks the rest, as before.
        change.refused = blocker;
        change.applies = pending;
        return change;
    }
    if (!blocker.isEmpty()) {
        change.dropped = blocker.value(QStringLiteral("reason")).toString();
        return change;
    }
    options.insert(QStringLiteral("provider"), pending->provider);
    // A model or effort chosen for the previous provider does not carry over.
    for (const auto& [key, value] : {std::pair{QStringLiteral("model"), pending->model},
                                     std::pair{QStringLiteral("effort"), pending->effort}}) {
        if (value.isEmpty())
            options.remove(key);
        else
            options.insert(key, value);
    }
    if (pending->provider != QStringLiteral("codex") &&
        pending->provider != QStringLiteral("claude"))
        options.insert(QStringLiteral("compactWindow"), QJsonValue(QJsonValue::Null));
    change.applies = pending;
    return change;
}

void SessionHost::applyTeamProviderSwitch(Session& session,
                                          const TeamProviderSwitch& change) const {
    // T-3: the team's Full access reaches the member with this turn; the turn says so.
    if (!change.policy.isEmpty())
        session.stored.executionPolicy = change.policy;
    if (!change.applies)
        return;
    // Empty is the provider's default; startTurn applies a non-empty one from the options.
    session.stored.model = change.applies->model;
    session.stored.effort = change.applies->effort;
    // faifocode#295: a Codex, Cursor or Antigravity reviewer takes the team's Full access (checked
    // when taken); any other reviewer keeps a conversation's default. The team's own policy never
    // changes here; team.provider.set changes it, with the user's acknowledgement (T-3).
    const teams::Team* team = teams_->teamOf(session.stored.id);
    const teams::Member* member = team ? team->member(session.stored.id) : nullptr;
    if (member && member->role == teams::role::reviewer) {
        const QString policy =
            reviewer::teamReviewerPolicy(change.applies->provider, team->executionPolicy);
        session.stored.executionPolicy =
            policy.isEmpty() ? StoredSession{}.executionPolicy : policy;
    }
}

void SessionHost::finishTeamProviderSwitch(Session& session, const TeamProviderSwitch& change) {
    if (!change.policy.isEmpty())
        teams_->finishPolicy(session.stored.id);
    if (!change.applies && change.dropped.isEmpty())
        return;
    // Codex is told the member's name once its thread starts, as for a new member.
    if (change.applies && change.applies->provider == QStringLiteral("codex"))
        session.pendingProviderTitle = session.stored.title;
    if (change.chosen) {
        teams_->withdrawProviderSwitch(session.stored.id);
        return;
    }
    teams_->finishProviderSwitch(session.stored.id, change.dropped);
}

} // namespace faifocode::daemon
