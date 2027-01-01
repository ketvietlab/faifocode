#pragma once

#include "providers/ProviderAdapter.h"
#include "providers/ProviderExecutable.h"

#include "providers/ProviderLineReader.h"
#include "providers/compat/ProviderCapabilities.h"
#include "providers/compat/ProviderCompatibility.h"
#include "providers/compat/ProviderVersionProbe.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>
#include <QSet>

#include <functional>

class QProcess;
class QTimer;

namespace faifocode::browser_tools {
class CodexLaunchReloader;
}

namespace faifocode::daemon {

class CodexAdapter final : public ProviderAdapter {
    Q_OBJECT
    friend class ProviderStderrFloodTest;
    friend class CodexSessionIsolationTest;

  public:
    void cancelUndispatchedTurn(const QString& session, const QString& epoch) override;
    [[nodiscard]] bool turnPreparationPending(const QString& session) const override;
    explicit CodexAdapter(const QString& executable = {}, QObject* parent = nullptr);
    ~CodexAdapter() override;

    [[nodiscard]] QString name() const override { return QStringLiteral("codex"); }
    [[nodiscard]] QString missingMessage() const override;
    [[nodiscard]] bool isAvailable() const override;
    [[nodiscard]] bool isReady() const override;
    [[nodiscard]] QString executable() const override;
    void rediscoverExecutable() override { executable_.rediscoverNow(); }

    void call(const QString& method, const QJsonObject& params, Callback callback,
              DispatchGuard beforeDispatch = {}) override;
    // Applied only to the ordinary turn's provider copy, at the write boundary.
    using TurnDispatch = std::function<QString(const QJsonObject&, QJsonArray&, bool&)>;
    void startTurn(const QJsonObject& params, Callback callback, DispatchGuard beforeDispatch,
                   TurnDispatch prepare);
    // Version and support status of the Codex CLI (ADR 0015). Launches check it first and an
    // outdated CLI is not started.
    void runtimeStatus(std::function<void(const compat::Runtime&)> callback) override;
    // Whether the running CLI has `capability` (ADR 0015 §3). True until the version is known,
    // so a first call is still attempted; a "method not found" answer then removes it.
    [[nodiscard]] bool supports(const QString& capability) const override;
    // Adapter-owned translation from provider-specific model/list fields into
    // the provider-neutral configuration catalog consumed by SessionHost.
    void configurationCatalog(Callback callback) override;
    void respond(const QJsonValue& requestId, const QJsonObject& result) override;
    void respondError(const QJsonValue& requestId, const QString& code,
                      const QString& message) override;
    void stop() override;
    [[nodiscard]] bool supportsManagedMutations() const override { return true; }
    bool releaseSessionTransport(const QString& sessionId) override;
    [[nodiscard]] QStringList
    sessionsStandingIn(const std::function<bool(const QString&)>& within) const override;
    void closeIdleTransport(const QString& sessionId,
                            std::function<void(const QString&)> done) override;

    // Crash-restart backoff: 1 s doubling to 60 s, reset after a stable run.
    static constexpr int initialRestartDelayMs = 1000;
    static constexpr int maximumRestartDelayMs = 60 * 1000;
    static constexpr int stableRunMs = 60 * 1000;
    [[nodiscard]] int restartDelayMs() const;
    [[nodiscard]] bool restartScheduled() const;
    // Idle: no active turn (from turn/start until turn/completed or a final error), no in-flight
    // or queued call. A browser settings change restarts an
    // idle provider (sessions re-attach through thread/resume) and waits for a busy one.
    [[nodiscard]] bool isIdle() const;
    [[nodiscard]] bool ownsIsolatedThread(const QString& thread) const {
        return sessionByThread_.contains(thread);
    }
    [[nodiscard]] bool ownsIsolatedRequest(const QString& id) const {
        return isolatedRequests_.contains(id);
    }
    [[nodiscard]] browser_tools::CodexLaunchReloader* browserToolsReloader() const noexcept {
        return reloader_;
    }
    // Browser tool arguments the current Codex process was launched with (empty when browser
    // tools did not resolve). Only an injected `faifocode_browser` server is auto-approved.
    [[nodiscard]] const QStringList&
    launchedBrowserArguments(const QString& thread = {}) const noexcept {
        const auto worker = sessionWorkers_.constFind(sessionByThread_.value(thread));
        if (worker != sessionWorkers_.cend() && worker->adapter)
            return worker->adapter->launchedBrowserArguments();
        return launchedBrowserArguments_;
    }
    // Tests: replaces the user-settings lookup that yields the browser tool launch arguments.
    void setBrowserArgumentsProvider(std::function<QStringList()> provider);

