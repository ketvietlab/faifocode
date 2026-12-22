#pragma once

#include "storage/BackgroundTaskLedger.h"

#include <QHash>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

namespace faifocode::daemon {
namespace executor {
class NativeJobClient;
}
namespace runner::entry {
class RemoteJobPort;
}

// Owns execution independently of provider transport. SessionHost validates the
// caller/workspace and uses its existing ApprovalBroker before granting permission.
class ManagedTaskRuntime final : public QObject {
  public:
    using Changed = std::function<void(const QJsonObject&)>;
    using Permission = std::function<void(const QJsonObject&, const QJsonObject&)>;
    using ChildStart = std::function<void(const QJsonObject&, const QJsonObject&)>;
    using ChildStop = std::function<void(const QJsonObject&)>;
    using Done = std::function<void(QJsonObject)>;
    ManagedTaskRuntime(BackgroundTaskLedger ledger, QString directory, QString executor,
                       QObject* parent = nullptr);
    ~ManagedTaskRuntime() override;
    void setCallbacks(Changed changed, Permission permission, ChildStart childStart,
                      ChildStop childStop);
    bool initialize(QString* error);
    // How long the daemon keeps verifying and signalling a job's processes before it ends the
    // job without confirmation.
    void setCleanupWindow(qint64 milliseconds) { cleanupWindowMs_ = milliseconds; }
    struct GitHubMonitor {
        std::function<QJsonObject(const QJsonObject&, const std::atomic_bool*)> read;
        std::function<void(const QString&, const QJsonObject&, std::function<void()>)> watch;
        std::function<void(const QString&)> unwatch;
    };
    void setGitHubMonitor(GitHubMonitor monitor);
    // How long a GitHub job waits between reads when no event wakes it. A workflow run is one
    // request a read and has no event stream, so it is read more often than a pull request.
    [[nodiscard]] static qint64 gitHubPollingMs(const QJsonObject& execution);
    void setRemoteJobs(runner::entry::RemoteJobPort* port);
    // Why an approved job may no longer launch, asked when it leaves the queue, here or for a
    // runner; empty when it may.
    using LaunchCheck = std::function<QString(const QJsonObject& task)>;
    void setLaunchCheck(LaunchCheck check) { launchCheck_ = std::move(check); }
    // What else decides about a job that got its turn on this machine, when that takes time: the
    // job keeps its slot meanwhile. Ask gives the slot back and asks for its permission again;
    // Refuse ends it as denied. The gate returns false for a job it has no say in.
    enum class Launch { Start, Ask, Refuse };
    using LaunchAnswer = std::function<void(Launch)>;
    using LaunchGate = std::function<bool(const QJsonObject& task, LaunchAnswer answer)>;
    void setLaunchGate(LaunchGate gate) { launchGate_ = std::move(gate); }
    void start(const BackgroundTaskIntent& intent, const QJsonObject& execution, Done done);
    QJsonObject stop(const QString& taskId, const BackgroundTaskOwner& owner,
                     bool localAdministration = false);
    void permissionResolved(const QString& taskId, bool granted);
    void cancelOwner(const BackgroundTaskOwner& owner, const QString& reason);
    [[nodiscard]] QJsonObject output(const QString& taskId, const BackgroundTaskOwner& owner,
                                     const QString& cursor = {}, bool localAdministration = false,
                                     bool tail = false) const;
    // Managed children report only after inference, approvals and descendants settle.
    void childChanged(const QString& taskId, const BackgroundTaskChange& change);
    QJsonObject reserveChild(const QString& taskId);
    QJsonObject parkChild(const QString& taskId);
    QJsonObject resumeChild(const QString& taskId);
    bool appendChildOutput(const QString& taskId, qint64 turn, const QByteArray& bytes);
    // Whether the task is still followed here, and whether anything is.
    [[nodiscard]] bool isLive(const QString& taskId) const { return live_.contains(taskId); }
    [[nodiscard]] bool isPumping() const { return timer_.isActive(); }

    friend struct ManagedTaskRuntimeTestAccess; // Lets a test feed an executor receipt.

  private:
    QJsonObject accept(const BackgroundTaskIntent& intent, const QJsonObject& execution);
    struct GitHubWatch {
        std::shared_ptr<std::atomic_bool> cancelled{std::make_shared<std::atomic_bool>(false)};
        qint64 nextRead{};
        qint64 lastRead{};
        int failures{};
        bool reading{};
        bool woken{};
        std::optional<BackgroundTaskChange> terminalResult;
    };
    struct LiveTask {
        QJsonObject record;
        QJsonObject execution;
        QPointer<executor::NativeJobClient> executor;
        QJsonObject pendingExecutorEvent;
        QString persistenceError;
        // When the daemon began settling an executor result whose cleanup is unverified.
        qint64 settlingSince{0};
        // The ledger holds this job's queued notice; it is not asked again.
        bool queuedNoticed{false};
        std::optional<GitHubWatch> github;
    };
    bool apply(const QString& taskId, const BackgroundTaskChange& change);
    void pump();
    void startGitHub(const QString& taskId);
    void pumpGitHub(const QString& taskId, qint64 now);
    void githubRead(const QString& taskId, const QJsonObject& result);
    void finishGitHub(const QString& taskId, const BackgroundTaskChange& change);
    void finishStoppedGitHub(const QString& taskId, const QString& reason);
    void shutdownGitHub();
    void startProcess(const QString& taskId);
    void launchAnswered(const QString& taskId, Launch answer);
    void launchProcess(const QString& taskId);
    void failBeforeLaunch(const QString& taskId, const QString& reason);
    void observeProcess(const QString& taskId, const QJsonObject& event);
    void reconcileProcess(const QString& taskId);
    // The daemon owns cleanup: it ends the job at its target state even when it could not
    // verify that every process is gone. The gap stays in diagnostics and the daemon log.
    static QString realResultState(const QJsonObject& event);
    void endUnverified(const QString& taskId, const QString& issue, const QJsonObject& event = {});
    void stopTask(const QString& taskId, const QString& reason);
    void publish(const QString& taskId);
    void maintain();
    BackgroundTaskLedger ledger_;
    QString directory_;
    QString executor_;
    QThreadPool githubReaders_;
    GitHubMonitor githubMonitor_;
    QHash<QString, std::shared_ptr<LiveTask>> live_;
    QTimer timer_;
    QTimer maintenance_;
    Changed changed_;
    Permission permission_;
    ChildStart childStart_;
    ChildStop childStop_;
    LaunchCheck launchCheck_;
    LaunchGate launchGate_;
    bool pumping_{false};
    qint64 cleanupWindowMs_{30000};
    runner::entry::RemoteJobPort* remoteJobs_{nullptr};
};
} // namespace faifocode::daemon
