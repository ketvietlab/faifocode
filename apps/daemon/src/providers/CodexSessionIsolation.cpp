#include "agents/AgentToolLaunch.h"
#include "platform/ProcessTree.h"
#include "providers/CodexAdapter.h"

#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <memory>
#include <utility>

namespace faifocode::daemon {
namespace {
const QString timedOut = QStringLiteral("Timed out.");
}

bool CodexAdapter::routeIsolatedCall(const QString& method, const QJsonObject& params,
                                     Callback& callback, DispatchGuard& beforeDispatch,
                                     TurnDispatch& prepare) {
    if (isolatedWorker_)
        return false;
    const auto session = params.value("managedSessionId").toString();
    const auto epoch = params.value("managedTransportEpoch").toString();
    if ((method != "thread/start" && method != "thread/resume") || epoch.isEmpty()) {
        const auto owner = sessionByThread_.value(params.value("threadId").toString());
        if (owner.isEmpty())
            return false;
        if (auto worker = sessionWorkers_.value(owner).adapter)
            worker->dispatchCall(method, params, std::move(callback), std::move(beforeDispatch),
                                 std::move(prepare));
        else
            callback({}, "mutation_refresh_unavailable: The session app-server exited.");
        return true;
    }
    if (session.isEmpty()) {
        callback({}, "mutation_refresh_unavailable: Missing Codex transport session.");
        return true;
    }
    startIsolatedWorker(method, params, std::move(callback), std::move(beforeDispatch), 0);
    return true;
}

void CodexAdapter::startIsolatedWorker(const QString& method, const QJsonObject& params,
                                       Callback callback, DispatchGuard beforeDispatch, int round) {
    const auto session = params.value("managedSessionId").toString();
    const auto epoch = params.value("managedTransportEpoch").toString();
    if (const auto old = sessionWorkers_.value(session); old.adapter) {
        if (old.preparing || !old.adapter->activeTurns_.isEmpty()) {
            callback({}, "A Codex turn is already running for this session.");
            return;
        }
        if (!releaseSessionTransport(session)) {
            callback({}, "mutation_refresh_unavailable: Previous Codex process did not exit.");
            return;
        }
    }
    auto* worker = new CodexAdapter(executable(), this);
    worker->isolatedWorker_ = true;
    worker->setBrowserArgumentsProvider(browserArgumentsProvider_);
    const auto agentEnvironment =
        params.value("config").toObject().value("mcp_servers.faifocode_agents.env").toObject();
    const bool mutationExpected =
        !agentEnvironment.value(QLatin1String(agent_tools::mutationVariable)).toString().isEmpty();
    sessionWorkers_.insert(
        session, {worker, epoch, {}, {}, true, mutationExpected, params.value("cwd").toString()});
    connect(worker, &CodexAdapter::notificationReceived, this,
            [this, session, epoch](const QString& method, const QJsonObject& params) {
                auto current = sessionWorkers_.find(session);
                if (current == sessionWorkers_.end() || current->epoch != epoch)
                    return;
                if (method == "turn/started")
                    current->turnId = params.value("turn").toObject().value("id").toString();
                else if (method == "turn/completed")
                    current->turnId.clear();
                emit notificationReceived(method, params);
            });
    connect(worker, &CodexAdapter::notificationSkipped, this, &CodexAdapter::notificationSkipped);
    connect(worker, &ProviderAdapter::requestReceived, this,
            [this, worker](const QJsonValue& id, const QString& method, const QJsonObject& params) {
                const auto route =
                    "isolated-codex:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
                isolatedRequests_.insert(route, {worker, id});
                emit requestReceived(route, method, params);
            });
    connect(worker, &ProviderAdapter::stopped, this, [this, session, epoch](const QString& error) {
        const auto current = sessionWorkers_.value(session);
        if (current.epoch != epoch || current.preparing || current.threadId.isEmpty())
            return;
        emit notificationReceived("error", {{"threadId", current.threadId},
                                            {"turnId", current.turnId},
                                            {"willRetry", false},
                                            {"error", QJsonObject{{"message", error}}}});
        if (!current.turnId.isEmpty())
            emit notificationReceived(
                "turn/completed",
                {{"threadId", current.threadId},
                 {"turn", QJsonObject{{"id", current.turnId}, {"status", "failed"}}}});
    });
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    const auto settled = std::make_shared<bool>(false);
    Callback finish = [this, session, epoch, timer, settled, method, params, beforeDispatch, round,
                       callback = std::move(callback)](const QJsonObject& result,
                                                       const QString& error) {
        if (std::exchange(*settled, true))
            return;
        timer->stop();
        timer->deleteLater();
        auto current = sessionWorkers_.find(session);
        if (current == sessionWorkers_.end() || current->epoch != epoch)
            return;
        current->preparing = false;
        if (!error.isEmpty()) {
            const auto stage = current->stage;
            if (current->adapter) {
                disconnect(current->adapter, nullptr, this, nullptr);
                current->adapter->stop();
            }
            // Nothing reached the provider's turn yet, so a slow start (a busy machine, several
            // conversations starting at once) is tried once more on a fresh app-server.
            if (error == timedOut && round == 0) {
                qWarning("Codex setup for %s timed out while %s; starting it again.",
                         qUtf8Printable(session), qUtf8Printable(stage));
                QTimer::singleShot(0, this, [this, method, params, beforeDispatch, callback] {
                    startIsolatedWorker(method, params, callback, beforeDispatch, 1);
                });
                return;
            }
            const auto reason = error == timedOut ? "Timed out while " + stage + "." : error;
            callback({}, "mutation_refresh_unavailable: Codex context refresh failed: " + reason);
        } else {
            auto acknowledged = result;
            acknowledged.insert("managedTransportEpoch", epoch);
            callback(acknowledged, {});
        }
    };
    connect(timer, &QTimer::timeout, this, [finish] { finish({}, timedOut); });
    timer->start(originRefreshTimeoutMs_);
    auto setup = params;
    setup.remove("managedSessionId");
    setup.remove("managedTransportEpoch");
    setupIsolatedThread(session, epoch, method, setup, std::move(finish),
                        std::move(beforeDispatch));
}

void CodexAdapter::setupIsolatedThread(const QString& session, const QString& epoch,
                                       const QString& method, const QJsonObject& params,
                                       Callback done, DispatchGuard beforeDispatch, int attempt) {
    const auto worker = sessionWorkers_.value(session);
    if (worker.epoch != epoch || !worker.preparing || !worker.adapter)
        return;
    if (worker.adapter->stopping_) {
        done({}, "Codex app-server is shutting down.");
        return;
    }
    const auto expected =
        method == "thread/resume" ? params.value("threadId").toString() : QString{};
    sessionWorkers_[session].stage = method == "thread/resume"
                                         ? QStringLiteral("resuming the conversation")
                                         : QStringLiteral("starting the conversation");
    worker.adapter->call(
        method, params,
        [this, session, epoch, method, params, expected, done, beforeDispatch,
         attempt](const QJsonObject& result, const QString& error) {
            auto current = sessionWorkers_.find(session);
            if (current == sessionWorkers_.end() || current->epoch != epoch || !current->preparing)
                return;
            // A retiring provider can still be releasing the thread writer. Retry only the
            // same resume, before dispatching a turn, and within the existing setup deadline.
            const bool transient = error.contains("already has an active writer") ||
                                   error.contains("app-server is shutting down");
            if (!expected.isEmpty() && transient && current->adapter &&
                !current->adapter->stopping_ && attempt < 5) {
                QTimer::singleShot(
                    250 << attempt, this,
                    [this, session, epoch, method, params, done, beforeDispatch, attempt] {
                        setupIsolatedThread(session, epoch, method, params, done, beforeDispatch,
                                            attempt + 1);
                    });
                return;
            }
            if (!error.isEmpty()) {
                done({}, error);
                return;
            }
            const auto thread = result.value("thread").toObject().value("id").toString();
            if (thread.isEmpty() || (!expected.isEmpty() && thread != expected)) {
                done({}, "The provider did not restore the requested thread.");
                return;
            }
            current->threadId = thread;
            sessionByThread_.insert(thread, session);
            confirmIsolatedMcp(session, epoch, result, done);
        },
        beforeDispatch);
}

void CodexAdapter::confirmIsolatedMcp(const QString& session, const QString& epoch,
                                      const QJsonObject& setup, Callback done) {
    const auto current = sessionWorkers_.value(session);
    if (current.epoch != epoch || !current.preparing || !current.adapter)
        return;
    sessionWorkers_[session].stage = QStringLiteral("waiting for the agent tools");
    current.adapter->call(
        "mcpServerStatus/list", {{"threadId", current.threadId}, {"limit", 100}},
        [this, session, epoch, setup, done](const QJsonObject& status, const QString& error) {
            const auto current = sessionWorkers_.value(session);
            if (current.epoch != epoch || !current.preparing)
                return;
            if (!error.isEmpty()) {
                done({}, error);
                return;
            }
            for (const auto value : status.value("data").toArray()) {
                const auto server = value.toObject();
                if (server.value("name") != "faifocode_agents")
                    continue;
                if (!server.value("toolsError").toString().isEmpty()) {
                    done({}, "The agent MCP transport failed discovery.");
                    return;
                }
                const auto tools = server.value("tools").toObject();
                const bool readReady = tools.contains("agents_whoami") &&
                                       tools.contains("background_task_list") &&
                                       tools.contains("background_task_get") &&
                                       tools.contains("background_task_output");
                const bool mutationReady =
                    !current.mutationExpected || (tools.contains("background_task_start") &&
                                                  tools.contains("background_task_stop"));
                if (readReady && mutationReady) {
                    done(setup, {});
                    return;
                }
            }
            QTimer::singleShot(50, this, [this, session, epoch, setup, done] {
                confirmIsolatedMcp(session, epoch, setup, done);
            });
        });
}

bool CodexAdapter::releaseSessionTransport(const QString& session) {
    const auto old = sessionWorkers_.value(session);
    if (!old.adapter) {
        sessionWorkers_.remove(session);
        return true;
    }
    if (old.preparing || !old.adapter->activeTurns_.isEmpty())
        return false;
    disconnect(old.adapter, nullptr, this, nullptr);
    old.adapter->stop();
    if (old.adapter->process_->state() != QProcess::NotRunning)
        return false;
    sessionByThread_.remove(old.threadId);
    for (auto it = isolatedRequests_.begin(); it != isolatedRequests_.end();) {
        if (it->adapter == old.adapter)
            it = isolatedRequests_.erase(it);
        else
            ++it;
    }
    sessionWorkers_.remove(session);
    delete old.adapter;
    return true;
}

QStringList
CodexAdapter::sessionsStandingIn(const std::function<bool(const QString&)>& within) const {
    QStringList found;
    for (auto it = sessionWorkers_.cbegin(); it != sessionWorkers_.cend(); ++it)
        if (it->adapter && !it->folder.isEmpty() && within(it->folder))
            found.append(it.key());
    return found;
}

void CodexAdapter::closeIdleTransport(const QString& session,
                                      std::function<void(const QString&)> done) {
    constexpr int answerMs = 5000;
    const auto old = sessionWorkers_.value(session);
    const auto busy = [this, session, worker = old.adapter] {
        const auto current = sessionWorkers_.value(session);
        return current.adapter != worker || current.preparing ||
               (worker && !worker->activeTurns_.isEmpty());
    };
    const QString running = QStringLiteral("is running or preparing a turn");
    if (busy()) {
        done(running);
        return;
    }
    if (!old.adapter || old.adapter->process_->state() == QProcess::NotRunning) {
        (void)releaseSessionTransport(session);
        done({});
        return;
    }
    // A command the agent left in the background outlives its turn and ends with the app-server.
    // Codex names those itself; its MCP servers are not among them.
    auto answer = [this, session, busy, running, worker = old.adapter, done = std::move(done),
                   settled = std::make_shared<bool>(false)](const QJsonObject& result,
                                                            const QString& error) {
        if (std::exchange(*settled, true))
            return;
        if (!worker) { // A turn or a deletion released it while Codex answered.
            done({});
            return;
        }
        if (busy()) {
            done(running);
            return;
        }
        if (!error.isEmpty() || !result.value("data").isArray()) {
            done(QStringLiteral("may still run background commands: Codex could not list them (%1)")
                     .arg(error.isEmpty() ? QStringLiteral("unknown answer") : error));
            return;
        }
        const auto commands = result.value("data").toArray();
        if (!commands.isEmpty()) {
            QStringList pids;
            for (const auto value : commands)
                if (const auto pid = value.toObject().value("osPid").toInteger(); pid > 0)
                    pids.append(QStringLiteral("PID %1").arg(pid));
            QString text =
                commands.size() == 1
                    ? QStringLiteral("still runs 1 background command")
                    : QStringLiteral("still runs %1 background commands").arg(commands.size());
            if (!pids.isEmpty())
                text += QStringLiteral(" (%1)").arg(pids.join(QStringLiteral(", ")));
            done(text);
            return;
        }
        worker->stopping_ = true;
        worker->restartTimer_->stop();
        endProcessInBackground(worker->process_, this, [this, session, worker, done] {
            // A turn that started meanwhile already released this process.
            const auto current = sessionWorkers_.value(session);
            if (worker && current.adapter == worker) {
                if (worker->process_->state() != QProcess::NotRunning) {
                    done(QStringLiteral("has a Codex process that did not end (PID %1)")
                             .arg(worker->process_->processId()));
                    return;
                }
                (void)releaseSessionTransport(session);
            }
            done({});
        });
    };
    QTimer::singleShot(answerMs, this, [answer] { answer({}, timedOut); });
    old.adapter->call("thread/backgroundTerminals/list",
                      {{"threadId", old.threadId}, {"limit", 100}}, answer);
}

void CodexAdapter::cancelUndispatchedTurn(const QString& session, const QString& epoch) {
    auto old = sessionWorkers_.find(session);
    if (epoch.isEmpty() || old == sessionWorkers_.end() || old->epoch != epoch || !old->adapter ||
        !old->adapter->activeTurns_.isEmpty())
        return;
    // Fence setup callbacks before stopping the process: stop() can call them synchronously.
    old->epoch.clear();
    old->preparing = false;
    (void)releaseSessionTransport(session);
}

bool CodexAdapter::turnPreparationPending(const QString& session) const {
    const auto old = sessionWorkers_.value(session);
    return old.adapter && old.epoch.isEmpty() &&
           old.adapter->process_->state() != QProcess::NotRunning;
}

bool CodexAdapter::respondIsolated(const QJsonValue& id, const QJsonObject& result,
                                   const QString& code, const QString& message) {
    const auto route = id.toString();
    if (!route.startsWith("isolated-codex:"))
        return false;
    const auto request = isolatedRequests_.take(route);
    if (request.adapter) {
        if (code.isEmpty())
            request.adapter->respond(request.originalId, result);
        else
            request.adapter->respondError(request.originalId, code, message);
    }
    return true;
}
bool CodexAdapter::isolatedWorkersIdle() const {
    for (const auto& worker : sessionWorkers_)
        if (worker.preparing || (worker.adapter && !worker.adapter->isIdle()))
            return false;
    return true;
}
void CodexAdapter::stopSessionWorkers() {
    isolatedRequests_.clear();
    const auto workers = sessionWorkers_;
    for (const auto& worker : workers)
        if (worker.adapter)
            worker.adapter->stop();
}
} // namespace faifocode::daemon
