#pragma once

#include "ipc/RequestArrivals.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>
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

  signals:
    void shutdownRequested();

  private:
    struct Connection final {
        quint64 id{0};
        QByteArray frame;
        quint32 expectedSize{0};
        QString clientId;
        bool authenticated{false};
        bool activityGroups{false};
        // ADR 0027: a faifocode_agents MCP server, authenticated by a conversation token. It may
        // only call agents.* operations and never receives session events.
        QString agentToken;
        // ADR 0144: what this machine window watches; a child of the socket, gone with it.
        QPointer<OwnerWorkspaceWatch> watch;
        // How many bytes were read, and when those still unread arrived.
        qint64 bytesRead{0};
        RequestArrivals arrivals;
        QTimer* arrivalChecks{nullptr}; // A child of the socket; runs while requests lie unread.
        // Atlas bundle answers that were ready while the client had much left to read.
        QList<QJsonObject> held;
    };

    void acceptConnections();
    void readClient(QLocalSocket* socket);
    void consumeFrame(QLocalSocket* socket, const QByteArray& frame,
                      RequestArrivals::Clock::time_point arrived);
    void noteArrivals(QLocalSocket* socket, Connection& connection);
    void checkArrivals(QLocalSocket* socket);
    void send(QLocalSocket* socket, const QJsonObject& envelope);
    // Sends once the client has read enough of what it was sent before.
    void sendWhenRead(QLocalSocket* socket, const QJsonObject& envelope);
    void sendHeld(QLocalSocket* socket);
    void broadcastEvent(const QJsonObject& event);
    void broadcastTeamEvent(const QString& type, const QJsonObject& payload);
    [[nodiscard]] OwnerWorkspaceWatch* workspaceWatch(QLocalSocket* socket);
    void watchWorkspace(QLocalSocket* socket, const QJsonObject& request);
    void broadcastNotice(const QString& type, const QJsonObject& payload);
    void sendTerminalEvent(quint64 connection, const QString& type, const QJsonObject& payload);
    [[nodiscard]] QLocalSocket* socketOf(quint64 connection) const;
    // Empty while nothing would be lost by stopping the daemon.
    [[nodiscard]] QJsonObject busyReason() const;
    [[nodiscard]] bool tokenMatches(const QByteArray& candidate) const;

    ClaudeCredentials* credentials_{nullptr};
    SessionHost* host_{nullptr};
    CloudControlClient* cloud_{nullptr};
    terminal::TerminalHost* terminals_{nullptr};
    std::function<QString()> hostKeyFingerprint_;
    QLocalServer* server_{nullptr};
    std::unique_ptr<QLockFile> lock_;
    QString serverName_;
    QString error_;
    QByteArray token_;
    bool shuttingDown_{false};
    int helloTimeoutMs_{defaultHelloTimeoutMs};
    int maximumConnections_{defaultMaximumConnections};
    quint64 lastConnectionId_{0};
    QHash<QLocalSocket*, Connection> connections_;
};

} // namespace faifocode::daemon
