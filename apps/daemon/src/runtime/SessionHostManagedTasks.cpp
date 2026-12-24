#include "providers/ProviderAdapter.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QSet>

namespace faifocode::daemon {
void SessionHost::prepareManagedTaskOrigin(Session& session, const QJsonObject& options) {
    session.mutationOrigin.revoke();
    const auto* target = provider(session.stored.adapter);
    if (!session.verifiedCleanupChild && !agentSocket_.isEmpty() && !agentExecutable_.isEmpty())
        session.mutationOrigin.prepare(
            session.stored.id, session.stored.generation, session.stored.currentTurnSequence,
            options.value("execution_policy").toString(), options.value("review_guard").toBool(),
            target && target->supportsManagedMutations());
}

bool SessionHost::isManagedTaskEpoch(const Session& session, const QString& epoch) const {
    return epoch.isEmpty() || session.mutationOrigin.bootstrap().transportEpoch == epoch;
}

bool SessionHost::acknowledgeManagedTaskOrigin(Session& session, const QString& epoch,
                                               const QJsonObject& result) {
    if (epoch.isEmpty())
        return true;
    if (result.value("managedTransportEpoch") == epoch && session.mutationOrigin.activate(epoch)) {
        // Dedicated replacements do not emit a provider-wide stopped() signal: that would
        // fence other conversations. Their verified ACK is the scoped process boundary.
        if (session.providerIdentityEpoch != epoch) {
            session.completedTurnId.clear();
            session.failedTurnId.clear();
            session.completedItems.clear();
            session.completedItemOrder.clear();
            session.fileChanges.clear();
            session.providerIdentityEpoch = epoch;
        }
        return true;
    }
    failTurnStart(
        session,
        "mutation_refresh_unavailable: The provider did not acknowledge its origin epoch.");
    return false;
}

bool SessionHost::isManagedTaskCommand(const QString& type) {
    static const QSet<QString> types{"session.task.start", "session.task.continue",
                                     "session.task.list",  "session.task.get",
                                     "session.task.stop",  "session.task.output"};
    return types.contains(type);
}

void SessionHost::initializeManagedTasks() {
    managedTasks_ = new ManagedTaskBridge(this);
    QString error;
    if (!managedTasks_->initialize(&error))
        qWarning("Managed background tasks are unavailable: %s", qUtf8Printable(error));
}

// Null until the remote jobs exist and again before they end; a task with runs_on is refused
// without them.
void SessionHost::setRemoteJobs(runner::entry::RemoteJobPort* port) {
    if (managedTasks_)
        managedTasks_->setRemoteJobs(port);
}

void SessionHost::managedTaskCommand(const QJsonObject& request, const QString& clientId,
                                     CommandCallback done, bool agentCaller,
                                     std::optional<AgentMutationGrant> origin) {
    if (!managedTasks_) {
        done({{"ok", false},
              {"error_code", "registry_unavailable"},
              {"error_message", "Managed background tasks are unavailable."}});
        return;
    }
    managedTasks_->command(request, clientId, std::move(done), agentCaller, std::move(origin));
}

// Setups are started by a person in the local Desktop UI: agents and remote devices have no way
// to approve a repository's commands.
void SessionHost::setupCommand(const QJsonObject& request, CommandCallback done) {
    if (managedTasks_)
        managedTasks_->setupCommand(request, std::move(done));
    else
        done({{"ok", false},
              {"error_code", "registry_unavailable"},
              {"error_message", "Managed background tasks are unavailable."}});
}

bool SessionHost::managedTaskPermission(const QJsonValue& requestId, const QJsonObject& result) {
    return managedTasks_ && managedTasks_->permission(requestId, result);
}

void SessionHost::holdManagedTaskWake(const QString& id, qint64 generation, const QString& reason) {
    if (managedTasks_)
        managedTasks_->hold({id, generation, {}}, reason);
}

void SessionHost::resumeManagedTaskWake(const QString& id, qint64 generation) {
    if (managedTasks_)
        managedTasks_->resume({id, generation, {}});
}

QJsonObject SessionHost::managedTaskSnapshot(const QString& id, qint64 generation) const {
    return managedTasks_ ? managedTasks_->snapshot({id, generation, {}}) : QJsonObject{};
}
} // namespace faifocode::daemon
