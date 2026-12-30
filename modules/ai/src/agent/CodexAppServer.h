#pragma once

#include "agent/CallbackGuard.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVariantList>

#include <functional>

class QProcess;

namespace faifocode::browser_tools {
class CodexLaunchReloader;
}

namespace faifocode {

namespace remote {
class DaemonClient;
}

// The Agent Workspace's provider connection, speaking Codex app-server JSON-RPC to the
// workspace. It has two transports:
// - daemon (default constructor): the application's only mode. Calls and journal events go
//   through remote::DaemonClient (CodexAppServerDaemonSessions.cpp,
//   CodexAppServerDaemonEvents.cpp). The default constructor owns a client for This Mac's
//   daemon; a machine window (ADR 0144) passes the client of the machine it shows, which it
//   neither owns nor replaces.
// - direct (executable constructor): a codex app-server child process over stdio
//   (CodexAppServerProcess.cpp). Only tests use it, with a fake executable.
class CodexAppServer final : public QObject {
    Q_OBJECT

  public:
    using ResponseCallback = std::function<void(const QJsonObject&, const QString&)>;

    explicit CodexAppServer(QObject* parent = nullptr);
    // Daemon mode over another machine's client (ADR 0144), shared with that machine's backend.
    explicit CodexAppServer(remote::DaemonClient* machineDaemon, QObject* parent = nullptr);
    // Direct mode, for tests: runs `executable` as a codex app-server.
    explicit CodexAppServer(const QString& executable, QObject* parent = nullptr);
    ~CodexAppServer() override;

    [[nodiscard]] bool isAvailable() const noexcept;
    [[nodiscard]] bool isReady() const noexcept;
    [[nodiscard]] QString executable() const;
    [[nodiscard]] bool usesDaemon() const noexcept { return daemonMode_; }
    // The daemon connection, shared with the machine's backend; null in direct mode.
    [[nodiscard]] remote::DaemonClient* daemonClient() const noexcept;
    [[nodiscard]] QVariantMap backgroundTaskAccess() const;
    [[nodiscard]] bool hasCompactWindowSupport() const noexcept;
    [[nodiscard]] bool hasArchiveSupport() const noexcept;
    [[nodiscard]] bool isRestoring() const noexcept { return restoring_; }
    [[nodiscard]] bool hasDaemonTranscriptWindow() const noexcept {
        return daemonHasTranscriptWindow_;
    }
    // Forward (after_cursor) window paging and the daemon's turn_limit ceiling.
    [[nodiscard]] bool hasDaemonTranscriptAfterCursor() const noexcept {
        return daemonHasTranscriptWindow_ && daemonHasTranscriptAfterCursor_;
    }
    [[nodiscard]] int daemonTranscriptWindowMaxTurns() const noexcept {
        return daemonTranscriptWindowMaxTurns_;
    }
    [[nodiscard]] bool hasDaemonActivityGroups() const noexcept;
    void readDaemonActivityGroup(const QString& sessionId, const QJsonObject& params,
                                 ResponseCallback callback);
    void answerDaemonDecision(const QString& sessionId, qint64 generation,
                              const QJsonObject& identity, ResponseCallback callback);
    // A catch-up head read can refresh the fence without releasing its live buffer.
    void readDaemonTranscriptWindow(const QString& sessionId, const QJsonObject& params,
                                    ResponseCallback callback, bool preserveLiveBuffer = false);
    // Keep live events behind a fence until all missing forward pages are installed.
    QJsonObject beginDaemonTranscriptCatchup(const QString& sessionId);
    void finishDaemonTranscriptCatchup(const QString& sessionId, const QJsonObject& page,
                                       ResponseCallback callback);
    void cancelDaemonTranscriptCatchup(const QString& sessionId);

