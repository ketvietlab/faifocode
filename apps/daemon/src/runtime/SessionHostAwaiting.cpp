#include "runtime/SessionHost.h"

#include "runtime/AwaitingReply.h"
#include "storage/LocalJournal.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <limits>
#include <utility>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

bool boundedPlainText(const QJsonValue& value, qsizetype limit) {
    if (!value.isString())
        return false;
    const QString text = value.toString();
    if (text.trimmed().isEmpty() || text.size() > limit)
        return false;
    for (const QChar ch : text) {
        if (ch.category() == QChar::Other_Control || ch == QChar::LineSeparator ||
            ch == QChar::ParagraphSeparator || (ch.unicode() >= 0x202a && ch.unicode() <= 0x202e) ||
            (ch.unicode() >= 0x2066 && ch.unicode() <= 0x2069))
            return false;
    }
    return true;
}

const QRegularExpression& teamDecisionIdPattern() {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-]{1,32}\\z"));
    return pattern;
}

QString validateDecision(const QJsonObject& payload, QJsonArray* choices) {
    for (auto it = payload.constBegin(); it != payload.constEnd(); ++it) {
        if (it.key() != "summary" && it.key() != "choices" && it.key() != "team_decision_id")
            return QStringLiteral("Unknown decision field.");
    }
    // A team decision brings its own question and choices, as the board shows them.
    if (payload.contains("team_decision_id")) {
        if (!teamDecisionIdPattern().match(payload.value("team_decision_id").toString()).hasMatch())
            return QStringLiteral("team_decision_id must name one of your team's decisions.");
        if (payload.contains("choices"))
            return QStringLiteral("A team decision brings its own choices; give none.");
        return {};
    }
    if (!boundedPlainText(payload.value("summary"), 600))
        return QStringLiteral("summary must be non-empty plain text, at most 600 characters.");
    const auto value = payload.value("choices");
    if (value.isUndefined())
        return {};
    const auto array = value.toArray();
    if (!value.isArray() || array.size() < 2 || array.size() > 4)
        return QStringLiteral("choices must contain 2 to 4 options.");
    static const QRegularExpression idPattern(QStringLiteral("\\A[A-Za-z0-9_-]{1,32}\\z"));
    QSet<QString> ids;
    QSet<QString> labels;
    bool recommendedSeen = false;
    for (const auto& entry : array) {
        const auto choice = entry.toObject();
        const auto id = choice.value("id").toString();
        const auto label = choice.value("label");
        const auto reply = choice.value("reply");
        const auto recommended = choice.value("recommended");
        const auto fields = choice.size() - (choice.contains("recommended") ? 1 : 0);
        if (fields != 3 || !idPattern.match(id).hasMatch() || !boundedPlainText(label, 80) ||
            !boundedPlainText(reply, 320) || !(recommended.isUndefined() || recommended.isBool())) {
            return QStringLiteral("Each choice needs an ASCII id (1–32), plain label (1–80), "
                                  "plain reply (1–320), and may set recommended (boolean).");
        }
        if (recommended.toBool() && std::exchange(recommendedSeen, true))
            return QStringLiteral("Recommend at most one choice.");
        const auto display = label.toString().trimmed();
        const auto displayKey = display.normalized(QString::NormalizationForm_KC).toCaseFolded();
        if (ids.contains(id) || labels.contains(displayKey))
            return QStringLiteral("Choice IDs and visible labels must be unique.");
        ids.insert(id);
        labels.insert(displayKey);
        QJsonObject stored{{"id", id}, {"label", display}, {"reply", reply.toString().trimmed()}};
        if (recommended.toBool())
            stored.insert("recommended", true);
        choices->append(stored);
    }
    return {};
}

} // namespace

