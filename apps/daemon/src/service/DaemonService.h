#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

class QLockFile;
class QTimer;

namespace faifocode::daemon::agent_updates {
class AgentUpdater;
}

namespace faifocode::daemon {

class ClaudeAdapter;
class CodexAdapter;
class CursorAdapter;
class CopilotAdapter;
class AntigravityAdapter;
class GrokAdapter;
class CloudControlClient;
class LocalIpcServer;
class StoreUpdateIdle;
class LocalJournal;
class JournalCheckpoint;
class ClaudeCredentials;
class SessionHost;
namespace runner::remote {
class RemoteJobsService;
}
namespace terminal {
class TerminalHost;
}

struct DaemonConfiguration final {
    QString statePath;
    QString tokenPath;
    QString socketName;
    QString codexExecutable;
    QString claudeExecutable;
    QString cursorExecutable;
    QString copilotExecutable;
    QString antigravityExecutable;
    QString grokExecutable;
};

class DaemonService final : public QObject {
    Q_OBJECT

  public:
    explicit DaemonService(DaemonConfiguration configuration, QObject* parent = nullptr);
    ~DaemonService() override;

    [[nodiscard]] bool start();
    [[nodiscard]] QString errorString() const;
    [[nodiscard]] static DaemonConfiguration defaultConfiguration();

    // Replaced task snapshots go in small passes that also run during turns: close together
    // while a sweep is under way, far apart once it has ended. Copying what a pass wrote back
    // into the file is left to checkpoint_, and no pass runs until that has ended. After a slow
    // pass or a slow copy comes the longer rest. An internal disk copies a pass in 33 ms at most;
    // over 250 ms, copying would keep a disk busy for more than a twentieth of a sweep.
    static constexpr int taskSnapshotSweepMs = 5'000;
    static constexpr int taskSnapshotRestMs = 60'000;
    static constexpr qint64 taskSnapshotSlowPassMs = 50;
    static constexpr qint64 taskSnapshotSlowCopyMs = 250;
    [[nodiscard]] static constexpr int taskSnapshotDelayMs(bool more, qint64 elapsedMs) {
        return more && elapsedMs <= taskSnapshotSlowPassMs ? taskSnapshotSweepMs
                                                           : taskSnapshotRestMs;
    }
    // Null until the engine has started.
    [[nodiscard]] JournalCheckpoint* checkpointForTest() const { return checkpoint_.get(); }

  private:
    // Free pages go back to the disk in batches while no turn runs (#128).
    static constexpr int reclaimIntervalMs = 60'000;
    static constexpr qint64 reclaimBatchPages = 4'096;

    [[nodiscard]] QByteArray loadOrCreateToken();
    void compactJournal();
    void reclaimJournalSpace();
    void pruneTaskSnapshots();

    DaemonConfiguration configuration_;
    QString error_;
    std::unique_ptr<QLockFile> journalLock_;
    std::unique_ptr<LocalJournal> journal_;
    // After journal_, whose log it copies back; destroyed before it.
    std::unique_ptr<JournalCheckpoint> checkpoint_;
    std::unique_ptr<CodexAdapter> adapter_;
    std::unique_ptr<ClaudeCredentials> claudeCredentials_;
    std::unique_ptr<ClaudeAdapter> claude_;
    std::unique_ptr<CursorAdapter> cursor_;
    std::unique_ptr<CopilotAdapter> copilot_;
    std::unique_ptr<AntigravityAdapter> antigravity_;
    std::unique_ptr<GrokAdapter> grok_;
    std::unique_ptr<SessionHost> host_;
    std::unique_ptr<CloudControlClient> cloud_;
    // Linux only; before ipc_, which sends its events.
    std::unique_ptr<terminal::TerminalHost> terminals_;
    std::unique_ptr<LocalIpcServer> ipc_;
    // Only in the Store package; after ipc_, which it holds and ends.
    std::unique_ptr<StoreUpdateIdle> storeUpdate_;
    // After cloud_, whose Relay socket and runner port it uses; destroyed before it.
    std::unique_ptr<runner::remote::RemoteJobsService> remoteJobs_;
    // Dev builds only; reads the adapters and host_, so destroyed before them.
    std::unique_ptr<agent_updates::AgentUpdater> agentUpdates_;
    QTimer* spaceTimer_{nullptr};
    QTimer* taskSnapshotTimer_{nullptr};
};

} // namespace faifocode::daemon
