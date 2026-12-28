#include "AgentSessionManager.h"
#include "AgentSessionState.h"
#include "CodexAppServer.h"
#include "ProviderRuntimeStatus.h"
#include <QJsonObject>
#include <QSettings>

namespace faifocode {
namespace {
void rememberLastConversationConfiguration(const QString& model, const QString& effort,
                                           const QString& permission, const QString& provider) {
    if (model.trimmed().isEmpty())
        return;
    QSettings().setValue(
        QStringLiteral("agent/lastConversationConfiguration"),
        QVariantMap{{QStringLiteral("model"), model.trimmed()},
                    {QStringLiteral("effort"), effort.trimmed()},
                    {QStringLiteral("permission"), permission.trimmed().isEmpty()
                                                       ? QStringLiteral("workspace-write")
                                                       : permission.trimmed()},
                    {QStringLiteral("provider"), provider.trimmed().toLower()}});
}

} // namespace

bool AgentSessionManager::settleDefaultProvider(const SessionPtr& session) {
    if (!session || session->providerChosen || !session->threadId.isEmpty() ||
        !session->messages.isEmpty())
        return false;
    QString current =
        session->options.value(QStringLiteral("provider")).toString().trimmed().toLower();
    if (current.isEmpty())
        current = QStringLiteral("codex");
    const QString provider =
        ProviderRuntimeStatus::readyProvider(providerStatus_->state(), current);
    if (provider == current)
        return false;
    // The remembered model and effort are the other provider's; this one starts on its default.
    session->options.insert(QStringLiteral("provider"), provider);
    session->model.clear();
    session->effort.clear();
    session->options.remove(QStringLiteral("model"));
    session->options.remove(QStringLiteral("effort"));
    return true;
}

void AgentSessionManager::setConversationConfiguration(const QString& worktreePath,
                                                       const QString& model, const QString& effort,
                                                       const QString& permission,
                                                       const QString& provider,
                                                       const QVariantMap& changes) {
    const SessionPtr session = ensureSession(worktreePath);
    if (!session) {
        return;
    }
    applyConfiguration(session, model, effort, permission, provider, changes, true,
                       [this, session](const QString& error) {
                           emit conversationConfigurationApplyFinished(session->path, session->id,
                                                                       error);
                       });
}

void AgentSessionManager::setConversationAgent(const QString& worktreePath,
                                               const QString& conversationId,
                                               const QString& provider, const QString& model,
                                               const QString& effort,
                                               std::function<void(const QString&)> done) {
    if (ensureSession(worktreePath)) {
        for (const SessionPtr& session : conversationsByPath_.value(normalizedPath(worktreePath))) {
            if (session->id != conversationId || session->deleting)
                continue;
            applyConfiguration(session, model, effort, {}, provider, {}, false, std::move(done));
            return;
        }
    }
    done(tr("The conversation no longer exists."));
}

void AgentSessionManager::applyConfiguration(const SessionPtr& session, const QString& model,
                                             const QString& effort, const QString& permission,
                                             const QString& provider, const QVariantMap& changes,
                                             const bool remember,
                                             std::function<void(const QString&)> finish) {
    const bool hasCompactWindow = changes.contains("compactWindow");
    const QJsonValue compactWindow = QJsonObject::fromVariantMap(changes).value("compactWindow");
    QString targetProvider = provider.trimmed().isEmpty()
                                 ? session->options.value("provider", "codex").toString()
                                 : provider.trimmed().toLower();
    if (hasCompactWindow) {
        if (!server_->hasCompactWindowSupport() || !server_->isReady()) {
            finish(tr("Reconnect to a desktop with compact-window support before applying."));
            return;
        }
        if (!compactWindow.isNull() &&
            (!compactWindow.isDouble() || compactWindow.toDouble() != compactWindow.toInteger() ||
             compactWindow.toInteger() < 100000 || compactWindow.toInteger() > 1000000)) {
            finish(tr("Enter a whole token count from 100,000 to 1,000,000."));
            return;
        }
        if (!compactWindow.isNull() && targetProvider != "codex" && targetProvider != "claude") {
            finish(tr("This provider does not support a custom compact window."));
            return;
        }
    }
    if (session->configurationApplying) {
        finish(tr("Wait for the active operation to finish before applying."));
        return;
    }
    if (!provider.trimmed().isEmpty())
        session->providerChosen = true;
    const QString normalizedPermission =
        permission.trimmed().isEmpty() ? session->permission : permission.trimmed();
    QString normalizedModel = model.trimmed();
    QString normalizedEffort = effort.trimmed();
    QString normalizedProvider = provider.trimmed().toLower();
    const QVariantMap member = teamMembers_.value(session->threadId).toMap();
    if (teamAgentSender_ && !member.isEmpty() && !session->threadId.isEmpty() &&
        server_->usesDaemon()) {
        const QVariantMap pending = member.value("pending_switch").toMap();
        const QString running = !session->daemonAdapter.isEmpty()
                                    ? session->daemonAdapter
                                    : session->options.value("provider", "codex").toString();
        const auto names = [&](const QString& agent, const QString& itsModel,
                               const QString& itsEffort) {
            return targetProvider == agent && normalizedModel == itsModel &&
                   normalizedEffort == itsEffort;
        };
        const bool compactChanged =
            hasCompactWindow &&
            compactWindow != QJsonObject::fromVariantMap(session->options).value("compactWindow") &&
            !(compactWindow.isNull() && !session->options.contains("compactWindow"));
        // These are the conversation's own settings, applied to what it runs on.
        const bool settingsChanged = normalizedPermission != session->permission || compactChanged;
        // The composer names the waiting agent, or still the running one while a turn runs:
        // only what differs from both, or going back with nothing else changed, is a choice.
        const bool chosen =
            pending.isEmpty()
                ? targetProvider != running
                : !names(pending.value("provider").toString(), pending.value("model").toString(),
                         pending.value("effort").toString()) &&
                      !(settingsChanged && names(running, session->model, session->effort));
        if (chosen) {
            // The running agent takes the compact window now, and keeps it across the switch.
            if (compactChanged && !compactWindow.isNull() && running != "codex" &&
                running != "claude") {
                finish(tr("Set the compact window after the conversation moves to the new agent."));
                return;
            }
            sendTeamAgent(session, member.value("team_id").toString(), targetProvider,
                          normalizedModel, normalizedEffort, normalizedPermission,
                          compactChanged ? changes : QVariantMap{}, remember, std::move(finish));
            return;
        }
        if (!pending.isEmpty()) {
            targetProvider = running;
            normalizedProvider.clear();
            normalizedModel = session->model;
            normalizedEffort = session->effort;
        }
    }
    if (session->model == normalizedModel && session->effort == normalizedEffort &&
        session->permission == normalizedPermission &&
        (normalizedProvider.isEmpty() ||
         session->options.value("provider").toString().trimmed().toLower() == normalizedProvider) &&
        (!hasCompactWindow ||
         compactWindow == QJsonObject::fromVariantMap(session->options).value("compactWindow") ||
         (compactWindow.isNull() && !session->options.contains("compactWindow")))) {
        finish({});
        return;
    }
    if (server_->usesDaemon() && !session->threadId.isEmpty() &&
        (session->daemonAdapter.isEmpty() || targetProvider == session->daemonAdapter) &&
        (normalizedProvider.isEmpty() ||
         normalizedProvider == session->options.value("provider").toString().trimmed().toLower())) {
        QJsonObject payload{
            {"desktop_selection", true},
            {"expected_revision",
             changes.value("expected_revision", session->configurationRevision).toLongLong()},
            {"model", normalizedModel},
            {"effort", normalizedEffort}};
        if (hasCompactWindow)
            payload.insert("compactWindow", compactWindow);
        session->configurationApplying = true;
        // A model change never writes permission. Only an explicit permission change does.
        if (normalizedPermission != session->permission) {
            payload.insert("execution_policy", normalizedPermission == "danger-full-access" ? "full"
                                               : normalizedPermission == "read-only" ? "read-only"
                                                                                     : "ask");
            payload.insert("risk_acknowledged", normalizedPermission == "danger-full-access");
        }
        serverExecutionWorktreeCommand(
            session->threadId, "session.configuration.apply", payload,
            [this, session, finish](const QJsonObject& result, const QString& error) {
                if (!error.isEmpty() || !result.value("ok").toBool()) {
                    const QString reason =
                        error.isEmpty() ? result.value("error_message").toString() : error;
                    emit errorOccurred(reason);
                    const auto message =
                        reason.isEmpty() ? tr("Settings were not applied. Refresh and try again.")
                                         : reason;
                    serverExecutionWorktreeCommand(
                        session->threadId, "session.configuration.read", {},
                        [this, session, message, finish](const QJsonObject& fresh,
                                                         const QString& readError) {
                            if (readError.isEmpty())
                                acceptDaemonConfiguration(session, fresh);
                            session->configurationApplying = false;
                            finish(message);
                        });
                    return;
                }
                acceptDaemonConfiguration(session, result);
                session->configurationApplying = false;
                finish({});
            });
        return;
    }
    if (hasCompactWindow)
        session->options.insert("compactWindow", compactWindow.toVariant());
    session->model = normalizedModel;
    session->effort = normalizedEffort;
    session->permission = normalizedPermission;
    session->options.insert(QStringLiteral("permission"), session->permission);
    if (!normalizedProvider.isEmpty())
        session->options.insert(QStringLiteral("provider"), normalizedProvider);
    if (session->model.isEmpty()) {
        session->options.remove(QStringLiteral("model"));
    } else {
        session->options.insert(QStringLiteral("model"), session->model);
    }
    if (session->effort.isEmpty()) {
        session->options.remove(QStringLiteral("effort"));
    } else {
        session->options.insert(QStringLiteral("effort"), session->effort);
    }
    persistWorkspace(session->path);
    if (remember)
        rememberLastConversationConfiguration(
            session->model, session->effort, session->permission,
            session->options.value("provider").toString().trimmed().toLower());
    notifyConversationsChanged(session->path);
    emitConfiguration(session);
    emitUsageSnapshot(session);
    finish({});
}

void AgentSessionManager::sendTeamAgent(const SessionPtr& session, const QString& teamId,
                                        const QString& provider, const QString& model,
                                        const QString& effort, const QString& permission,
                                        const QVariantMap& changes, const bool remember,
                                        std::function<void(const QString&)> finish) {
    session->configurationApplying = true;
    teamAgentSender_(teamId, session->threadId, provider, model, effort,
                     [this, session, provider, model, effort, permission, changes, remember,
                      finish = std::move(finish)](const QString& error) {
                         session->configurationApplying = false;
                         if (!error.isEmpty()) {
                             emit errorOccurred(error);
                             // The composer goes back to what the conversation runs on.
                             emitConfiguration(session);
                             finish(error);
                             return;
                         }
                         // The team keeps the choice until the member's next turn takes it; a copy
                         // kept here would outlive a later change of the whole team.
                         if (!session->daemonAdapter.isEmpty())
                             session->options.insert("provider", session->daemonAdapter);
                         if (remember)
                             rememberLastConversationConfiguration(model, effort, permission,
                                                                   provider);
                         if (permission == session->permission && changes.isEmpty()) {
                             finish({});
                             return;
                         }
                         applyConfiguration(session, session->model, session->effort, permission,
                                            {}, changes, false, finish);
                     });
}

} // namespace faifocode
