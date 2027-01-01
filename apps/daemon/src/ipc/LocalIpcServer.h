#pragma once

#include "ipc/RequestArrivals.h"
#include "memory/LocalRepositoryScope.h"

#include "SleepClock.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <limits>
#include <memory>

class QLockFile;
class QLocalServer;
class QLocalSocket;
class QTimer;

namespace faifocode::daemon {

class ClaudeCredentials;
class SessionHost;
class CloudControlClient;
class OwnerWorkspaceWatch;
namespace terminal {
class TerminalHost;
}
namespace browser_tab {
class Host;
}

class LocalIpcServer final : public QObject {
    Q_OBJECT

  public:
    LocalIpcServer(SessionHost* host, const QString& serverName, const QByteArray& token,
                   CloudControlClient* cloud = nullptr, QObject* parent = nullptr);
    ~LocalIpcServer() override;

    [[nodiscard]] bool listen();
    [[nodiscard]] QString errorString() const;
    [[nodiscard]] QString serverName() const;
    // The absolute endpoint a child process can connect to, independent of its environment.
    [[nodiscard]] QString fullServerName() const;
    void close();
    void setClaudeCredentials(ClaudeCredentials* credentials) { credentials_ = credentials; }
    // The machine's terminals (pty.*, advertised as pty/1 and pty.close_checked/1); unset, this
    // daemon has none.
    void setTerminals(terminal::TerminalHost* terminals);
    // Answers daemon.hello's host_key_fingerprint (ADR 0119 "Machine identity"); unset, the hello
    // carries none and an SSH client cannot name the machine.
    void setHostKeyFingerprint(std::function<QString()> fingerprint) {
        hostKeyFingerprint_ = std::move(fingerprint);
    }

    static constexpr int defaultHelloTimeoutMs = 10'000;
    static constexpr int defaultMaximumConnections = 64;
    // Connections that have not completed daemon.hello within this interval are closed.
    void setHelloTimeout(int milliseconds);
    // Connections beyond this count receive a connection_limit failure and are closed.
    void setMaximumConnections(int count);
    [[nodiscard]] int connectionCount() const;

    // Store updates (ADR 2026-12-08). What keeps this engine from being replaced now.
    [[nodiscard]] QStringList updateBlockers() const;
    // Stops new work if nothing blocks, in one step; false leaves everything as it was.
    [[nodiscard]] bool holdForUpdate();
    void releaseUpdateHold();
    // The update is in: stop accepting and ask the application to quit.
    void finishUpdate();
    // Authenticated connections of this machine's user, not counting agents' tool servers.
    [[nodiscard]] int ownerConnectionCount() const;

  signals:
    void shutdownRequested();

  private:
    struct Request final {
        QJsonObject envelope;
        RequestArrivals::Clock::time_point arrived;
        qint64 bytes{0};
    };
    struct Connection final {
        quint64 id{0};
        QByteArray frame;
        quint32 expectedSize{0};
        QString clientId;
        bool authenticated{false};
        bool activityGroups{false};
        bool privateMemory{false};
        QByteArray repositoryOwnerPeer;
        // ADR 0027: a faifocode_agents MCP server, authenticated by a conversation token. It may
        // only call agents.* operations and never receives session events.
        QString agentToken;
        // A browser worker (browser_tab.view/1), authenticated by a conversation's browser token.
        bool browser{false};
        // The machine's owner: events and pictures go here, never to agents or browser workers.
        [[nodiscard]] bool owner() const {
            return authenticated && agentToken.isEmpty() && !browser;
        }
        // ADR 0144: what this machine window watches; a child of the socket, gone with it.
        QPointer<OwnerWorkspaceWatch> watch;
        // How many bytes were read, and when those still unread arrived.
        qint64 bytesRead{0};
        RequestArrivals arrivals;
        QTimer* arrivalChecks{nullptr}; // A child of the socket; runs while requests must wait.
        // Requests read while the client had much left to read, in order, and their size. Gone with
        // the connection, as if they had never been read.
        QList<Request> waiting;
        qint64 waitingBytes{0};
        // Large answers, as frames, that were ready while the client had much left to read.
        QList<QByteArray> held;
        qint64 heldBytes{0};
        // Bytes sent since the first of them began to wait or the last one went out.
        qint64 sentPastHeld{0};
        bool terminalTurn{false}; // Terminals may write now, though answers wait.
    };

