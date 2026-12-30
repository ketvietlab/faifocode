// ADR 0114, open point 2: the automatic-turn budget. The daemon keeps the global value every
// new team starts from; each team keeps its own, which the user changes while it runs.
#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"
#include "teams/LeaderUpdates.h"

namespace faifocode::daemon::teams {

TeamResult TeamCoordinator::updateSharedRules(const qint64 teamId, const QJsonObject& changes,
                                              const QString& actor) {
    if (actor != QStringLiteral("user"))
        return {.error = TeamError{QStringLiteral("role_forbidden"),
                                   QStringLiteral("Only the owner can save shared rules.")}};
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = TeamError{QStringLiteral("team_not_found"),
                                   QStringLiteral("The team no longer exists.")}};

    const qint64 expected = changes.value(QStringLiteral("expected_rules_revision")).toInteger(-1);
    const auto value = changes.value(QStringLiteral("shared_rules"));
    if (expected < 0 || !value.isString() ||
        value.toString().toUtf8().size() > maximumSharedRulesBytes)
        return {.error = TeamError{QStringLiteral("invalid_payload"),
                                   QStringLiteral("Supply a rules revision and text of at most "
                                                  "%1 UTF-8 bytes.")
                                       .arg(maximumSharedRulesBytes)}};
    if (expected != team->sharedRulesRevision)
        return {.error = TeamError{QStringLiteral("stale_revision"),
                                   QStringLiteral("The shared rules changed. Reopen the editor "
                                                  "to read the latest version.")}};
    const QString text = value.toString().trimmed();
    if (text == team->sharedRules)
        return {.teamId = teamId};

    // This setting does not run task transitions or pump the review or digest queues.
    Team next = *team;
    next.sharedRules = text;
    next.sharedRulesRevision = expected + 1;
    next.settingsRevision = ++next.revision;
    next.changedAt = nowIso();
    const auto message = text.isEmpty()
                             ? QT_TRANSLATE_NOOP("Team", "Shared rules cleared (version %1).")
                             : QT_TRANSLATE_NOOP("Team", "Shared rules saved (version %1).");
    const TeamUpdateRecord update{
        .teamId = teamId,
        .at = next.changedAt,
        .actor = actor,
        .kind = QStringLiteral("shared_rules"),
        .text = say(next.language, message).arg(next.sharedRulesRevision),
        .data = {{QStringLiteral("rules_revision"), next.sharedRulesRevision}},
        .actionable = false};
    QString error;
    if (!journal_->saveTeam(teamId, team->revision, toJson(next), next.memberSessions(), &error,
                            {update}))
        return {.error = TeamError{QStringLiteral("journal_error"), error}};
    *team = std::move(next);
    emit teamChanged(directoryJson(*team));
    return {.teamId = teamId};
}

QJsonObject TeamCoordinator::teamSettings() const {
    return {{QStringLiteral("turn_budget"), turnBudgetSetting()},
            {QStringLiteral("turn_budget_minimum"), minimumTurnBudget},
            {QStringLiteral("turn_budget_maximum"), maximumTurnBudget},
            {QStringLiteral("turn_budget_default"), defaultTurnBudget},
            {QStringLiteral("leader_updates"), leader_updates::toJson(leaderHoldsSetting())},
            {QStringLiteral("leader_updates_default"), leader_updates::toJson({})}};
}

int TeamCoordinator::turnBudgetSetting() const {
    int budget = defaultTurnBudget;
    // A stored value outside the range (a journal written by hand) counts as none.
    if (rules::validTurnBudget(journal_->teamSettings().value(QStringLiteral("turn_budget")),
                               &budget))
        return defaultTurnBudget;
    return budget;
}