// The fallback when the agent did not call request_user_decision: the answer's last paragraph,
// outside code, is a direct question. A summary that ends with a statement asks nothing.
bool answerAsksTheUser(const QString& answer) {
    QString text = answer;
    // Fenced code says nothing about what the agent asks.
    static const QRegularExpression fences(QStringLiteral("```[\\s\\S]*?(```|$)"));
    text.remove(fences);
    const QStringList paragraphs =
        text.split(QRegularExpression(QStringLiteral("\\n\\s*\\n")), Qt::SkipEmptyParts);
    for (auto it = paragraphs.crbegin(); it != paragraphs.crend(); ++it) {
        QString last = it->trimmed();
        if (last.isEmpty())
            continue;
        // A table or a quote that closes the answer is not a question to the user.
        if (last.startsWith(QLatin1Char('|')) || last.startsWith(QLatin1Char('>')))
            return false;
        // Trailing emphasis and closing brackets around the question mark.
        static const QRegularExpression trailing(QStringLiteral("[*_`)\\]\"'”’\\s]+$"));
        last.remove(trailing);
        return last.endsWith(QLatin1Char('?')) || last.endsWith(QChar(0xFF1F));
    }
    return false;
}

const teams::Decision* SessionHost::leaderTeamDecision(const QString& sessionId,
                                                       const QString& decisionId,
                                                       const teams::Team** team) const {
    const auto* found = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const auto* leader = found ? found->memberWithRole(teams::role::leader) : nullptr;
    if (!leader || leader->sessionId != sessionId)
        return nullptr;
    if (team)
        *team = found;
    return found->decision(decisionId);
}

// A card that shows a team decision is answered once that decision is, on the board or here.
QJsonObject SessionHost::teamDecisionReceipt(const QString& sessionId,
                                             const QJsonObject& request) const {
    const auto* decision =
        leaderTeamDecision(sessionId, request.value("team_decision_id").toString(), nullptr);
    if (!decision || decision->state != QStringLiteral("answered"))
        return {};
    QString choiceId;
    for (const auto& value : request.value("choices").toArray())
        if (value.toObject().value("reply").toString() == decision->answer)
            choiceId = value.toObject().value("id").toString();
    return {{"source", "team"},
            {"request_id", request.value("request_id")},
            {"choice_id", choiceId},
            {"label", decision->answer},
            {"sent_at", decision->answeredAt}};
}

bool SessionHost::teamDecisionOpen(const QString& sessionId, const QJsonObject& request) const {
    const auto* decision =
        leaderTeamDecision(sessionId, request.value("team_decision_id").toString(), nullptr);
    return decision && decision->state == QStringLiteral("open");
}

// The owner's choice on a card that shows a team decision answers the decision itself, as the
// board would: the team tells the leader and the task's owner. No chat reply is sent besides.
QJsonObject SessionHost::answerTeamDecision(const Session& session, const QJsonObject& request,
                                            const QString& choiceId) {
    const QString& sessionId = session.stored.id;
    const teams::Team* team = nullptr;
    const auto* linked =
        leaderTeamDecision(sessionId, request.value("team_decision_id").toString(), &team);
    if (!linked || !team)
        return failure("stale_decision", "This request is no longer active.");
    if (linked->state == QStringLiteral("answered")) {
        auto answered = failure("decision_already_answered",
                                QStringLiteral("%1 was already answered.").arg(linked->id));
        answered.insert("receipt", teamDecisionReceipt(sessionId, request));
        return answered;
    }
    if (linked->state != QStringLiteral("open"))
        return failure("stale_decision", QStringLiteral("%1 was withdrawn.").arg(linked->id));
    QString reply;
    for (const auto& value : request.value("choices").toArray())
        if (value.toObject().value("id").toString() == choiceId)
            reply = value.toObject().value("reply").toString();
    if (reply.isEmpty())
        return failure("invalid_choice", "Choose one of this request's replies.");
    const qint64 teamId = team->id;
    const QString decisionId = linked->id;
    // The pointers above are the team's; answering changes it.
    const auto result = teams_->answerDecision(teamId, decisionId, reply, QStringLiteral("user"));
    if (!result.ok())
        return failure(result.error->code, result.error->message);
    return {{"ok", true}, {"accepted", true}, {"receipt", teamDecisionReceipt(sessionId, request)}};
}

bool SessionHost::endsWaitingForUser(const Session& session) {
    return session.decisionRequested || answerAsksTheUser(session.lastAnswerText);
}

