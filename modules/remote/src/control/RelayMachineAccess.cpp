#include "control/RelayAccess.h"
#include "control/RelayEventStream.h"
#include "control/RelayMachineBackend.h"
#include <QTimer>

// How the Relay backend stops: a link that goes Offline keeps its commands for the next
// connection, one whose account lost Relay access ends them (ADR 0119 "Entitlement").
namespace faifocode::remote {

QHash<QString, MachineBackend::Callback> RelayMachineBackend::stopLink() {
    ++generation_;
    if (stream_)
        stream_->flush();
    ++eventsRound_;
    pollingEvents_ = false;
    retry_->stop();
    capabilityRetry_->stop();
    events_->stop();
    delivering_.clear();
    recoveringPreparations_.clear();
    // A new connection reads unrecorded results back at the first retry step again.
    recordAttempts_.clear();
    return std::exchange(callbacks_, {});
}

void RelayMachineBackend::fence(const QString& reason) {
    const auto callbacks = stopLink();
    for (auto it = callbacks.cbegin(); it != callbacks.cend(); ++it) {
        const auto id = it.key();
        const auto callback = it.value();
        QString storage;
        if (outbox_.isPending(id) && unsent_.contains(id) && outbox_.withdraw(id, &storage)) {
            // It never left this device and now never will: a failure the UI can trust.
            unsent_.remove(id);
            callback({}, reason);
        } else if (outbox_.isPending(id)) {
            // The relay may hold it and run it later: not a failure.
            callback({{"status", "queued"}, {"command_id", id}}, {});
        } else {
            callback({}, reason);
        }
    }
    setState(ConnectionState::Offline, reason);
}

void RelayMachineBackend::endRelayAccess() {
    if (state_ == ConnectionState::Offline && reason_ == relayAccessHint() &&
        pendingCommands().isEmpty())
        return;
    endAccess({});
}

void RelayMachineBackend::endAccess(const QString& refused) {
    const auto hint = relayAccessHint();
    const auto unsent = std::exchange(unsent_, {});
    const auto callbacks = stopLink();
    recoveredPreparations_.clear();
    struct Ended {
        QString id;
        QString error;
        Callback callback;
    };
    QList<Ended> ended;
    for (const auto& id : pendingCommands()) {
        // Recorded as done, so access granted later never runs a request the user was told
        // about as failed: only the user sends it again.
        QString storage;
        if (!outbox_.complete(id, &storage)) {
            qWarning("Relay command outbox not updated: %s", qUtf8Printable(storage));
            ended_.insert(id);
        }
        const bool neverRan = id == refused || unsent.contains(id);
        ended.append({id,
                      neverRan ? hint
                               : tr("Relay access ended before the machine confirmed this "
                                    "request, so it may already have run. %1")
                                     .arg(hint),
                      callbacks.value(id)});
    }
    const QPointer<RelayMachineBackend> self(this);
    setState(ConnectionState::Offline, hint);
    for (const auto& command : std::as_const(ended)) {
        if (self)
            emit commandCompleted(command.id, {}, command.error);
        if (command.callback)
            command.callback({}, command.error);
    }
}

void RelayMachineBackend::forgetEnded(const QString& id) {
    QString storage;
    if (outbox_.complete(id, &storage))
        ended_.remove(id);
    else
        qWarning("Relay command outbox not updated: %s", qUtf8Printable(storage));
}

} // namespace faifocode::remote
