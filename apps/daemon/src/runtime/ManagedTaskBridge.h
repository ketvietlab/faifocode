#pragma once

#include "agents/AgentMutationOrigin.h"

#include "runtime/ManagedTaskRuntime.h"
#include "runtime/ManagedTaskSpec.h"
#include "setup/SetupApprovals.h"
#include "setup/SetupDriver.h"

#include <QDeadlineTimer>
#include <QTemporaryDir>
#include <QThreadPool>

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
    void setRemoteJobs(runner::entry::RemoteJobPort* port);
    void command(const QJsonObject& request, const QString& clientId, Done done, bool agentCaller,
                 std::optional<AgentMutationGrant> origin = std::nullopt);
    // On-demand worktree setup (ManagedTaskSetup.cpp), for the local client only.
    [[nodiscard]] static bool isSetupCommand(const QString& type);
    void setupCommand(const QJsonObject& request, Done done);
    // A team task's setup (ManagedTaskSetupJobs.cpp). The plan of a worktree the team just made,
    // read at its base commit.
    void keepTeamSetup(const std::shared_ptr<setup::SetupPlan>& plan);
    // Queues it for the task's owner when the user approved it, and answers what the assignment
    // says of it: empty when none was queued.
    using TeamSetupSaid = std::function<void(const QString&)>;
    void startTeamSetup(const QString& sessionId, const QString& worktree,
                        const QString& baseCommit, TeamSetupSaid done);
    // Before a worktree is removed: withdraws a setup that only waits for the user's answer, and
    // ends a live one, calling `then` once nothing of it runs.
    void dropSetupQuestion(const QString& worktree);
    // Whether the conversation is asked, only, whether the worktree's setup may start.
    [[nodiscard]] bool setupAsks(const QString& sessionId, const QString& worktree) const;
    void endSetup(const QString& worktree, std::function<void()> then);
    bool permission(const QJsonValue& requestId, const QJsonObject& result);
    void hold(const BackgroundTaskOwner& owner, const QString& reason);
    // Ends every job `owner` and its children run, and holds their wakes.
    void cancelOwner(const BackgroundTaskOwner& owner, const QString& reason) {
        runtime_->cancelOwner(owner, reason);
    }
    void releaseStartReplies(const BackgroundTaskOwner& owner);
    void resume(const BackgroundTaskOwner& owner);
    QJsonObject prepareTurn(const BackgroundTaskOwner& owner);
    [[nodiscard]] bool hasExecutions() const;
    // A team assignment waits for its worktree's setup to be planned and queued.
    [[nodiscard]] bool startingSetups() const { return !teamSetupsStarting_.isEmpty(); }
    [[nodiscard]] QString
    removalBlocker(const QSet<QString>& sessions,
                   const std::function<bool(const QString&)>& inRepository) const;
    // The job that runs in a folder `within` accepts, in words, whoever owns it; empty when none
    // does. A worktree's setup is not one: it ends with the worktree (endSetup).
    [[nodiscard]] QString jobRunningIn(const std::function<bool(const QString&)>& within) const;
    // Whether `owner` has a job that is not ended and will wake it. A worktree setup wakes
    // nobody when it succeeds, so nobody waits for one.
    [[nodiscard]] bool ownsLiveJobs(const BackgroundTaskOwner& owner) const {
        return ledger_.ownsLiveJobs(owner, false);
    }
    [[nodiscard]] std::optional<QStringList> liveJobDirectories() const {
        return ledger_.liveJobDirectories();
    }
    [[nodiscard]] bool ownsJobsOrPendingWake(const BackgroundTaskOwner& owner) const {
        return ledger_.ownsLiveJobs(owner) || ledger_.hasPendingWake(owner);
    }
    // Every owner's jobs that have not ended, by session id: one read of the registry for a
    // caller that goes through many conversations. Nothing when the registry could not be read.
    using LiveJobs = QHash<QString, QList<QJsonObject>>;
    [[nodiscard]] std::optional<LiveJobs> liveJobs() const;
    // The jobs in `jobs` that `owner` started in its current generation.
    [[nodiscard]] static QList<QJsonObject> jobsOf(const LiveJobs& jobs,
                                                   const BackgroundTaskOwner& owner);
    [[nodiscard]] QJsonObject snapshot(const BackgroundTaskOwner& owner);
    [[nodiscard]] QJsonObject snapshot(const BackgroundTaskOwner& owner, const LiveJobs& jobs);
    // Who started each agent child, by child session id (ADR 0143 §6).
    [[nodiscard]] QHash<QString, QJsonObject> agentOrigins() const {
        return ledger_.agentOrigins();
    }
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
    void startSetup(const setup::SetupPlan& plan, const setup::SetupState& state,
                    const BackgroundTaskOwner& owner, const QJsonObject& payload, Done done);
    [[nodiscard]] QJsonObject setupPreview(const setup::SetupPlan& plan,
                                           const setup::SetupState& state, const QString& policy,
                                           qint64 contextRevision) const;
    [[nodiscard]] QJsonObject askingSetup(const QString& worktree) const;
    [[nodiscard]] QJsonObject latestSetup(const QString& worktree) const;
    [[nodiscard]] QJsonObject setupJob(const QString& worktree) const;
    struct SetupRun {
        BackgroundTaskOwner owner;
        QString key;
        bool fresh{false};
        bool automatic{false}; // for a team's task, without a person at it
    };
    void queueSetup(const setup::SetupPlan& plan, const SetupRun& run, Done done);
    void queueTeamSetup(const setup::SetupPlan& plan, const BackgroundTaskOwner& owner,
                        std::function<void(bool)> done);
    [[nodiscard]] QString setupLaunchProblem(const QJsonObject& task) const;
    bool admitSetup(const QJsonObject& task, ManagedTaskRuntime::LaunchAnswer answer);
    void setupChanged(const QJsonObject& task);
    [[nodiscard]] QJsonObject withSetupLog(QJsonObject record) const;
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
    // ADR 0143 §2-§4 (ManagedTaskAgentJobs.cpp).
    // Why the owner may not start (or continue) an agent job; empty when it may.
    [[nodiscard]] QJsonObject agentRefusal(const BackgroundTaskOwner& owner,
                                           const QJsonObject& execution, bool continuation) const;
    // Reserves a new agent job's child before it is accepted: its id and depth.
    [[nodiscard]] QJsonObject reserveAgentChild(const BackgroundTaskOwner& owner) const;
    // What an accepted agent job's start reply adds: inherited_tokens, context_warning and
    // shared_checkout.
    [[nodiscard]] QJsonObject agentStartFacts(const QJsonObject& task) const;
    // Records an accepted job's child origin, then makes its checkout and its fork.
    void prepareAgent(const QJsonObject& task);
    void finishAgentPreparation(const QString& id, const QString& errorCode, const QString& error);
    // Whether createChild may go on: false after it deferred the job or failed it.
    bool agentPrepared(const QJsonObject& task, const QJsonObject& execution);
    // Launches a fork, whose conversation the preparation made.
    void launchFork(const QJsonObject& task, const QJsonObject& identity,
                    const QJsonObject& execution);
    // The first turn's prompt of a new child: its job's prompt after the ADR 0143 brief.
    [[nodiscard]] QString newChildPrompt(const QJsonObject& task, const QString& childId,
                                         const QJsonObject& execution) const;
    // Whether the ended child's checkout is settled; `result` gets what the job reports.
    bool agentWorktreeSettled(const QString& id, const QString& childId, QJsonObject* result);
    // A job whose child never ran: its fork and its checkout go.
    void discardUnlaunchedAgent(const QJsonObject& task);
    struct AgentPreparation {
        bool ready{false};
        bool abandoned{false};
        QString errorCode;
        QString error;
        std::function<void()> resume;
    };
    QHash<QString, AgentPreparation> agentPreparations_;
    QSet<QString> settlingWorktrees_;
    QHash<QString, QJsonObject> settledWorktrees_;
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
    setup::SetupApprovals approvals_;
    QHash<QString, std::shared_ptr<setup::SetupPlan>> teamSetups_; // by worktree, while it exists
    // Worktrees whose setup is being read or queued, with the assignments that came meanwhile.
    QHash<QString, QList<std::function<void()>>> teamSetupsStarting_;
    QSet<QString> setupQuestions_; // setup jobs whose member's permission was asked for
    QHash<QString, std::function<void()>> setupEnds_; // by task, called when it ended
    QThreadPool setupReads_;
    int setupReadsPending_{0};
    // How far each worktree's newest setup log was read, by worktree.
    struct SetupLog {
        QString taskId;
        QString cursor;
        setup::ProgressReader reader;
    };
    mutable QHash<QString, SetupLog> setupLogs_;
};
} // namespace faifocode::daemon
