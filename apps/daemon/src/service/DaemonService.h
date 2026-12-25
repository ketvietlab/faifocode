#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

class QLockFile;
class QTimer;

namespace faifocode::daemon::downloads {
class ToolManager;
} // namespace faifocode::daemon::downloads

namespace faifocode::daemon::agent_updates {
class AgentUpdater;
}

namespace faifocode::daemon {

class ClaudeAdapter;
class CodexAdapter;
class CursorAdapter;
class CopilotAdapter;
class AntigravityAdapter;
class CloudControlClient;
class LocalIpcServer;
class StoreUpdateIdle;
class LocalJournal;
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
};

class DaemonService final : public QObject {
    Q_OBJECT

  public:
    explicit DaemonService(DaemonConfiguration configuration, QObject* parent = nullptr);
    ~DaemonService() override;

    [[nodiscard]] bool start();
    [[nodiscard]] QString errorString() const;
    [[nodiscard]] static DaemonConfiguration defaultConfiguration();

  private:
    // Free pages go back to the disk in batches while no turn runs (#128).
    static constexpr int reclaimIntervalMs = 60'000;
    static constexpr qint64 reclaimBatchPages = 4'096;

    [[nodiscard]] QByteArray loadOrCreateToken();
    void compactJournal();
    void reclaimJournalSpace();
    void followDownloadedClaude();

    DaemonConfiguration configuration_;
    QString error_;
    std::unique_ptr<QLockFile> journalLock_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<CodexAdapter> adapter_;
    std::unique_ptr<ClaudeCredentials> claudeCredentials_;
    std::unique_ptr<ClaudeAdapter> claude_;
    std::unique_ptr<CursorAdapter> cursor_;
    std::unique_ptr<CopilotAdapter> copilot_;
    std::unique_ptr<AntigravityAdapter> antigravity_;
    std::unique_ptr<SessionHost> host_;
    // Downloaded agent tools; claude_ and ipc_ use it, so it goes after ipc_ and claude_'s stop.
    std::unique_ptr<downloads::ToolManager> tools_;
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
};

} // namespace faifocode::daemon