    void call(const QString& method, const QJsonObject& params, ResponseCallback callback);
    void notify(const QString& method, const QJsonObject& params = {});
    void respondToUserInput(const QJsonValue& requestId, const QJsonObject& answers,
                            const QJsonArray& questions = {});
    void rejectUserInput(const QJsonValue& requestId, const QString& code, const QString& message);
    void prioritizeDaemonRestore(const QString& worktreePath, const QString& sessionId = {});
    // Persists the sidebar read marker for a daemon session (session.mark_seen).
    void executionWorktreeCommand(const QString& sessionId, const QString& type,
                                  const QJsonObject& payload, ResponseCallback callback);
    [[nodiscard]] qint64 daemonSessionCursor(const QString& sessionId, qint64 generation) const;
    [[nodiscard]] bool hasDaemonSession(const QString& sessionId) const {
        return daemonSessions_.contains(sessionId);
    }
    [[nodiscard]] qint64 daemonSessionGeneration(const QString& sessionId) const {
        return daemonSessions_.value(sessionId).generation;
    }
    // A conversation that never started on the daemon and that nothing will continue.
    void forgetDaemonSession(const QString& sessionId);
    void markDaemonSessionSeen(const QString& sessionId, qint64 cursor, ResponseCallback callback);
    void setDaemonSessionArchived(const QString& sessionId, bool archived,
                                  ResponseCallback callback);
    // #125: clears "Waiting for you" (`session.mark_done`).
    void markDaemonSessionDone(const QString& sessionId, ResponseCallback callback);
    [[nodiscard]] bool isDaemonSessionRestoring(const QString& sessionId) const;
    // Whether the session's installed transcript window still receives its live events:
    // nothing invalidated it and no window read or catch-up is replacing it.
    [[nodiscard]] bool isDaemonTranscriptWindowCurrent(const QString& sessionId) const;
    void stop();
    // Direct (non-daemon) mode: no active turn, no in-flight or queued call.
    [[nodiscard]] bool isIdle() const;
    [[nodiscard]] browser_tools::CodexLaunchReloader* browserToolsReloader() const noexcept {
        return reloader_;
    }
    // Direct mode: browser tool arguments the current Codex process was launched with. Only an
    // injected `faifocode_browser` server is auto-approved.
    [[nodiscard]] const QStringList& launchedBrowserArguments() const noexcept {
        return launchedBrowserArguments_;
    }
    // Tests: replaces the user-settings lookup that yields the browser tool launch arguments.
    void setBrowserArgumentsProvider(std::function<QStringList()> provider);
    static QVariantList permissionProfiles();
    static QVariantList permissionProfilesFor(const QString& provider);
    static QJsonObject permissionParams(const QString& profile, bool turn);
    // The options session.start_turn and session.prepare carry, in the daemon's names.
    static QJsonObject daemonTurnOptions(const QString& model, const QString& effort,
                                         const QString& sandboxType, const QString& provider);

  signals:
    void readyChanged(bool ready);
    void notificationReceived(const QString& method, const QJsonObject& params);
    void userInputRequested(const QJsonValue& requestId, const QJsonObject& params);
    void serverStopped(const QString& reason);
    // Direct mode: an idle process was restarted to apply settings (reason "browser_settings").
    void serverReloaded(const QString& reason);
    void daemonSessionDiscovered(const QJsonObject& session);
    void executionContextChanged(const QString& sessionId, const QString& branch,
                                 const QString& executionPath, qint64 revision);
    // The conversation moved at `revision`, and FaifoEngine is now asked where to.
    void executionContextMoved(const QString& sessionId, qint64 revision);
    // The conversation moved at `revision` and FaifoEngine could not say where to.
    void executionContextUnavailable(const QString& sessionId, qint64 revision,
                                     const QString& errorCode);
    void daemonSessionDeleted(const QString& sessionId, qint64 generation);
    void daemonSessionRestoreStarted(const QString& sessionId);
    void daemonSessionRestoreFinished(const QString& sessionId);
    void daemonTranscriptInvalidated(const QString& sessionId);
    // A replay (session.attach) failed. eventsPruned means the daemon reported cursor_expired:
    // the local transcript has a gap and must be reloaded rather than treated as restored.
    void daemonReplayFailed(const QString& sessionId, const QString& error, bool eventsPruned);
    void restoreStateChanged(bool restoring);

  private:
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        ResponseCallback callback;
    };

