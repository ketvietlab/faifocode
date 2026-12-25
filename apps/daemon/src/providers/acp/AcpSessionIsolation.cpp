#include "platform/ProcessTree.h"
#include "providers/acp/AcpAdapter.h"

#include <QProcess>
#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {
bool AcpAdapter::routeIsolatedCall(const QString& method, const QJsonObject& params,
                                   Callback& callback, DispatchGuard& beforeDispatch) {
    if (isolatedWorker_)
        return false;
    const auto session = params.value("sessionId").toString();
    if (method == "turn/interrupt" && sessionWorkers_.contains(session)) {
        if (auto worker = sessionWorkers_.value(session))
            worker->call(method, params, std::move(callback), std::move(beforeDispatch));
        else
            callback({}, "The session transport has exited.");
        return true;
    }
    const auto epoch = params.value("managedTransportEpoch").toString();
    if (method != "turn/start" || epoch.isEmpty())
        return false;
    if (session.isEmpty()) {
        callback({}, "mutation_refresh_unavailable: Missing transport session.");
        return true;
    }
    if (auto old = sessionWorkers_.value(session)) {
        if (!old->turns_.isEmpty() || !old->startingSessions_.isEmpty()) {
            callback({}, "A turn is already running for this session.");
            return true;
        }
        if (!releaseSessionTransport(session)) {
            callback({}, "mutation_refresh_unavailable: Previous ACP process did not exit.");
            return true;
        }
    }
    auto* worker = createSessionWorker();
    if (!worker) {
        callback({}, "mutation_refresh_unavailable: This adapter cannot isolate its transport.");
        return true;
    }
    worker->setParent(this);
    worker->isolatedWorker_ = true;
    worker->guidanceOwner_ = this;
    worker->workerEpoch_ = epoch;
    worker->workerFolder_ = params.value("cwd").toString();
    worker->requireSessionLoad_ = !params.value("resume").toString().isEmpty();
    sessionWorkers_.insert(session, worker);
    worker->compactCommandWaitMs_ = compactCommandWaitMs_;
    connect(worker, &ProviderAdapter::canonicalEvent, this, &ProviderAdapter::canonicalEvent);
    connect(worker, &ProviderAdapter::compactSupportChanged, this,
            &ProviderAdapter::compactSupportChanged);
    connect(worker, &ProviderAdapter::requestReceived, this,
            [this, worker](const QJsonValue& id, const QString& method, const QJsonObject& params) {
                // ACP processes may reuse request IDs. A reply for a dead worker
                // must never answer an identically numbered request in its replacement.
                const auto route =
                    "isolated-acp:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
                isolatedRequests_.insert(route, {worker, id});
                emit requestReceived(route, method, params);
            });
    // Until this worker loads the session it offers nothing, and a failed load never binds it.
    emit compactSupportChanged(session);
    // A worker exit is local to its session; failPending publishes its canonical
    // failure. Forwarding stopped() would fence every session using this provider.
    worker->call(method, params, std::move(callback), std::move(beforeDispatch));
    return true;
}

void AcpAdapter::cancelUndispatchedTurn(const QString& session, const QString& epoch) {
    if (auto old = sessionWorkers_.value(session);
        old && !epoch.isEmpty() && old->workerEpoch_ == epoch && old->turns_.isEmpty()) {
        disconnect(old, nullptr, this, nullptr);
        old->workerEpoch_.clear();
        // Includes queued setup; it cannot emit into a replacement worker.
        (void)releaseSessionTransport(session);
        return;
    }
    if (startingSessions_.contains(session))
        cancelledPreparations_.insert(session);
    // There is no native setup to drain when the call is still on the initialize queue.
    queued_.removeIf([&](const QueuedCall& call) {
        return call.method == "turn/start" && call.beforeDispatch &&
               call.params.value("sessionId") == session;
    });
}

bool AcpAdapter::turnPreparationPending(const QString& session) const {
    const auto old = sessionWorkers_.value(session);
    return cancelledPreparations_.contains(session) ||
           (old && old->workerEpoch_.isEmpty() && old->process_->state() != QProcess::NotRunning);
}

bool AcpAdapter::releaseSessionTransport(const QString& session) {
    auto old = sessionWorkers_.value(session);
    if (!old) {
        sessionWorkers_.remove(session);
        return true;
    }
    if (!old->turns_.isEmpty() ||
        (!old->workerEpoch_.isEmpty() && !old->startingSessions_.isEmpty()))
        return false;
    // Never stop the shared catalog process or another conversation.
    disconnect(old, nullptr, this, nullptr);
    old->stop();
    if (old->process_->state() != QProcess::NotRunning) {
        emit compactSupportChanged(session);
        return false;
    }
    for (auto it = isolatedRequests_.begin(); it != isolatedRequests_.end();) {
        if (it->worker == old)
            it = isolatedRequests_.erase(it);
        else
            ++it;
    }
    sessionWorkers_.remove(session);
    delete old;
    // The disconnected worker could not say that its commands went with it.
    emit compactSupportChanged(session);
    return true;
}

QStringList
AcpAdapter::sessionsStandingIn(const std::function<bool(const QString&)>& within) const {
    QStringList found;
    for (auto it = sessionWorkers_.cbegin(); it != sessionWorkers_.cend(); ++it)
        if (it.value() && !it.value()->workerFolder_.isEmpty() && within(it.value()->workerFolder_))
            found.append(it.key());
    return found;
}

void AcpAdapter::closeIdleTransport(const QString& session,
                                    std::function<void(const QString&)> done) {
    const auto worker = sessionWorkers_.value(session);
    if (worker && (!worker->turns_.isEmpty() || !worker->startingSessions_.isEmpty() ||
                   !worker->queued_.isEmpty())) {
        done(QStringLiteral("is running or preparing a turn"));
        return;
    }
    if (!worker || worker->process_->state() == QProcess::NotRunning) {
        (void)releaseSessionTransport(session);
        done({});
        return;
    }
    worker->stopping_ = true;
    worker->restartTimer_->stop();
    endProcessInBackground(worker->process_, this, [this, session, worker, done = std::move(done)] {
        // A turn that started meanwhile already released this process.
        if (worker && sessionWorkers_.value(session) == worker) {
            if (worker->process_->state() != QProcess::NotRunning) {
                done(QStringLiteral("has a %1 process that did not end (PID %2)")
                         .arg(worker->label_)
                         .arg(worker->process_->processId()));
                return;
            }
            (void)releaseSessionTransport(session);
        }
        done({});
    });
}

bool AcpAdapter::respondIsolated(const QJsonValue& id, const QJsonObject& result,
                                 const QString& code, const QString& message) {
    const auto route = id.toString();
    if (!route.startsWith("isolated-acp:"))
        return false;
    const auto request = isolatedRequests_.take(route);
    if (request.worker) {
        if (code.isEmpty())
            request.worker->respond(request.originalId, result);
        else
            request.worker->respondError(request.originalId, code, message);
    }
    return true;
}

void AcpAdapter::stopSessionWorkers() {
    isolatedRequests_.clear();
    const auto workers = sessionWorkers_;
    for (auto worker : workers)
        if (worker)
            worker->stop();
}
} // namespace faifocode::daemon