std::optional<TeamError> TeamCoordinator::updateTeamSettings(const QJsonObject& changes) {
    QJsonObject settings = journal_->teamSettings();
    const LeaderHolds before = leaderHoldsSetting();
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
        if (it.key() == QStringLiteral("leader_updates")) {
            LeaderHolds holds;
            if (auto invalid = leader_updates::read(it.value(), &holds))
                return invalid;
            settings.insert(it.key(), leader_updates::toJson(holds));
            continue;
        }
        if (it.key() != QStringLiteral("turn_budget"))
            return TeamError{QStringLiteral("invalid_payload"),
                             QStringLiteral("Teams have no setting %1.").arg(it.key())};
        int budget = 0;
        if (auto invalid = rules::validTurnBudget(it.value(), &budget))
            return invalid;
        settings.insert(it.key(), budget);
    }
    QString error;
    if (!journal_->saveTeamSettings(settings, &error))
        return TeamError{QStringLiteral("journal_error"),
                         error.isEmpty() ? QStringLiteral("The journal refused the change.")
                                         : error};
    // Unlike the budget, the holds are those of every team without its own, now.
    if (leaderHoldsSetting() != before)
        for (const Team* team : teams({}))
            if (!team->leaderHolds)
                leaderHoldsChanged(team->id);
    return std::nullopt;
}

LeaderHolds TeamCoordinator::leaderHoldsSetting() const {
    return leader_updates::fromStored(
               journal_->teamSettings().value(QStringLiteral("leader_updates")))
        .value_or(LeaderHolds{});
}

std::optional<TeamError> TeamCoordinator::changeLeaderUpdates(Team& team, const QJsonValue& value,
                                                              QList<Update>& updates) {
    std::optional<LeaderHolds> holds;
    if (!value.isNull()) {
        holds.emplace();
        if (auto invalid = leader_updates::read(value, &*holds))
            return invalid;
    }
    if (holds == team.leaderHolds)
        return std::nullopt;
    updates.append(
        {.kind = QStringLiteral("leader_updates"),
         .text = holds ? say(team.language,
                             QT_TRANSLATE_NOOP("Team", "Leader updates: set for this team."))
                       : say(team.language,
                             QT_TRANSLATE_NOOP("Team", "Leader updates: as in Settings.")),
         .data = {{QStringLiteral("from"), leader_updates::stored(team.leaderHolds)},
                  {QStringLiteral("to"), leader_updates::stored(holds)}}});
    team.leaderHolds = holds;
    return std::nullopt;
}

std::optional<TeamError> TeamCoordinator::changeTurnBudget(Team& team, const QJsonValue& value,
                                                           QList<Update>& updates) {
    int budget = 0;
    if (auto invalid = rules::validTurnBudget(value, &budget))
        return invalid;
    if (budget == team.turnBudget)
        return std::nullopt;
    const bool unlimited = budget == unlimitedTurnBudget;
    updates.append(
        {.kind = QStringLiteral("turn_budget"),
         .text = unlimited ? say(team.language,
                                 QT_TRANSLATE_NOOP("Team", "Automatic turns: no limit, %1 used."))
                                 .arg(team.automaticTurns)
                           : say(team.language,
                                 QT_TRANSLATE_NOOP("Team", "Automatic turns: %1, %2 used."))
                                 .arg(budget)
                                 .arg(team.automaticTurns),
         .data = {{QStringLiteral("from"), team.turnBudget}, {QStringLiteral("to"), budget}}});
    team.turnBudget = budget;
    // The question "used its N automatic turns" no longer holds when turns are left: the team
    // runs again and its held messages go out (update() releases them).
    if (team.paused && team.pausedReason == QStringLiteral("budget") && !team.turnBudgetUsed()) {
        team.paused = false;
        team.pausedReason.clear();
        for (Decision& decision : team.decisions)
            if (decision.kind == QStringLiteral("budget") &&
                decision.state == QStringLiteral("open")) {
                decision.state = QStringLiteral("withdrawn");
                decision.reason =
                    unlimited
                        ? say(team.language,
                              QT_TRANSLATE_NOOP("Team", "Automatic turns now have no limit."))
                        : say(team.language,
                              QT_TRANSLATE_NOOP("Team", "The budget is now %1 automatic turns."))
                              .arg(budget);
                decision.answeredAt = nowIso();
            }
        updates.append(
            {.kind = QStringLiteral("resumed"),
             .text =
                 unlimited
                     ? say(team.language,
                           QT_TRANSLATE_NOOP("Team", "Automatic turns resumed: %1 used, no limit."))
                           .arg(team.automaticTurns)
                     : say(team.language,
                           QT_TRANSLATE_NOOP("Team", "Automatic turns resumed: %1 of %2 used."))
                           .arg(team.automaticTurns)
                           .arg(budget)});
    }
    return std::nullopt;
}

} // namespace faifocode::daemon::teams
