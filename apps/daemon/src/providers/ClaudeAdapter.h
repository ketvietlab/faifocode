#pragma once

#include "providers/ClaudePair.h"
#include "providers/ProviderAdapter.h"
#include "providers/ProviderExecutable.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>

#include <functional>

class QProcess;
class QTimer;

namespace faifocode::daemon {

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
    // Why a downloaded Claude could not run on this machine: the package brings no Node and
    // the one found is missing or too old. Empty when it can.
    [[nodiscard]] static QString downloadRequirement();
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
    // Where the SDK and Claude Code come from when downloads are on; not owned.
    void setDownloads(downloads::ToolManager* manager) { pair_.setDownloads(manager); }
    // What runs: the bundled or the downloaded pair, or why there is none.
    [[nodiscard]] compat::Runtime runtime() const;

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
    [[nodiscard]] bool supportsManagedMutations() const override { return true; }
    void setCredentials(ClaudeCredentials* credentials) { credentials_ = credentials; }

    [[nodiscard]] static QString missingSidecarMessage();
    [[nodiscard]] static QJsonArray modelCatalog();
    [[nodiscard]] static QJsonArray permissionProfiles();
    [[nodiscard]] static QString permissionMode(const QString& profile);

  signals:
    // The sidecar's provider.authentication source, when a query starts (#170).
    void authenticationObserved(const QString& source);
    // A planned restart of an idle sidecar; not a failure. Reason: "sidecar_updated".
    void reloaded(const QString& reason);

  private:
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        Callback callback;
        DispatchGuard beforeDispatch;
    };

    void ensureStarted();
    void initialize();
    void sendCall(const QString& method, const QJsonObject& params, Callback callback,
                  DispatchGuard beforeDispatch = {});
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    void failPending(const QString& reason);
    void setReady(bool ready);
    void noteUnexpectedStop();
    // The sidecar a dev build updated (AgentUpdatePlan.h) when there is one, else the bundled.
    [[nodiscard]] static QString findExecutable();
    [[nodiscard]] static bool sidecarLooksRunnable(const QString& indexPath);
    [[nodiscard]] static QString findSidecarEntry();
    void configureProcess();
    void launch();

    ClaudeCredentials* credentials_{nullptr};
    ProviderExecutable executable_;
    ClaudePair pair_;
    // Raised by stop(), so a start still waiting for its copy does not go on.
    quint64 startGeneration_{0};
    // Turns waiting for the check of the copy's files, not yet in pending_.
    int checking_{0};
    QProcess* process_{nullptr};
    // What the process was started from, as configureProcess() set it.
    QString launchedSidecar_;
    // What every sidecar starts with; the pair's variables are added per launch.
    QProcessEnvironment environment_;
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