void SessionHost::setAwaitingReply(Session& session, const bool awaiting) {
    if (session.stored.awaitingReply == awaiting)
        return;
    session.stored.awaitingReply = awaiting;
    // A failed write leaves the state for this run; the next turn writes it again.
    (void)journal_->setSessionAwaitingReply(session.stored.id, session.stored.generation, awaiting);
}

// The turn's events: its last answer is what the heuristic reads, and the user writing again
// or a new turn starting means the conversation no longer waits.
void SessionHost::noteAwaitingReply(Session& session, const QString& type,
                                    const QJsonObject& payload) {
    if (type == QStringLiteral("user.message") || type == QStringLiteral("turn.started")) {
        if (type == QStringLiteral("user.message")) {
            session.lastAnswerText.clear();
            session.decisionRequested = false;
            session.turnQuestion.clear();
        }
        // Compacting by hand answers nothing: the question before it still waits.
        if (session.compactionSource != QStringLiteral("manual"))
            setAwaitingReply(session, false);
        return;
    }
    if (type != QStringLiteral("item.completed"))
        return;
    const QJsonObject item = payload.value(QStringLiteral("item")).toObject();
    if (item.value(QStringLiteral("type")).toString() != QStringLiteral("agentMessage"))
        return;
    if (const QString text = item.value(QStringLiteral("text")).toString(); !text.isEmpty())
        session.lastAnswerText = text;
}

QJsonObject SessionHost::recordUserDecision(const QString& sessionId, const qint64 generation,
                                            const QJsonObject& payload) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->stored.generation != generation)
        return failure(QStringLiteral("session_not_found"),
                       QStringLiteral("This conversation no longer exists."));
    QJsonArray choices;
    if (const QString invalid = validateDecision(payload, &choices); !invalid.isEmpty())
        return failure(QStringLiteral("invalid_payload"), invalid);
    if (it->stored.turnId.isEmpty() && !it->startingTurn)
        return failure(QStringLiteral("no_turn"),
                       QStringLiteral("Call request_user_decision during a turn."));
    // A leader that asks about a team decision shows that decision: its question, context and
    // choices as the board has them, answered once for both. A summary that opens with the
    // decision's id ("D-11: ...") names it too.
    QString teamDecisionId = payload.value("team_decision_id").toString();
    const bool named = !teamDecisionId.isEmpty();
    if (!named) {
        static const QRegularExpression lead(QStringLiteral("\\A\\s*(D-\\d+)\\b"));
        teamDecisionId = lead.match(payload.value("summary").toString()).captured(1);
    }
    const teams::Decision* linked = nullptr;
    const teams::Team* linkedTeam = nullptr;
    if (!teamDecisionId.isEmpty()) {
        linked = leaderTeamDecision(sessionId, teamDecisionId, &linkedTeam);
        if (!linked || linked->state != QStringLiteral("open")) {
            if (named)
                return failure(
                    QStringLiteral("invalid_payload"),
                    QStringLiteral("%1 is not an open decision of your team.").arg(teamDecisionId));
            linked = nullptr;
        }
    }
    if (linked) {
        choices = {};
        for (qsizetype index = 0; index < linked->choices.size(); ++index) {
            const QString& text = linked->choices.at(index);
            choices.append(QJsonObject{{"id", QStringLiteral("choice-%1").arg(index + 1)},
                                       {"label", text},
                                       {"reply", text},
                                       {"recommended", text == linked->recommended}});
        }
    }
    it->decisionRequested = true;
    QJsonObject result{
        {QStringLiteral("ok"), true},
        {QStringLiteral("accepted"), true},
        {QStringLiteral("note"),
         QStringLiteral("This turn will end as Waiting for you. Ask the question in your "
                        "final answer.")}};
    const auto summary = linked ? linked->question : payload.value("summary").toString().trimmed();
    it->turnQuestion = summary;
    if (choices.isEmpty() || it->submittedContextRevision <= 0) {
        it->turnDecision = {};
        return result;
    }
    auto& decision = it->turnDecision;
    if (decision.value("summary") != summary || decision.value("choices") != choices ||
        decision.value("team_decision_id").toString() != (linked ? linked->id : QString{})) {
        const qint64 revision = decision.value("revision").toInteger() + 1;
        decision = {{"request_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                    {"revision", revision},
                    {"session_id", sessionId},
                    {"session_generation", generation},
                    {"turn_sequence", it->stored.currentTurnSequence},
                    // A running Codex turn can outlive a switch of the next turn's checkout.
                    {"context_revision", it->submittedContextRevision},
                    {"summary", summary},
                    {"choices", choices}};
        if (linked) {
            decision.insert("team_decision_id", linked->id);
            if (!linked->context.isEmpty())
                decision.insert("context", linked->context);
            if (const QString url = linkedTeam->pullRequestOfDecision(linked->id); !url.isEmpty())
                decision.insert("pull_request_url", url);
        }
    }
    result.insert("request_id", decision.value("request_id"));
    result.insert("revision", decision.value("revision"));
    return result;
}

