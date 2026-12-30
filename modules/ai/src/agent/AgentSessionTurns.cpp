#include "agent/AgentSessionManager.h"

#include "agent/CodexAppServer.h"
#include "agent/CodexRateLimits.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QUrl>
#include <QUuid>

#include "agent/AgentImageSend.h"
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentSessionState.h"

namespace faifocode {
using namespace agent_message;

void AgentSessionManager::ensureThread(const SessionPtr& session) {
    if (session->cancelRequested) {
        if (stopImageSend(session, QStringLiteral("The message was stopped.")))
            return;
        updateState(session, QStringLiteral("Canceled"), false);
        return;
    }
    if (session->readyInProcess) {
        startTurn(session);
        return;
    }

    if (session->threadId.isEmpty()) {
        QJsonObject params{{QStringLiteral("cwd"), session->path},
                           {QStringLiteral("sandbox"), QStringLiteral("workspace-write")},
                           {QStringLiteral("approvalPolicy"), QStringLiteral("never")},
                           {QStringLiteral("approvalsReviewer"), QStringLiteral("user")},
                           {QStringLiteral("ephemeral"), false},
                           {QStringLiteral("experimentalRawEvents"), false}};
        const auto permissions = CodexAppServer::permissionParams(
            session->options.value("permission").toString(), false);
        for (auto it = permissions.begin(); it != permissions.end(); ++it)
            params.insert(it.key(), it.value());
        if (!session->model.isEmpty()) {
            params.insert(QStringLiteral("model"), session->model);
        } else {
            applyModelOverride(params, false);
        }
        if (session->imageSend && session->imageSend->stage &&
            session->imageSend->stage->isPrepared()) {
            params.insert(QStringLiteral("preparedSessionId"),
                          session->imageSend->stage->sessionId());
            params.insert(QStringLiteral("background"),
                          !isActiveSession(session) || activePath_ != session->path);
        }
        const QPointer<AgentSessionManager> guard(this);
        serverCall(QStringLiteral("thread/start"), params,
                   [guard, this, session](const QJsonObject& result, const QString& error) {
                       if (!guard)
                           return;
                       if (!error.isEmpty()) {
                           failSession(session, error);
                           return;
                       }
                       const QJsonObject thread = result.value(QStringLiteral("thread")).toObject();
                       session->threadId = thread.value(QStringLiteral("id")).toString();
                       if (session->threadId.isEmpty()) {
                           failSession(session, QStringLiteral("Codex returned no thread id."));
                           return;
                       }
                       session->readyInProcess = true;
                       session->historyLoaded = true;
                       emitHistoryState(session);
                       sessionsByThread_.insert(session->threadId, session);
                       persistWorkspace(session->path);
                       startTurn(session);
                   });
        return;
    }

    QJsonObject params{{QStringLiteral("threadId"), session->threadId},
                       {QStringLiteral("cwd"), session->path},
                       {QStringLiteral("sandbox"), QStringLiteral("workspace-write")},
                       {QStringLiteral("approvalPolicy"), QStringLiteral("never")},
                       {QStringLiteral("approvalsReviewer"), QStringLiteral("user")},
                       {QStringLiteral("excludeTurns"), true}};
    const auto permissions =
        CodexAppServer::permissionParams(session->options.value("permission").toString(), false);
    for (auto it = permissions.begin(); it != permissions.end(); ++it)
        params.insert(it.key(), it.value());
    if (!session->model.isEmpty()) {
        params.insert(QStringLiteral("model"), session->model);
    } else {
        applyModelOverride(params, false);
    }
    const QPointer<AgentSessionManager> guard(this);
    serverCall(QStringLiteral("thread/resume"), params,
               [guard, this, session](const QJsonObject& result, const QString& error) {
                   if (!guard)
                       return;
                   if (!error.isEmpty()) {
                       if (session->pendingCompact || session->pendingHandover) {
                           failSession(session, error);
                           return;
                       }
                       // Its images were staged for this conversation, not for a new one.
                       if (stopImageSend(session, error))
                           return;
                       sessionsByThread_.remove(session->threadId);
                       session->threadId.clear();
                       session->readyInProcess = false;
                       persistWorkspace(session->path);
                       ensureThread(session);
                       return;
                   }
                   session->readyInProcess = true;
                   const QJsonObject thread = result.value(QStringLiteral("thread")).toObject();
                   if (!session->historyLoaded) {
                       if (!thread.value("turns").toArray().isEmpty())
                           hydrateHistory(session, thread);
                       else
                           loadHistoryPage(session);
                   }
                   sessionsByThread_.insert(session->threadId, session);
                   startTurn(session);
               });
}

void AgentSessionManager::startTurn(const SessionPtr& session) {
    if (session->cancelRequested) {
        session->pendingPrompt.clear();
        if (stopImageSend(session, QStringLiteral("The message was stopped.")))
            return;
        updateState(session, QStringLiteral("Canceled"), false);
        return;
    }
    if (session->pendingHandover) {
        session->pendingHandover = false;
        const QPointer<AgentSessionManager> guard(this);
        serverCall(QStringLiteral("thread/handover/start"),
                   {{QStringLiteral("threadId"), session->threadId}},
                   [guard, this, session](const QJsonObject&, const QString& error) {
                       if (!guard || error.isEmpty())
                           return;
                       if (session->turnId.isEmpty())
                           updateState(session, QStringLiteral("Ready"), false);
                       emit errorOccurred(QStringLiteral("Could not hand over: %1").arg(error));
                   });
        return;
    }
    if (session->pendingCompact) {
        session->pendingCompact = false;
        const QPointer<AgentSessionManager> guard(this);
        const bool daemon = server_->usesDaemon();
        QJsonObject params{{QStringLiteral("threadId"), session->threadId}};
        // Daemon-only: it refuses when the conversation is with another provider.
        if (daemon)
            params.insert(QStringLiteral("provider"), session->pendingCompactProvider);
        serverCall(QStringLiteral("thread/compact/start"), params,
                   [guard, this, session, daemon](const QJsonObject&, const QString& error) {
                       if (!guard)
                           return;
                       if (!error.isEmpty() && daemon) {
                           // Refused before anything ran: the conversation is as it was, unless
                           // another client's turn already runs in it.
                           if (session->turnId.isEmpty())
                               updateState(session, QStringLiteral("Ready"), false);
                           emit errorOccurred(
                               QStringLiteral("Could not compact context: %1").arg(error));
                           return;
                       }
                       if (!error.isEmpty())
                           failSession(session,
                                       QStringLiteral("Could not compact context: %1").arg(error));
                       // The response only acknowledges the request; item/turn events finish it.
                   });
        return;
    }
    const QString prompt = std::exchange(session->pendingPrompt, {});
    if (prompt.isEmpty()) {
        failSession(session, QStringLiteral("The pending prompt was lost."));
        return;
    }
    QJsonObject params{
        {QStringLiteral("threadId"), session->threadId},
        {QStringLiteral("cwd"), session->path},
        {QStringLiteral("approvalPolicy"), QStringLiteral("never")},
        {QStringLiteral("input"), std::exchange(session->pendingInput, {})},
        // Daemon-only: the transcript shows this, not the wrapped input text.
        {QStringLiteral("displayText"), prompt},
        {QStringLiteral("clientMessageId"), std::exchange(session->pendingClientMessageId, {})}};
    const auto permissionParams =
        CodexAppServer::permissionParams(session->options.value("permission").toString(), true);
    for (auto it = permissionParams.begin(); it != permissionParams.end(); ++it)
        params.insert(it.key(), it.value());
    if (session->model.isEmpty()) {
        applyModelOverride(params, true);
    }
    for (const QString& key :
         {QStringLiteral("model"), QStringLiteral("effort"), QStringLiteral("provider")}) {
        const QString value = session->options.value(key).toString();
        if (!value.isEmpty())
            params.insert(key, value);
    }
    if (const ImageSendPtr& send = session->imageSend; send && !send->steering && send->stage) {
        params.insert(QStringLiteral("attachmentIds"), send->attachmentIds());
        params.insert(QStringLiteral("preparedSession"), send->stage->isPrepared());
    }
    dispatchTurn(session, params);
}

QVariantMap AgentSessionManager::unsentTurn(const QString& worktreePath) const {
    const auto session = sessions_.value(normalizedPath(worktreePath));
    if (!session || session->unsentTurn.isEmpty())
        return {};
    return {{"id", session->unsentTurn.value("clientMessageId").toString()},
            {"text", session->unsentTurn.value("displayText").toString()},
            {"error", session->unsentTurnError},
            {"retrying", session->unsentTurnInFlight}};
}

void AgentSessionManager::actOnUnsentTurn(const QString& worktreePath, const QString& id,
                                          const bool retry) {
    const auto session = sessions_.value(normalizedPath(worktreePath));
    if (!session || !isActiveSession(session) || session->running || session->unsentTurnInFlight ||
        id.isEmpty() || session->unsentTurn.value("clientMessageId").toString() != id)
        return;
    if (!retry) {
        session->unsentTurn = {};
        session->unsentTurnError.clear();
        emit submissionSettled(session->path, session->id, false);
        emit sessionStateChanged(session->path, session->title, session->status, session->running);
        return;
    }
    session->unsentTurnInFlight = true;
    session->cancelRequested = false;
    dispatchTurn(session, session->unsentTurn);
}

void AgentSessionManager::dispatchTurn(const SessionPtr& session, const QJsonObject& params) {
    session->turnId.clear();
    session->messageIndexByItem.clear();
    session->agentMessagePhaseByItem.clear();
    session->deferredAgentTextByItem.clear();
    session->deferredAgentCursorByItem.clear();
    session->deferredAgentOrder.clear();
    session->explicitFinalInTurn = false;
    updateState(session, QStringLiteral("Thinking…"), true);
    const QPointer<AgentSessionManager> guard(this);
    const ImageSendPtr staged =
        params.contains(QStringLiteral("attachmentIds")) ? session->imageSend : ImageSendPtr{};
    if (staged)
        staged->unconfirmed = true;
    serverCall(
        QStringLiteral("turn/start"), params,
        [guard, this, session, params, staged](const QJsonObject& result, const QString& error) {
            if (!guard || session->threadId != params.value("threadId").toString())
                return;
            const bool retrying = std::exchange(session->unsentTurnInFlight, false);
            if (!error.isEmpty()) {
                // A journal echo can settle this retry before the IPC reply arrives.
                if (retrying && session->unsentTurn.isEmpty())
                    return;
                // Nothing was journaled: the prompt's local row goes, whether it
                // waits under Unsent message or the turn failed.
                const QString code = result.value("error_code").toString();
                if (staged) {
                    // Its journal echo came before the connection dropped.
                    if (session->imageSend != staged)
                        return;
                    staged->unconfirmed = code.isEmpty();
                    stopImageSend(session, error);
                    return;
                }
                removeLocalUserMessage(session, params.value("clientMessageId").toString());
                // Left behind by an app that quit before its first turn was answered.
                if (code.startsWith(QStringLiteral("preparation_")))
                    forgetThread(session);
                const auto retry = result.value("retryStart").toObject();
                if (!retry.isEmpty() || retrying) {
                    session->unsentTurn = params;
                    if (!retry.isEmpty())
                        session->unsentTurn.insert("retryStart", retry);
                    session->unsentTurnError = error;
                    session->cancelRequested = false;
                    updateState(session, QStringLiteral("Message not sent"), false);
                    return;
                }
                failSession(session, error);
                return;
            }
            if (staged && session->imageSend == staged)
                acceptImageSend(session);
            emit submissionSettled(session->path, session->id, false);
            if (retrying) {
                session->unsentTurn = {};
                session->unsentTurnError.clear();
                if (isActiveSession(session))
                    emit sessionStateChanged(session->path, session->title, session->status,
                                             session->running);
            }
            session->turnId = result.value(QStringLiteral("turn"))
                                  .toObject()
                                  .value(QStringLiteral("id"))
                                  .toString();
            if (session->customTitle)
                syncConversationTitle(session);
            if (session->cancelRequested) {
                cancelSession(session);
            }
        });
}

} // namespace faifocode
