#pragma once

#include "providers/ProviderAdapter.h"
#include "providers/ProviderExecutable.h"
#include "providers/claude/ClaudePairGate.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcessEnvironment>

#include <functional>

class QProcess;
class QTimer;

namespace faifocode::daemon {

class ChildProcessJobs;
class ClaudeCredentials;

class ClaudeAdapter final : public ProviderAdapter {
    Q_OBJECT
    friend class ProviderStderrFloodTest;

  public:
    explicit ClaudeAdapter(const QString& executable = {}, QObject* parent = nullptr);
    ~ClaudeAdapter() override;

    [[nodiscard]] QString name() const override { return QStringLiteral("claude"); }
    [[nodiscard]] QString missingMessage() const override;
    [[nodiscard]] bool isAvailable() const override;
    // The bundled sidecar alone, which a dev build's agent updates copy.
    [[nodiscard]] static QString findBundledExecutable();
    // FAIFOCODE_CLAUDE_NODE, else the Node bundled beside the application, else PATH's.
    [[nodiscard]] static QString findNode(const QString& applicationDirPath);
    // Looks the sidecar up again now, after an update replaced it.
    void rediscoverExecutable() override { executable_.rediscoverNow(); }
    // The sidecar the running process started from (its index.mjs, or its executable); empty
    // when none runs. A dev build's agent updates never remove that copy while it runs.
    [[nodiscard]] QString runningSidecar() const;
    // A planned stop of an idle sidecar that started from another copy than the one
    // executable() names now, so that the next call starts that one. False, and nothing
    // stopped, when none runs, it is current, or a call is outstanding.
    bool restartForUpdatedSidecar();
    [[nodiscard]] bool isReady() const override;
    [[nodiscard]] QString executable() const override;

    void call(const QString& method, const QJsonObject& params, Callback callback,
              DispatchGuard beforeDispatch = {}) override;
    // The bundled sidecar: its staged SDK versions and the policy baseline capabilities.
    void runtimeStatus(std::function<void(const compat::Runtime&)> callback) override;
    [[nodiscard]] bool supports(const QString& capability) const override;
    void configurationCatalog(Callback callback) override;
    void respond(const QJsonValue& requestId, const QJsonObject& result) override;
    void respondError(const QJsonValue& requestId, const QString& code,
                      const QString& message) override;
    void stop() override;
    void stopStartingTurn(const QString& sessionId) override;
    [[nodiscard]] bool supportsManagedMutations() const override { return true; }
    void setCredentials(ClaudeCredentials* credentials) { credentials_ = credentials; }
    // Whether no turn or background task needs the running sidecar, apart from the session that
    // is starting one, so that it can restart on a newer install.
    using ReloadGate = std::function<bool(const QString& startingSession)>;
    void setReloadGate(ReloadGate gate) { reloadAllowed_ = std::move(gate); }
    // Tests: the npm lookup of the gate.
    void setNpmLookup(std::function<bool()> lookup) { pairs_.setNpmLookup(std::move(lookup)); }
    // Tests: where a user's install is looked for and what it must match.
    void setPairSource(claude::PairList list, const QString& home, const QString& platform = {}) {
        pairs_.configure(std::move(list), home, platform);
    }

    [[nodiscard]] static QString missingSidecarMessage();
    [[nodiscard]] static QJsonArray modelCatalog();
    [[nodiscard]] static QJsonArray permissionProfiles();
    [[nodiscard]] static QString permissionMode(const QString& profile);

  signals:
    // The sidecar's provider.authentication source, when a query starts (#170).
    void authenticationObserved(const QString& source);
    // A planned restart of an idle sidecar; not a failure. Reason: "sidecar_updated".
    // startingSession: whose turn/start the new process is started for, when there is one.
    void reloaded(const QString& reason, const QString& startingSession = {});

  private:
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        Callback callback;
        DispatchGuard beforeDispatch;
    };

    // Sends what is queued, after a look at the user's install where that is needed.
    void dispatch();
    void dispatchChecked(const claude::Snapshot& snapshot);
    void sendQueued();
    // The sidecar is FaifoCode's own, without a Claude in the package: it runs a user's install.
    [[nodiscard]] bool usesUserInstall() const;
    [[nodiscard]] static bool packagesClaude(const QString& sidecarEntry);
    void ensureStarted();
    void initialize();
    void sendCall(const QString& method, const QJsonObject& params, Callback callback,
                  DispatchGuard beforeDispatch = {});
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    // The sidecar's requests about the Job Objects of the CLIs it started.
    void consumeCliRequest(const QString& method, const QJsonObject& message);
    void failPending(const QString& reason);
    void setReady(bool ready);
    void noteUnexpectedStop();
    // The sidecar a dev build updated (AgentUpdatePlan.h) when there is one, else the bundled.
    [[nodiscard]] static QString findExecutable();
    [[nodiscard]] static bool sidecarLooksRunnable(const QString& indexPath);
    void configureProcess();

    ClaudeCredentials* credentials_{nullptr};
    ProviderExecutable executable_;
    claude::PairGate pairs_{this};
    // The install the sidecar process was started with; invalid for the package's own.
    claude::Install install_;
    ReloadGate reloadAllowed_;
    bool checking_{false};
    // Raised by stop(), so that a look started before it changes nothing.
    quint64 generation_{0};
    QProcess* process_{nullptr};
    ChildProcessJobs* cliJobs_{nullptr};
    // What every sidecar starts with; a user's install is added per launch.
    QProcessEnvironment environment_;
    // What the process was started from, as configureProcess() set it.
    QString launchedSidecar_;
    QByteArray stdoutBuffer_;
    QByteArray stderrBuffer_;
    QHash<quint64, Callback> pending_;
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
};

} // namespace faifocode::daemon
