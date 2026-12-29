// SPDX-License-Identifier: MPL-2.0
// What Attention does to a conversation it lists: answering its open question, putting the
// question away and reading its result, each by the daemon session that names it.
#include "agent/AgentSessionManager.h"
#include "agent/AgentSessionState.h"
#include "agent/CodexAppServer.h"

#include <QJsonObject>

#include <utility>

namespace faifocode {

void AgentSessionManager::withdrawQuestionChoices(const SessionPtr& session) {
    bool withdrawn = false;
    for (const char* key : {"context", "choices", "request_id", "revision", "team_decision_id",
                            "pull_request_url", "expected_context_revision"})
        withdrawn = session->openQuestion.remove(QLatin1String(key)) > 0 || withdrawn;
    if (withdrawn)
        emit conversationsChanged(session->path, conversations(session->path));
}

void AgentSessionManager::answerOpenQuestion(const QString& sessionId, const QVariantMap& identity,
                                             const QString& choiceId, AnswerCallback done) {
    const SessionPtr session = sessionForThread(sessionId);
    if (!session || session->running || !session->awaitingReply ||
        session->openQuestion.value(QStringLiteral("request_id")) !=
            identity.value(QStringLiteral("request_id")) ||
        session->openQuestion.value(QStringLiteral("revision")).toLongLong() !=
            identity.value(QStringLiteral("revision")).toLongLong()) {
        done(QStringLiteral("stale_decision"), {});
        return;
    }
    QJsonObject payload{{"choice_id", choiceId}};
    for (const char* key : {"request_id", "revision", "turn_sequence", "expected_context_revision"})
        payload.insert(QLatin1String(key),
                       QJsonValue::fromVariant(identity.value(QLatin1String(key))));
    server_->answerDaemonDecision(
        session->threadId, session->daemonGeneration, payload,
        callbackGuard_.wrap(
            [this, weak = std::weak_ptr<Session>(session),
             requestId = identity.value(QStringLiteral("request_id")),
             done = std::move(done)](const QJsonObject& response, const QString& error) {
                const QString code = response.value("error_code").toString();
                if (!error.isEmpty()) {
                    // The engine no longer takes it: stop offering what it just refused.
                    if (const SessionPtr current = weak.lock();
                        current && code == QStringLiteral("stale_decision") &&
                        current->openQuestion.value(QStringLiteral("request_id")) == requestId)
                        withdrawQuestionChoices(current);
                    done(code, error);
                    return;
                }
                // The turn's events say the same; the list should not wait for them.
                if (const SessionPtr current = weak.lock()) {
                    current->awaitingReply = false;
                    current->openQuestion.clear();
                    emit conversationsChanged(current->path, conversations(current->path));
                }
                done({}, {});
            }));
}

void AgentSessionManager::markSessionDone(const QString& sessionId, AnswerCallback done) {
    const SessionPtr session = sessionForThread(sessionId);
    if (!session || !session->awaitingReply) {
        done(QStringLiteral("stale_decision"), {});
        return;
    }
    serverMarkDaemonSessionDone(
        session->threadId, [this, weak = std::weak_ptr<Session>(session), done = std::move(done)](
                               const QJsonObject& response, const QString& error) {
            if (!error.isEmpty()) {
                done(response.value("error_code").toString(), error);
                return;
            }
            if (const SessionPtr current = weak.lock()) {
                current->awaitingReply = false;
                current->openQuestion.clear();
                emit conversationsChanged(current->path, conversations(current->path));
            }
            done({}, {});
        });
}

void AgentSessionManager::markSessionSeen(const QString& sessionId) {
    if (const SessionPtr session = sessionForThread(sessionId))
        markConversationSeen(session->path, session->id);
}

} // namespace faifocode