QJsonObject SessionHost::activeUserDecision(const Session& session) const {
    const auto& stored = session.stored;
    if (!stored.awaitingReply || session.startingTurn || stored.state == "running" ||
        stored.state == "starting")
        return {};
    const auto event = journal_->decisionTurnEvent(stored.id, stored.generation,
                                                   stored.currentTurnSequence, "turn.completed");
    const auto decision = event.value("payload").toObject().value("decision_request").toObject();
    if (decision.isEmpty() || decision.value("session_id") != stored.id ||
        decision.value("session_generation") != stored.generation ||
        decision.value("turn_sequence") != stored.currentTurnSequence ||
        !journal_
             ->decisionTurnEvent(stored.id, stored.generation, stored.currentTurnSequence,
                                 "decision.dismissed")
             .isEmpty())
        return {};
    // A team decision does not run in a checkout, so a later one leaves its card as it was;
    // a chat reply would run there. Answered or withdrawn on the board: nothing waits any more.
    if (!decision.contains("team_decision_id")) {
        if (decision.value("context_revision") != stored.contextRevision)
            return {};
    } else {
        const auto* linked =
            leaderTeamDecision(stored.id, decision.value("team_decision_id").toString(), nullptr);
        if (!linked || linked->state != QStringLiteral("open"))
            return {};
    }
    return decision;
}

QJsonObject SessionHost::openQuestion(const Session& session) const {
    const auto& stored = session.stored;
    if (!stored.awaitingReply || session.startingTurn || stored.state == "running" ||
        stored.state == "starting")
        return {};
    const auto event = journal_->decisionTurnEvent(stored.id, stored.generation,
                                                   stored.currentTurnSequence, "turn.completed");
    QJsonObject question{{"turn_sequence", stored.currentTurnSequence}};
    if (const auto askedAt = event.value("sent_at").toString(); !askedAt.isEmpty())
        question.insert("asked_at", askedAt);
    const auto decision = activeUserDecision(session);
    if (decision.isEmpty()) {
        // A recorded request that no longer counts keeps its words to itself.
        const auto payload = event.value("payload").toObject();
        if (const auto summary = payload.value("question_summary").toString(); !summary.isEmpty())
            question.insert("summary", summary);
        return question;
    }
    for (const char* key : {"summary", "context", "choices", "request_id", "revision",
                            "team_decision_id", "pull_request_url"})
        if (const auto value = decision.value(QLatin1String(key)); !value.isUndefined())
            question.insert(QLatin1String(key), value);
    question.insert("expected_context_revision", decision.value("context_revision"));
    return question;
}