    void acceptConnections();
    void readClient(QLocalSocket* socket);
    void consumeFrame(QLocalSocket* socket, const QByteArray& frame,
                      RequestArrivals::Clock::time_point arrived);
    // Whether an authenticated client has to read more before this request is answered.
    [[nodiscard]] bool mustWait(const QLocalSocket* socket, const Connection& connection,
                                const QString& type) const;
    void answerWaiting(QLocalSocket* socket);
    void answerRequest(QLocalSocket* socket, const QJsonObject& request,
                       RequestArrivals::Clock::time_point arrived);
    void noteArrivals(QLocalSocket* socket, Connection& connection);
    void checkArrivals(QLocalSocket* socket);
    void send(QLocalSocket* socket, const QJsonObject& envelope);
    [[nodiscard]] QByteArray frameFor(QLocalSocket* socket, const QJsonObject& envelope) const;
    void write(QLocalSocket* socket, const QByteArray& frame);
    void noteBacklog(QLocalSocket* socket, Connection& connection);
    // Since this server was made, sleep included (git.sent_clock/1).
    [[nodiscard]] std::chrono::milliseconds clock() const { return sleepClockNow() - clockStart_; }
    // Sends once the client has read enough of what it was sent before.
    void sendWhenRead(QLocalSocket* socket, const QJsonObject& envelope);
    void sendHeld(QLocalSocket* socket);
    void broadcastEvent(const QJsonObject& event);
    void broadcastTeamEvent(const QString& type, const QJsonObject& payload);
    [[nodiscard]] OwnerWorkspaceWatch* workspaceWatch(QLocalSocket* socket);
    void watchWorkspace(QLocalSocket* socket, const QJsonObject& request);
    void broadcastNotice(const QString& type, const QJsonObject& payload);
    void sendConnectionEvent(quint64 connection, const QString& type, const QJsonObject& payload);
    [[nodiscard]] browser_tab::Host* browserTabs() const;
    [[nodiscard]] std::optional<repository_facts::LocalOwner>
    localRepositoryOwner(QLocalSocket* socket) const;
    void answerPrivateMemory(QLocalSocket* socket, const QJsonObject& request,
                             const QString& action);
    void answerRepositoryFacts(QLocalSocket* socket, const QJsonObject& request,
                               const QString& action);
    void connectBrowserTabs();
    void greetBrowser(QLocalSocket* socket, const QJsonObject& request);
    // Answers a browser worker, or an owner's browser_tab request; false for anything else.
    bool answerBrowserTab(QLocalSocket* socket, const QJsonObject& request, const QString& type);
    [[nodiscard]] QLocalSocket* socketOf(quint64 connection) const;
    // daemon.stop_for_update, daemon.finish_update and daemon.release_update_hold; false for any
    // other message.
    bool handleUpdate(QLocalSocket* socket, const QJsonObject& request, const QString& type);
    // Empty while nothing would be lost by stopping the daemon.
    [[nodiscard]] QJsonObject busyReason() const;
    [[nodiscard]] bool tokenMatches(const QByteArray& candidate) const;

    ClaudeCredentials* credentials_{nullptr};
    SessionHost* host_{nullptr};
    CloudControlClient* cloud_{nullptr};
    terminal::TerminalHost* terminals_{nullptr};
    std::function<QString()> hostKeyFingerprint_;
    std::chrono::milliseconds clockStart_{sleepClockNow()};
    QLocalServer* server_{nullptr};
    std::unique_ptr<QLockFile> lock_;
    QString serverName_;
    QString error_;
    QByteArray token_;
    // The connection that holds the engine for an update; its loss releases the hold.
    // Who holds FaifoEngine for an update: 0 nobody, a connection's id, or this value when
    // the engine installs by itself with no window open.
    static constexpr quint64 engineItself = std::numeric_limits<quint64>::max();
    [[nodiscard]] bool takeUpdateHold(quint64 holder);
    quint64 updateHolder_{0};
    bool shuttingDown_{false};
    int helloTimeoutMs_{defaultHelloTimeoutMs};
    int maximumConnections_{defaultMaximumConnections};
    quint64 lastConnectionId_{0};
    QHash<QLocalSocket*, Connection> connections_;
};

} // namespace faifocode::daemon
