// The user's answers to a team's decisions, shown before the daemon confirmed them. teams_ keeps
// what the daemon said; the answers on their way are laid over it whenever a team is read, so the
// team page, the sidebar and Attention all leave those decisions out at once, and a refusal only
// has to take the layer away.
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"

#include <QPointer>

#include <algorithm>

namespace faifocode {
namespace {

const auto kDecisions = QStringLiteral("decisions");
const auto kOpenDecisions = QStringLiteral("open_decisions");
const auto kState = QStringLiteral("state");

// `team` with those of `ids` that are open marked answered.
QJsonObject withAnswered(QJsonObject team, const QStringList& ids) {
    QJsonArray decisions = team.value(kDecisions).toArray();
    bool changed = false;
    for (qsizetype index = 0; index < decisions.size(); ++index) {
        QJsonObject decision = decisions.at(index).toObject();
        if (decision.value(kState).toString() != QStringLiteral("open") ||
            !ids.contains(decision.value(QStringLiteral("id")).toString()))
            continue;
        decision.insert(kState, QStringLiteral("answered"));
        decisions.replace(index, decision);
        changed = true;
    }
    if (changed)
        team.insert(kDecisions, decisions);
    return team;
}

} // namespace

void TeamDirectory::answerDecisions(const QString& teamId, const QJsonArray& answers, Reply reply) {
    QJsonArray sent;
    QStringList ids;
    for (const auto& answer : answers) {
        const QString id = answer.toObject().value(QStringLiteral("decision_id")).toString();
        if (id.isEmpty() || ids.contains(id) || isAnswering(teamId, id))
            continue;
        ids.append(id);
        sent.append(answer);
    }
    const auto current = team(teamId);
    if (sent.isEmpty() || !current)
        return;
    const int waiting = current->value(kOpenDecisions).toInt();
    // A key of its own: decisions still open can be answered while these are on their way.
    const QString command =
        TeamCommands::key(teamId, QStringLiteral("decision-batch/") + ids.join(QLatin1Char(',')));
    answering_[teamId].append({command, ids, std::max(0, waiting - static_cast<int>(ids.size()))});
    decisionRefusals_.remove(teamId);
    emit changed();
    const QPointer<TeamDirectory> alive(this);
    commands()->send(command, QStringLiteral("submit"),
                     QStringLiteral("team.decisions.answer_batch"),
                     {{QStringLiteral("team_id"), teamId}, {QStringLiteral("answers"), sent}},
                     [alive, teamId, command, reply = std::move(reply)](const QJsonObject& result,
                                                                        const QString& error) {
                         if (alive)
                             alive->finishAnswers(teamId, command, result, error);
                         if (reply)
                             reply(result, error);
                     });
}

void TeamDirectory::finishAnswers(const QString& teamId, const QString& command,
                                  const QJsonObject& result, const QString& error) {
    const auto batches = answering_.find(teamId);
    if (batches == answering_.end())
        return; // the team was deleted meanwhile
    const auto batch =
        std::find_if(batches->begin(), batches->end(),
                     [&command](const Answering& sent) { return sent.command == command; });
    if (batch == batches->end())
        return;
    QStringList accepted;
    if (error.isEmpty())
        for (const auto& id : result.value(QStringLiteral("accepted")).toArray())
            if (batch->decisions.contains(id.toString()))
                accepted.append(id.toString());
    // What was refused waits again, also in the counts of the answers sent after it.
    const int refused = static_cast<int>(batch->decisions.size() - accepted.size());
    for (auto later = std::next(batch); later != batches->end(); ++later)
        later->left += refused;
    batches->erase(batch);
    if (batches->isEmpty())
        answering_.erase(batches);

    // The team in the answer is dropped when an event with a higher revision came first, and an
    // event carries no decisions: they stay answered until the team is read again.
    if (const auto known = teams_.find(teamId); known != teams_.end() && !accepted.isEmpty())
        *known = withAnswered(*known, accepted);
    QStringList reasons;
    if (!error.isEmpty())
        reasons.append(error);
    for (const auto& rejected : result.value(QStringLiteral("rejected")).toArray())
        if (const QString reason =
                rejected.toObject().value(QStringLiteral("error_message")).toString();
            !reason.isEmpty() && !reasons.contains(reason))
            reasons.append(reason);
    if (!reasons.isEmpty())
        decisionRefusals_.insert(teamId, reasons.join(QLatin1Char('\n')));
    emit changed();
}

bool TeamDirectory::isAnswering(const QString& teamId, const QString& decisionId) const {
    const auto batches = answering_.constFind(teamId);
    return batches != answering_.cend() &&
           std::any_of(batches->cbegin(), batches->cend(), [&decisionId](const Answering& sent) {
               return sent.decisions.contains(decisionId);
           });
}

bool TeamDirectory::answersWaitLong(const QString& teamId) const {
    const auto batches = answering_.constFind(teamId);
    return commands_ != nullptr && batches != answering_.cend() &&
           std::any_of(batches->cbegin(), batches->cend(), [this](const Answering& sent) {
               return commands_->isWaitingLong(sent.command);
           });
}

QJsonObject TeamDirectory::shown(const QJsonObject& team) const {
    const auto batches = answering_.constFind(team.value(QStringLiteral("id")).toString());
    if (batches == answering_.cend())
        return team;
    QStringList ids;
    int waiting = team.value(kOpenDecisions).toInt();
    for (const Answering& sent : *batches) {
        ids += sent.decisions;
        // The daemon may have counted these answers already, before its reply is read.
        waiting = std::min(waiting, sent.left);
    }
    QJsonObject shown = withAnswered(team, ids);
    shown.insert(kOpenDecisions, waiting);
    return shown;
}

} // namespace faifocode
