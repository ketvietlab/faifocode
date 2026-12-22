#pragma once

#include "terminal/TerminalSession.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

namespace faifocode::daemon::terminal {

// The `pty.*` operations of a machine window (pty/1): the terminals of this Linux host, kept
// while no client is connected. LocalIpcServer passes requests of the owner's local socket
// only; every other route refuses them. Input, output and environment are never logged.
class TerminalHost final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject&)>;

    // `roots` answers the registered worktrees, inside which a terminal starts.
    explicit TerminalHost(std::function<QStringList()> roots, TerminalLimits limits = {},
                          QObject* parent = nullptr);
    // Ends every shell and waits for them, a little over the hangup's grace at most.
    ~TerminalHost() override;

    [[nodiscard]] static bool handles(const QString& type);
    void handle(quint64 connection, const QString& type, const QJsonObject& payload, Reply reply);

    // How many bytes of output the connection can take now without hurting its other traffic.
    void setConnectionRoom(std::function<qint64(quint64)> room) { room_ = std::move(room); }
    void connectionDrained(quint64 connection);
    // The terminals stay; nobody is attached to them any more.
    void connectionClosed(quint64 connection);

    // Terminals whose shell still runs, which an update or a stop of the daemon would end.
    [[nodiscard]] int openCount() const;

  signals:
    // For this connection only.
    void outgoing(quint64 connection, const QString& type, const QJsonObject& payload);

  private:
    [[nodiscard]] QJsonObject open(quint64 connection, const QJsonObject& payload);
    [[nodiscard]] QJsonObject attach(quint64 connection, const QJsonObject& payload,
                                     TerminalSession* session);
    [[nodiscard]] QJsonObject list() const;
    [[nodiscard]] static QJsonObject write(const QJsonObject& payload, TerminalSession* session,
                                           const TerminalLimits& limits);
    void close(TerminalSession* session, Reply reply);
    void sessionEnded(TerminalSession* session);
    void remove(TerminalSession* session, const QString& reason);
    [[nodiscard]] bool makeRoom();
    [[nodiscard]] TerminalSession* find(const QString& id) const;
    [[nodiscard]] TerminalSession::Ports ports();
    void shareRoom(quint64 connection);
    void tick();
    void sweep();

    std::function<QStringList()> roots_;
    std::function<qint64(quint64)> room_;
    TerminalLimits limits_;
    QList<TerminalSession*> sessions_; // Oldest first.
    QList<TerminalSession*> turns_;    // The same, the one that sent output longest ago first.
    QHash<TerminalSession*, QList<Reply>> closing_;
    qsizetype budget_{0};
    QTimer tick_;
    QTimer sweep_;
};

} // namespace faifocode::daemon::terminal
