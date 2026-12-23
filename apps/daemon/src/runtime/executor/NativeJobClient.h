#pragma once

#include "runtime/executor/NativeJobLease.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QLocalSocket>
#include <QTimer>
#include <functional>

namespace faifocode::daemon::executor {
// The registry commits directory/lease before start(). A reconnect never replays
// start: it only adopts a verifiable supervisor or attempts identity-safe cleanup.
class NativeJobClient final : public QObject {
  public:
    using CommitHandshake = std::function<bool(const QJsonObject&)>;
    using Event = std::function<void(const QJsonObject&)>;
    NativeJobClient(QString executable, QString directory, QString taskId, QString lease,
                    QObject* parent = nullptr);
    ~NativeJobClient() override;
    bool start(const QJsonObject& execution, qint64 remainingTimeoutMs,
               CommitHandshake commitHandshake, Event event, QString* error);
    bool reconnect(Event event, QString* error);
    void stop(const QString& reason);
    // Call only after the registry has committed the receipt result durably.
    void acknowledge();
    void setRecoveryIdentity(const QJsonObject& identity) { recoveryIdentity_ = identity; }
    [[nodiscard]] QJsonObject receipt(QString* error = nullptr) const;
    // The clock the silence window is measured with; set before start() or reconnect().
    void setLeaseClock(NativeJobLeaseClock clock) { leaseClock_ = std::move(clock); }

  private:
    bool validateDirectory(QString* error) const;
    void connectSocket();
    void connectVerified(const QJsonObject& record);
    void receive();
    void message(const QJsonObject& message);
    void send(const QJsonObject& message);
    void tick();
    void recoverLostSupervisor();
    void channelClosed();
    bool supervisorGone(const QJsonObject& record);
    void reportLost(bool stopped, const QString& issue);
    // A supervisor that left neither a receipt nor a control socket: no workload exists.
    void reportNeverStarted();
    void startClocks();
    [[nodiscard]] qint64 silenceNow() const { return leaseClock_(); }
    QString executable_;
    QString directory_;
    QString taskId_;
    QString lease_;
    QLocalSocket socket_;
    QTimer timer_;
    QElapsedTimer clock_;
    NativeJobLeaseClock leaseClock_;
    QByteArray input_;
    QJsonObject execution_;
    QJsonObject inheritedEnvironment_;
    QJsonObject lastReceipt_;
    QJsonObject recoveryIdentity_;
    QJsonObject trustedLinuxReceipt_;
    bool managerPending_{false};
    CommitHandshake commitHandshake_;
    Event event_;
    qint64 remainingTimeout_{0};
    qint64 lastConnectionAttempt_{-1000};
    qint64 connectedAt_{0};
    qint64 lastMessage_{0};
    qint64 recoveryStarted_{-1};
    qint64 lastRecoveryAttempt_{-1000};
    bool launchedSupervisor_{false};
    bool sentStart_{false};
    bool authenticated_{false};
    bool finished_{false};
    bool acknowledged_{false};
    QString stopReason_;
    QString recoveryIssue_;
    bool recoveryStopped_{false};
    bool recoveryReported_{false};
    bool recoveryVerified_{false};
};
} // namespace faifocode::daemon::executor