    void ensureStarted();
    void initialize();
    void sendCall(const QString& method, const QJsonObject& params, ResponseCallback callback);
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    void handleServerRequest(const QJsonObject& request);
    void failPending(const QString& reason);
    void callDaemonBackgroundTask(const QString& method, const QJsonObject& params,
                                  ResponseCallback callback);
    void setReady(bool ready);
    void setupProcessTransport();
    void setupDaemonTransport(remote::DaemonClient* machineDaemon = nullptr);
    void daemonCall(const QString& method, const QJsonObject& params, ResponseCallback callback);
    // DaemonClient::call for this server. The client outlives it in a machine window and still
    // answers or fails what is open, so every call to the daemon goes through here.
    void requestDaemon(const QString& type, const QJsonObject& payload, const QString& sessionId,
                       qint64 generation, ResponseCallback callback, const QString& messageId = {});
    void refreshDaemonSessions();
    void readDaemonSessionCatalogPage(quint64 epoch, ResponseCallback callback);
    void applyDaemonTombstones(const QJsonArray& tombstones);
    void queueDaemonDiscovery(const QJsonObject& envelope);
    void discoverDaemonSessions();
    void reorderDaemonRestoreQueue();
    void restoreNextDaemonSession();
    void attachDaemonSession(const QString& sessionId);
    void consumeDaemonEvent(const QJsonObject& envelope);
    void dispatchDaemonEvent(const QJsonObject& envelope);
    void resolveDaemonLargeEvents(const QString& sessionId, qint64 generation, quint64 epoch,
                                  const QJsonObject& page, ResponseCallback callback);
    void finishDaemonTranscriptWindow(const QString& sessionId, qint64 generation, quint64 epoch,
                                      bool initial, const QJsonObject& result, const QString& error,
                                      ResponseCallback callback);
    void finishDaemonReplay(const QString& sessionId);
    void dispatchDaemonApproval(const QString& sessionId, const QJsonObject& data);
    void setRestoring(bool restoring);
    void restartForBrowserSettings();
    [[nodiscard]] QStringList browserArguments() const;
    [[nodiscard]] static QString findCodexExecutable();

    QString executable_;
    QProcess* process_{nullptr};
    browser_tools::CodexLaunchReloader* reloader_{nullptr};
    std::function<QStringList()> browserArgumentsProvider_;
    QStringList launchedBrowserArguments_;
    QSet<QString> activeTurns_;
    QByteArray stdoutBuffer_;
    QByteArray stderrBuffer_;
    QHash<quint64, ResponseCallback> pending_;
    QList<QueuedCall> queued_;
    quint64 nextRequestId_{1};
    bool starting_{false};
    bool ready_{false};
    bool stopping_{false};
    bool restoring_{false};
    bool daemonSessionListInFlight_{false};
    quint64 daemonSessionListEpoch_{0};
    bool daemonDiscoveryInFlight_{false};
    bool daemonDiscoveryScheduled_{false};
    quint64 daemonDiscoveryEpoch_{0};
    QHash<QString, QPair<qint64, qint64>> daemonDiscoveryCursors_;
    // Codex's thread/compact/start as FaifoEngine's session.compact, for every provider.
    // With `handover`, session.handover: the same request for the other way out of a context.
    void daemonCompact(const QJsonObject& params, ResponseCallback callback, bool handover);
    bool daemonHasByteBoundedReplay_{false};
    bool daemonHasTranscriptWindow_{false};
    bool daemonHasTranscriptAfterCursor_{false};
    int daemonTranscriptWindowMaxTurns_{3};
    bool daemonHasLargeEvents_{false};
    // Owned (This Mac) or shared (a machine window); cleared if a shared client goes away.
    QPointer<remote::DaemonClient> daemon_;
    CallbackGuard daemonCalls_;
    // Set for good by setupDaemonTransport(): a shared client that went away leaves the server
    // in daemon mode with no daemon, so its calls fail instead of starting a provider process.
    bool daemonMode_{false};
    struct DaemonSession final {
        QString cwd;
        qint64 contextRevision{1};
        qint64 generation{1};
        qint64 cursor{0};
        qint64 replayCursor{0};
        qint64 windowCursor{0};
        qint64 deferredCursor{0};
        QJsonObject options;
        QMap<qint64, QJsonObject> deferredEvents;
        bool replaying{false};
        bool replayRequestInFlight{false};
        bool windowReady{false};
        bool windowOverflow{false};
        qsizetype deferredBytes{0};
        quint64 windowEpoch{0};
        bool approvalSyncInFlight{false};
        QSet<QString> settledApprovals;
        QString turnId;
        // The running turn's journal start and context, for its end line.
        qint64 turnSequence{-1};
        QDateTime turnStartedAt;
        qint64 turnContextTokens{-1};
        // ADR 0106: the running turn's latest work report, shown with its end.
        QJsonObject turnReport;
        bool turnStartInFlight{false};
        bool interruptRequested{false};
    };
    QHash<QString, DaemonSession> daemonSessions_;
    QSet<QString> restoringDaemonSessions_;
    QStringList daemonRestoreQueue_;
    QString activeDaemonRestoreSession_;
    QString daemonRestorePriorityPath_;
    QString daemonRestorePrioritySession_;
    struct PendingDaemonApproval final {
        QString sessionId;
        QString kind;
        int revision{1};
        QJsonArray questions;
    };
    QHash<QString, PendingDaemonApproval> daemonApprovals_;
};

} // namespace faifocode
