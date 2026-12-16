#pragma once

#include "agents/AgentMutationOrigin.h"

#include "runtime/ManagedTaskRuntime.h"
#include "runtime/ManagedTaskSpec.h"

#include <QDeadlineTimer>
#include <QTemporaryDir>

namespace faifocode::daemon {
class SessionHost;
namespace runner::entry {
class RemoteJobPort;
}
class ManagedTaskBridge final : public QObject {
  public:
    using Done = std::function<void(const QJsonObject&)>;
    explicit ManagedTaskBridge(SessionHost* host);
    ~ManagedTaskBridge() override;
    bool initialize(QString* error);
    void pollCleanupAgent(const QString& requestKey, const QJsonObject& request,
                          std::function<bool()> current,
                          std::function<void(const QString&, const QString&)> done);
    void setRemoteJobs(runner::entry::RemoteJobPort* port);
    void command(const QJsonObject& request, const QString& clientId, Done done, bool agentCaller,
                 std::optional<AgentMutationGrant> origin = std::nullopt);
    bool permission(const QJsonValue& requestId, const QJsonObject& result);
    void hold(const BackgroundTaskOwner& owner, const QString& reason);
    void releaseStartReplies(const BackgroundTaskOwner& owner);
    void resume(const BackgroundTaskOwner& owner);
    QJsonObject prepareTurn(const BackgroundTaskOwner& owner);
    [[nodiscard]] bool hasExecutions() const;
    [[nodiscard]] QString
    removalBlocker(const QSet<QString>& sessions,
                   const std::function<bool(const QString&)>& inRepository) const;
    // Whether `owner` has a job that is not ended and will wake it.
    [[nodiscard]] bool ownsLiveJobs(const BackgroundTaskOwner& owner) const {
        return ledger_.ownsLiveJobs(owner);
    }
    [[nodiscard]] QJsonObject snapshot(const BackgroundTaskOwner& owner);
    void childOutput(const QString& sessionId, qint64 generation, qint64 turn, const QString& text);
    // Archives the conversation of every verified cleanup child whose job has ended.
    // Returns how many it archived.
    int archiveEndedCleanupChildren();

  private:
    friend class ManagedTaskIpcTest;
    int startReplyGraceMs_{10'000};
    void start(const QJsonObject& request, const BackgroundTaskOwner& owner, Done done,
               std::optional<AgentMutationGrant> origin);
    void finishStartReply(const QString& id);
    struct StartReply {
        BackgroundTaskOwner owner;
        QDeadlineTimer deadline;
        Done done;
    };
    QHash<QString, StartReply> startReplies_;
    void requestPermission(const QJsonObject& task, const QJsonObject& execution);
    void changed(const QJsonObject& task);
    void createChild(const QJsonObject& task, const QJsonObject& execution);
    // ADR 0143: a continue names an ended agent job; its child takes the new job's turn.
    ManagedTaskAdmission admitContinuation(const QJsonObject& payload,
                                           const ManagedTaskContext& context);
    void continueChild(const QJsonObject& task, const QJsonObject& execution);
    [[nodiscard]] bool childIdle(const QString& id) const;
    // Sends a reserved child its job's prompt and records the job as running.
    void launchChild(const QJsonObject& task, const QJsonObject& identity, const QString& prompt,
                     const QJsonObject& link);
    void stopChild(const QJsonObject& task);
    bool archiveCleanupChild(const QJsonObject& task);
    void ensurePolling();
    void poll();
    void pollChildren();
    void recordChildEvent(const QJsonObject& event);
    void dispatchWakes();
    bool wakeCheckoutReady(const QString& sessionId);
    void retryWakeCheckout(const QString& sessionId);
    SessionHost* host_;
    BackgroundTaskLedger ledger_;
    std::unique_ptr<ManagedTaskRuntime> runtime_;
    runner::entry::RemoteJobPort* remoteJobs_{nullptr};
    std::unique_ptr<QTemporaryDir> memoryDirectory_;
    QHash<QString, std::shared_ptr<QTemporaryDir>> cleanupDirectories_;
    QHash<QString, QPair<QString, QString>> permissions_; // private route -> (task, approval)
    QTimer timer_;
    QString error_;
    qint64 outboxAfter_{0};
    qint64 noticeAfter_{0};
    qint64 wakeAfter_{0};
    QHash<QString, QString> stoppingChildren_;
    struct Wake {
        QStringList eventIds;
        qint64 generation;
        qint64 turn;
    };
    QHash<QString, Wake> activeWakes_;
    // A team leader whose integration checkout is not ready yet: its wakes wait, and the
    // checkout is asked again at `at`, backing off while it stays blocked.
    struct CheckoutRetry {
        QDeadlineTimer at{0};
        int delayMs{0};
    };
    QHash<QString, CheckoutRetry> checkoutRetries_;
    QHash<QString, QList<QByteArray>> streamedItems_;
    bool deliveryPending_{false};
};
} // namespace faifocode::daemon
