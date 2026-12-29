#include "BrowserToolLaunch.h"
#include "ComputerToolLaunch.h"
#include "browser/BrowserTabLaunch.h"
#include "providers/acp/AcpAdapter.h"

#include <QCoreApplication>

namespace faifocode::daemon {

void AcpAdapter::ensureAcpSession(const QString& faifocodeSessionId, const QString& cwd,
                                  const QString& resume, const QString& model, bool strictMode,
                                  Callback callback) {
    auto launch =
        browser_tools::browserLaunchFromUserSettings(QCoreApplication::applicationDirPath());
    browser_tab::addEnvironment(launch, browserTabChannels_.value(faifocodeSessionId));
    QString turnEndFile;
    if (launch) {
        // The agent keeps this server across turns; finishTurn signals it to close what the
        // finished turn left open.
        turnEndFile = browser_tools::turnEndSignalFile(
            launch->env.value(QStringLiteral("FAIFOCODE_BROWSER_ARTIFACTS")), faifocodeSessionId);
        if (!turnEndFile.isEmpty())
            launch->env.insert(QLatin1String(browser_tools::turnEndFileVariable), turnEndFile);
    }
    const QJsonArray browserServers = browser_tools::acpMcpServers(launch);
    const bool browserInjected = !browserServers.isEmpty();
    // ADR 0030: the computer front is bound to this conversation by its token.
    const auto computer = computer_tools::launchFromUserSettings(
        faifocodeSessionId, QCoreApplication::applicationDirPath());
    QJsonArray servers = computer_tools::withAcpMcpServer(browserServers, computer);
    // ADR 0027: the conversation's own faifocode_agents server, when SessionHost supplied one.
    const QJsonObject agentServer = agentServers_.value(faifocodeSessionId);
    if (!agentServer.isEmpty())
        servers.append(agentServer);
    servers = sessionMcpServers(servers);
    const auto bind = [this, faifocodeSessionId, callback = std::move(callback), model, strictMode,
                       browserInjected, agentsInjected = !agentServer.isEmpty(),
                       computerInjected = computer.has_value(),
                       turnEndFile](const QJsonObject& result, const QString& error) {
        if (cancelledPreparations_.contains(faifocodeSessionId)) {
            if (!turnEndFile.isEmpty())
                browser_tools::signalTurnEnd(turnEndFile);
            callback({}, QStringLiteral("Turn preparation was stopped."));
            return;
        }
        if (!error.isEmpty()) {
            if (!turnEndFile.isEmpty())
                browser_tools::signalTurnEnd(turnEndFile);
            callback({}, error);
            return;
        }
        const QString acpId = result.value(QStringLiteral("sessionId")).toString();
        if (acpId.isEmpty()) {
            if (!turnEndFile.isEmpty())
                browser_tools::signalTurnEnd(turnEndFile);
            callback({}, QStringLiteral("%1 ACP returned no session id.").arg(label_));
            return;
        }
        if (const QString left = acpSessionByFaifoCode_.value(faifocodeSessionId);
            !left.isEmpty()) {
            faifocodeByAcp_.remove(left);
            if (left != acpId)
                advertisesCompact_.remove(left);
        }
        acpSessionByFaifoCode_.insert(faifocodeSessionId, acpId);
        if (browserInjected)
            browserSessions_.insert(faifocodeSessionId, turnEndFile);
        else
            browserSessions_.remove(faifocodeSessionId);
        if (agentsInjected)
            agentSessions_.insert(faifocodeSessionId);
        else
            agentSessions_.remove(faifocodeSessionId);
        if (computerInjected)
            computerSessions_.insert(faifocodeSessionId);
        else
            computerSessions_.remove(faifocodeSessionId);
        faifocodeByAcp_.insert(acpId, faifocodeSessionId);
        // Its commands may have been published before the session was bound.
        emit compactSupportChanged(faifocodeSessionId);
        prepareSessionModel(
            acpId, model, result,
            [this, callback, acpId, faifocodeSessionId, turnEndFile,
             strictMode](const QJsonObject&, const QString& error) {
                if (cancelledPreparations_.contains(faifocodeSessionId)) {
                    browserSessions_.remove(faifocodeSessionId);
                    if (!turnEndFile.isEmpty())
                        browser_tools::signalTurnEnd(turnEndFile);
                    callback({}, QStringLiteral("Turn preparation was stopped."));
                    return;
                }
                if (!error.isEmpty()) {
                    // Model setup can fail before a TurnState exists to finish. End
                    // any browser work attached during session/new/load as well.
                    // failPending also signals registered sessions after callbacks;
                    // remove this one first so timeout/shutdown cannot signal it twice.
                    browserSessions_.remove(faifocodeSessionId);
                    if (!turnEndFile.isEmpty() && !browser_tools::signalTurnEnd(turnEndFile))
                        qWarning(
                            "Unable to signal the browser server after ACP model setup failed");
                    callback({}, error);
                    return;
                }
                const QString mode =
                    sessionPermissionMode(permissionBySession_.value(faifocodeSessionId));
                if (mode.isEmpty()) {
                    callback(QJsonObject{{QStringLiteral("sessionId"), acpId}}, {});
                    return;
                }
                sendCall(QStringLiteral("session/set_mode"),
                         {{QStringLiteral("sessionId"), acpId}, {QStringLiteral("modeId"), mode}},
                         [this, callback, acpId, faifocodeSessionId, turnEndFile,
                          strictMode](const QJsonObject&, const QString& error) {
                             if (strictMode && !error.isEmpty()) {
                                 browserSessions_.remove(faifocodeSessionId);
                                 if (!turnEndFile.isEmpty())
                                     browser_tools::signalTurnEnd(turnEndFile);
                                 callback({}, "The provider did not apply the current permission.");
                                 return;
                             }
                             callback(QJsonObject{{QStringLiteral("sessionId"), acpId}}, {});
                         });
            });
    };

    const auto bindNew = [this, faifocodeSessionId, bind](const QJsonObject& result,
                                                          const QString& error) {
        if (error.isEmpty())
            guidanceOwner_->sentHostGuidance_.remove(
                {faifocodeSessionId, result.value(QStringLiteral("sessionId")).toString()});
        bind(result, error);
    };
    const auto newSession = [this, cwd, servers, bindNew] {
        const QJsonObject params{{QStringLiteral("cwd"), cwd},
                                 {QStringLiteral("mcpServers"), servers}};
        sendCall(QStringLiteral("session/new"), params,
                 [this, params, bindNew](const QJsonObject& result, const QString& error) {
                     const auto again = [this, params, bindNew, error](const bool retry) {
                         if (retry)
                             sendCall(QStringLiteral("session/new"), params, bindNew);
                         else
                             bindNew({}, error);
                     };
                     if (error.isEmpty() || !recoverSession(again))
                         bindNew(result, error);
                 });
    };
    // A turn without `resume` starts a fresh context (a handoff, a team's context reset, a move
    // to another worktree): the ACP session this process still holds for the conversation is
    // the one it left, so it is never loaded again here.
    const QString existing = resume;
    if (requireSessionLoad_ && !supports(compat::capability::threadResume)) {
        bind({}, "mutation_refresh_unavailable: ACP cannot load the previous session history.");
        return;
    }
    // An agent without loadSession starts a new ACP session; the journal keeps the transcript.
    if (!existing.isEmpty() && supports(compat::capability::threadResume)) {
        const QJsonObject params{{QStringLiteral("sessionId"), existing},
                                 {QStringLiteral("cwd"), cwd},
                                 {QStringLiteral("mcpServers"), servers}};
        const auto loaded = [this, faifocodeSessionId, existing, bind,
                             newSession](QJsonObject result, const QString& error) {
            if (cancelledPreparations_.contains(faifocodeSessionId)) {
                bind({}, {});
                return;
            }
            if (error.isEmpty()) {
                // ACP load succeeds with an empty object; the requested ID survives.
                result.insert(QStringLiteral("sessionId"), existing);
                bind(result, {});
                return;
            }
            if (requireSessionLoad_) {
                bind({}, "mutation_refresh_unavailable: ACP history load failed: " + error);
                return;
            }
            newSession();
        };
        sendCall(QStringLiteral("session/load"), params,
                 [this, params, loaded](const QJsonObject& result, const QString& error) {
                     const auto again = [this, params, loaded, error](const bool retry) {
                         if (retry)
                             sendCall(QStringLiteral("session/load"), params, loaded);
                         else
                             loaded({}, error);
                     };
                     if (error.isEmpty() || !recoverSession(again))
                         loaded(result, error);
                 });
        return;
    }
    newSession();
}

void AcpAdapter::applyConfigOptions(const QString& acpSessionId,
                                    QList<QPair<QString, QString>> options,
                                    std::function<void()> done) {
    if (options.isEmpty()) {
        done();
        return;
    }
    const QPair<QString, QString> next = options.takeFirst();
    sendCall(
        QStringLiteral("session/set_config_option"),
        {{QStringLiteral("sessionId"), acpSessionId},
         {QStringLiteral("configId"), next.first},
         {QStringLiteral("value"), next.second}},
        [this, acpSessionId, options, done = std::move(done)](const QJsonObject&, const QString&) {
            applyConfigOptions(acpSessionId, options, done);
        });
}

void AcpAdapter::handlePermissionRequest(const QJsonValue& requestId, const QJsonObject& params) {
    if (strictPermissionRequests()) {
        handleStrictPermission(requestId, params);
        return;
    }
    const QString acpId = params.value(QStringLiteral("sessionId")).toString();
    const QString sessionId = faifocodeByAcp_.value(acpId);
    if (sessionId.isEmpty()) {
        respond(requestId, {{QStringLiteral("allow"), false}});
        return;
    }
    permissionOptionsByRequest_.insert(requestKey(requestId), params.value("options").toArray());
    if (permissionBySession_.value(sessionId) == QStringLiteral("danger-full-access")) {
        respond(requestId, {{QStringLiteral("allow"), true}});
        return;
    }
    const QJsonObject toolCall = params.value(QStringLiteral("toolCall")).toObject();
    QJsonObject input = toolCall.value(QStringLiteral("rawInput")).toObject();
    if (autoApprovePermission(sessionId, toolCall)) {
        respond(requestId, {{QStringLiteral("allow"), true}});
        return;
    }
    if (input.isEmpty())
        input = toolCall;
    emit requestReceived(
        requestId, QStringLiteral("permission.request"),
        {{QStringLiteral("sessionId"), sessionId},
         {QStringLiteral("tool"), toolCall.value(QStringLiteral("title"))
                                      .toString(toolCall.value(QStringLiteral("kind")).toString())},
         {QStringLiteral("input"), input}});
}

} // namespace faifocode::daemon