  signals:
    void notificationReceived(const QString& method, const QJsonObject& params);
    // A notification too large to read was skipped; the process and its other threads go on.
    void notificationSkipped(const QString& method, const QString& threadId, qsizetype bytes);
    // A planned restart of an idle provider; not a failure. Reasons: "browser_settings", and
    // "executable_updated" when the CLI on disk changed since launch (its model catalog follows
    // the CLI version, so a long-running process would never list newer models).
    void reloaded(const QString& reason);

  private:
    bool routeIsolatedCall(const QString& method, const QJsonObject& params, Callback& callback,
                           DispatchGuard& beforeDispatch, TurnDispatch& prepare);
    bool respondIsolated(const QJsonValue& id, const QJsonObject& result, const QString& code = {},
                         const QString& message = {});
    bool isolatedWorkersIdle() const;
    void stopSessionWorkers();
    void startIsolatedWorker(const QString& method, const QJsonObject& params, Callback callback,
                             DispatchGuard beforeDispatch, int round);
    void setupIsolatedThread(const QString& session, const QString& epoch, const QString& method,
                             const QJsonObject& params, Callback done, DispatchGuard beforeDispatch,
                             int attempt = 0);
    void confirmIsolatedMcp(const QString& session, const QString& epoch, const QJsonObject& setup,
                            Callback done);
    struct SessionProcess {
        QPointer<CodexAdapter> adapter;
        QString epoch;
        QString threadId;
        QString turnId;
        bool preparing{true};
        bool mutationExpected{false};
        QString folder;
        QString stage{QStringLiteral("starting the Codex app-server")};
    };
    struct IsolatedRequest {
        QPointer<CodexAdapter> adapter;
        QJsonValue originalId;
    };
    QHash<QString, SessionProcess> sessionWorkers_;
    QHash<QString, QString> sessionByThread_;
    QHash<QString, IsolatedRequest> isolatedRequests_;
    bool isolatedWorker_{false};
    int originRefreshTimeoutMs_{15000};
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        Callback callback;
        DispatchGuard beforeDispatch;
        TurnDispatch prepare;
    };

    void ensureStarted();
    void initialize();
    void dispatchCall(const QString& method, const QJsonObject& params, Callback callback,
                      DispatchGuard beforeDispatch, TurnDispatch prepare);
    void sendCall(const QString& method, const QJsonObject& params, Callback callback,
                  DispatchGuard beforeDispatch = {}, TurnDispatch prepare = {});
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    void skipOversized(const OversizedProviderLine& line);
    void handleNotification(const QString& method, const QJsonObject& params);
    void failPending(const QString& reason);
    void setReady(bool ready);
    void noteUnexpectedStop();
    void trackTurn(const QString& method, const QJsonObject& params);
    void restartForBrowserSettings();
    bool restartForUpdatedExecutable();
    [[nodiscard]] QStringList browserArguments() const;
    [[nodiscard]] static QString findExecutable();

    ProviderExecutable executable_;
    QProcess* process_{nullptr};
    ProviderLineReader stdoutReader_;
    QByteArray stderrBuffer_;
    bool privateProcessOutput_{false};
    QHash<quint64, Callback> pending_;
    QHash<quint64, QString> pendingMethods_;
    compat::CapabilityNarrowing narrowing_;
    QList<QueuedCall> queued_;
    quint64 nextRequestId_{1};
    bool starting_{false};
    bool ready_{false};
    bool stopping_{false};
    bool malformedOutput_{false};
    QTimer* restartTimer_{nullptr};
    QDeadlineTimer restartNotBefore_;
    QElapsedTimer readySince_;
    int restartDelayMs_{0};
    QSet<QString> activeTurns_;
    browser_tools::CodexLaunchReloader* reloader_{nullptr};
    std::function<QStringList()> browserArgumentsProvider_;
    QStringList launchedBrowserArguments_;
    compat::ProviderVersionProbe* versionProbe_{nullptr};
    bool checkingVersion_{false};
    bool versionCleared_{false};
    compat::ProviderVersionProbe::Fingerprint launchedExecutable_;
};

} // namespace faifocode::daemon
