// ADR 2026-12-29 (refresh handover draft): the commands of the note a user reads before a
// team refresh. The leader's writing turn is the handover's own (SessionHostLeaderHandover).
#include "agents/AgentBroker.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"
#include "teams/LeaderHandover.h"

#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {

QJsonObject SessionHost::handoverDraftCommand(const QString& type, const QJsonObject& payload) {
    const qint64 teamId = payload.value(QStringLiteral("team_id")).toString().toLongLong();
    const auto refused = [](const QString& code, const QString& message) {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("error_code"), code},
                           {QStringLiteral("error_message"), message}};
    };
    const teams::Team* team = teams_->team(teamId);
    if (!team)
        return refused(QStringLiteral("team_not_found"),
                       QStringLiteral("The team no longer exists."));
    if (type == QStringLiteral("team.refresh_handover.get")) {
        auto answer = teams_->draftJson(teamId);
        if (!answer)
            return refused(QStringLiteral("draft_not_found"),
                           QStringLiteral("There is no handover draft."));
        const teams::Member* leader = team->memberWithRole(teams::role::leader);
        if (const auto it = leader ? sessions_.constFind(leader->sessionId) : sessions_.cend();
            it != sessions_.cend() && it->contextTokens >= 0)
            answer->insert(QStringLiteral("leader_context_tokens"), it->contextTokens);
        answer->insert(QStringLiteral("ok"), true);
        return *answer;
    }
    const QString draftId = payload.value(QStringLiteral("draft_id")).toString();
    teams::TeamCoordinator::DraftResult done;
    if (type == QStringLiteral("team.refresh_handover.prepare")) {
        const qint64 expected = payload.value(QStringLiteral("expected_revision")).toInteger(-1);
        if (expected < 0)
            return refused(QStringLiteral("invalid_payload"),
                           QStringLiteral("Send the team's expected_revision."));
        done = teams_->prepareDraft(teamId, expected);
    } else if (type == QStringLiteral("team.refresh_handover.save")) {
        const qint64 revision = payload.value(QStringLiteral("revision")).toInteger(-1);
        if (revision < 0 || !payload.value(QStringLiteral("note")).isString())
            return refused(QStringLiteral("invalid_payload"),
                           QStringLiteral("Send the draft's revision and the note."));
        done = teams_->saveDraft(teamId, draftId, revision,
                                 payload.value(QStringLiteral("note")).toString());
    } else if (type == QStringLiteral("team.refresh_handover.discard")) {
        done = teams_->discardDraft(teamId, draftId);
    } else {
        return refused(QStringLiteral("unknown_operation"),
                       QStringLiteral("The requested FaifoEngine operation is not supported."));
    }
    team = teams_->team(teamId);
    const QJsonObject teamJson = team ? teams_->teamJson(*team) : QJsonObject{};
    if (!done.result.ok()) {
        QJsonObject failure = refused(done.result.error->code, done.result.error->message);
        failure.insert(QStringLiteral("team"), teamJson);
        if (!done.blockers.isEmpty())
            failure.insert(QStringLiteral("blockers"), done.blockers);
        return failure;
    }
    if (const auto it = sessions_.constFind(done.stopped); it != sessions_.cend())
        interrupt(
            {{QStringLiteral("protocol_version"), protocol::currentVersion},
             {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
             {QStringLiteral("message_type"), QStringLiteral("session.interrupt")},
             {QStringLiteral("sent_at"), protocol::timestamp()},
             {QStringLiteral("session_id"), done.stopped},
             {QStringLiteral("session_generation"), it->stored.generation},
             {QStringLiteral("payload"), QJsonObject{}}});
    scheduleLeaderHandover();
    // What the hold kept queued is delivered once the draft is gone.
    if (type == QStringLiteral("team.refresh_handover.discard"))
        QTimer::singleShot(0, agents_, &AgentBroker::resume);
    QJsonObject answer{{QStringLiteral("ok"), true}, {QStringLiteral("team"), teamJson}};
    if (team && teams::handover::isDraft(team->leaderHandover))
        answer.insert(QStringLiteral("draft"), teams::handover::draftView(team->leaderHandover));
    return answer;
}

} // namespace faifocode::daemon