QJsonObject SessionHost::answerUserDecision(const QJsonObject& request, const bool localClient) {
    Session* session = nullptr;
    if (const auto failed = checkedSession(request, &session); !failed.isEmpty())
        return failed;
    const auto payload = request.value("payload").toObject();
    const auto requestId = payload.value("request_id").toString();
    const auto choiceId = payload.value("choice_id").toString();
    const auto revision = payload.value("revision").toInteger(-1);
    const auto turn = payload.value("turn_sequence").toInteger(-1);
    const auto context = payload.value("expected_context_revision").toInteger(-1);
    if (payload.size() != 5 || QUuid(requestId).isNull() || choiceId.isEmpty() ||
        choiceId.size() > 32 || revision < 1 || turn < 1 ||
        turn == std::numeric_limits<qint64>::max() || context < 1)
        return failure("invalid_payload", "An exact decision and choice identity are required.");
    const auto stale = [] {
        return failure("stale_decision", "This request is no longer active.");
    };
    const auto& stored = session->stored;
    if (turn > stored.currentTurnSequence)
        return stale();
    const auto event = [this, &stored](qint64 sequence, const QString& type) {
        return journal_->decisionTurnEvent(stored.id, stored.generation, sequence, type);
    };
    const bool currentTurn = turn == stored.currentTurnSequence;
    const auto recorded = event(turn, "turn.completed")
                              .value("payload")
                              .toObject()
                              .value("decision_request")
                              .toObject();
    // A team decision stays open across the leader's turns until someone answers it.
    const bool teamDecision = recorded.contains("team_decision_id");
    // Only a chat reply is bound to the checkout it was asked in. A team decision still has to
    // name the request exactly as recorded, with the revision it had then.
    if (!teamDecision && context != stored.contextRevision)
        return stale();
    const auto decision = currentTurn && !teamDecision ? activeUserDecision(*session) : recorded;
    if (decision.value("request_id") != requestId || decision.value("revision") != revision ||
        decision.value("context_revision") != context || decision.value("turn_sequence") != turn ||
        decision.value("session_id") != stored.id ||
        decision.value("session_generation") != stored.generation)
        return stale();
    if (teamDecision)
        return answerTeamDecision(*session, decision, choiceId);
    if (!currentTurn) {
        const auto next = event(turn + 1, "user.message");
        const auto previous = next.value("payload").toObject().value("decision_reply").toObject();
        if (previous.value("request_id") != requestId || previous.value("revision") != revision)
            return stale();
        if (previous.value("choice_id") != choiceId)
            return failure("decision_already_answered", "The owner already chose another reply.");
        return {{"ok", true},
                {"accepted", true},
                {"duplicate", true},
                {"last_event_cursor", next.value("cursor")}};
    }
    QString reply;
    QString label;
    for (const auto& value : decision.value("choices").toArray()) {
        const auto choice = value.toObject();
        if (choice.value("id") == choiceId) {
            reply = choice.value("reply").toString();
            label = choice.value("label").toString();
            break;
        }
    }
    if (reply.isEmpty())
        return failure("invalid_choice", "Choose one of this request's replies.");
    if (executionDirectory(*session) != stored.worktreePath)
        return stale();
    // Do not copy client options, text, an actor or approval fields. Only the authenticated
    // owner command can supply this metadata to the existing user-message transaction.
    const QJsonObject turnRequest{
        {"session_id", stored.id},
        {"session_generation", stored.generation},
        {"message_id", request.value("message_id")},
        {"payload", QJsonObject{{"prompt", reply}, {"expected_context_revision", context}}}};
    return startTurn(turnRequest, localClient, {},
                     {{"request_id", requestId},
                      {"revision", revision},
                      {"turn_sequence", turn},
                      {"choice_id", choiceId},
                      {"label", label},
                      {"source", "owner"}});
}

void SessionHost::recoverDecisionLaunches() {
    for (const QString& id : sessions_.keys()) {
        auto session = sessions_.find(id);
        if (session == sessions_.end() || !session->decisionLaunchPending)
            continue;
        const auto& stored = session->stored;
        const auto launch = journal_->pendingDecisionLaunch(stored);
        const auto event = journal_->decisionTurnEvent(id, stored.generation,
                                                       stored.currentTurnSequence, "user.message");
        const auto prompt = event.value("payload").toObject();
        auto input = launch.value("input").toArray();
        const auto options = launch.value("options").toObject();
        const auto sourceCursor = launch.value("source_turn_cursor").toInteger();
        if ((sourceCursor > 0 && sourceCursor != event.value("cursor").toInteger()) ||
            !decisionLaunchScopeMatches(*session, launch) || input.isEmpty() ||
            prompt.value("decision_reply").toObject().value("source") != "owner") {
            failTurnStart(*session,
                          QStringLiteral("The decision's original scope is no longer available."));
            continue;
        }
        session->submittedContextRevision = stored.contextRevision;
        session->submittedSourceCursor = sourceCursor;
        session->submittedExecutionDirectory = launch.value("worktree").toString();
        noteWorktreesBeforeTurn(*session);
        if (teams_)
            teams_->userMessageReceived(id);
        addAgentContext(*session, prompt.value("text").toString(), input, true);
        prepareTurn(id, stored.generation, input, options);
    }
}

bool SessionHost::decisionLaunchScopeMatches(const Session& session,
                                             const QJsonObject& launch) const {
    const auto& stored = session.stored;
    const auto* team = leaderIntegrationTeam(stored.id);
    const auto* round = team ? team->activePlanningRound() : nullptr;
    // Legacy queued replies can still dispatch under the existing checks, but do
    // not acquire a transcript receipt from whichever checkout exists now.
    if (launch.contains("source_turn_cursor")) {
        const auto root = journal_->recordedTurnCheckoutRoot(
            stored, stored.contextRevision, launch.value("source_turn_cursor").toInteger());
        if (root.isEmpty() || root != QFileInfo(stored.worktreePath).canonicalFilePath())
            return false;
    }
    return launch.value("worktree") == stored.worktreePath &&
           launch.value("context_revision") == stored.contextRevision &&
           launch.value("options").toObject().value("provider") == stored.adapter &&
           launch.value("leader_team").toInteger() == (team ? team->id : 0) &&
           launch.value("leader_integration").toString() ==
               (team ? team->integrationBranch : QString{}) &&
           launch.value("planning_round").toString() == (round ? round->id : QString{}) &&
           launch.value("planning_revision").toInteger() == (round ? round->revision : 0) &&
           executionDirectory(session) == stored.worktreePath &&
           (!team || leaderCheckoutMatches(session, *team));
}

ProviderAdapter::DispatchGuard SessionHost::decisionDispatchGuard(const Session& session,
                                                                  const QString& directory) {
    if (!session.decisionLaunchPending)
        return {};
    const auto& stored = session.stored;
    return [host = QPointer<SessionHost>(this), id = stored.id, generation = stored.generation,
            turn = stored.currentTurnSequence, directory]() -> QString {
        const auto stale = QStringLiteral("The decision's original scope is no longer available.");
        if (!host)
            return stale;
        auto current = host->sessions_.find(id);
        if (current == host->sessions_.end() || !current->decisionLaunchPending ||
            !current->startingTurn || current->stopRequested ||
            current->stored.generation != generation ||
            current->stored.currentTurnSequence != turn ||
            current->stored.worktreePath != directory ||
            !host->decisionLaunchScopeMatches(
                *current, host->journal_->pendingDecisionLaunch(current->stored)))
            return stale;
        if (!host->journal_->claimDecisionLaunch(current->stored))
            return QStringLiteral("The decision could not be dispatched.");
        // Once launch may have reached a provider, a restart must not replay authority.
        current->decisionLaunchPending = false;
        return {};
    };
}

// "Mark as done": the user saw the question and needs nothing more from this turn.
QJsonObject SessionHost::markSessionDone(const QJsonObject& request) {
    Session* session = nullptr;
    if (const QJsonObject failed = checkedSession(request, &session); !failed.isEmpty())
        return failed;
    const auto decision = activeUserDecision(*session);
    // Also a question without choices: other clients drop it on this event.
    if (!decision.isEmpty() || session->stored.awaitingReply) {
        const auto payload =
            decision.isEmpty() ? QJsonObject{{"turn_sequence", session->stored.currentTurnSequence}}
                               : QJsonObject{{"request_id", decision.value("request_id")},
                                             {"revision", decision.value("revision")}};
        QString error;
        if (!appendEvent(*session, "decision.dismissed", payload, &error))
            return failure("journal_error", error);
        if (const auto failed = checkedSession(request, &session); !failed.isEmpty())
            return failed;
    }
    setAwaitingReply(*session, false);
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("accepted"), true},
            {QStringLiteral("session_id"), session->stored.id},
            {QStringLiteral("session_generation"), session->stored.generation},
            {QStringLiteral("awaiting_reply"), false}};
}

} // namespace faifocode::daemon
