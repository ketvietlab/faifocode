#pragma once

#include "agents/AgentBroker.h"
#include "agents/AgentInstructions.h"
#include "agents/AgentMutationOrigin.h"
#include "agents/AgentToolLaunch.h"
#include "memory/PrivateLessons.h"
#include "memory/RepositoryFactApprovals.h"
#include "prefix_memory/RepositoryPrefixDelivery.h"
#include "providers/ProviderAdapter.h"
#include "runtime/CodexApprovals.h"
#include "runtime/JournalStorageJobs.h"
#include "runtime/ProviderCatalogCache.h"
#include "runtime/ProviderReadiness.h"
#include "runtime/WorktreePathCache.h"
#include "storage/LocalJournal.h"
#include "storage/McpMediaStore.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRemoteView.h"
#include "teams/TeamRoutingEvidence.h"
#include "workspace/OwnerFileParts.h"
#include "workspace/OwnerWorkspaceGitQueue.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>

class TeamContextResetTest;
class TeamRefreshTest;

namespace faifocode::daemon {

class TeamPullRequestStreams;
class TeamRepositoryOrigins;
namespace team_pull_requests {
class WorkflowRunMemory;
}
namespace browser_tab {
class Host;
}

class ApprovalBroker;
class ClaudeAdapter;
class ClaudeAccountUsage;
class CodexAdapter;
class CursorAdapter;
class ProviderAdapter;
class CheckoutUse;
class ManagedTaskBridge;
class OwnerWorkspaceSearch;
namespace team_git {
struct Checkout;
struct LeaderCheckout;
enum class CheckoutDelay;
} // namespace team_git
namespace runner::entry {
class RemoteJobPort;
}

class SessionHost final : public QObject, private AgentHostPort, private teams::TeamHostPort {
    Q_OBJECT

  public:
    explicit SessionHost(LocalJournal* journal, CodexAdapter* adapter, QObject* parent = nullptr);
    SessionHost(LocalJournal* journal, CodexAdapter* adapter, ClaudeAdapter* claude,
                QObject* parent = nullptr);
    SessionHost(LocalJournal* journal, CodexAdapter* adapter, ClaudeAdapter* claude,
                CursorAdapter* cursor, QObject* parent = nullptr);
    SessionHost(LocalJournal* journal, CodexAdapter* adapter,
                QList<ProviderAdapter*> additionalProviders, QObject* parent = nullptr);
    ~SessionHost() override;
    // How long a provider may take to delete a thread before its slot is given back.
    void setProviderCleanupTimeout(int milliseconds) { providerCleanupTimeoutMs_ = milliseconds; }
    // T-69: how long team.delete waits for its members' work to stop.
    void setTeamDeletionTimeout(int milliseconds) { teamDeletionTimeoutMs_ = milliseconds; }

    void setClaudeAccountUsage(ClaudeAccountUsage* usage) { claudeAccountUsage_ = usage; }
    // T-10: replaces the wall clock that times how long a thread rested, for tests.
    void setClockForTest(std::function<QDateTime()> clock) { clock_ = std::move(clock); }
    // Called before the disk is read to find an owner's checkout and its repository, on the thread
    // that reads it, for tests.
    void setOwnerCheckoutReadForTest(std::function<void()> read) {
        ownerCheckoutRead_ = std::move(read);
    }
    // Called when Git has ended a preparation a leader turn waits for, before the turn goes on,
    // for tests.
    void setLeaderPreparedForTest(std::function<void()> prepared) {
        leaderPrepared_ = std::move(prepared);
    }
    // Git that follows an answer, such as the read of a new worktree's setup, has ended.
    [[nodiscard]] bool waitForTeamGitForTest(int ms) { return teamGit_.waitForDone(ms); }
    // ADR 0139: starts every idle compaction that is due by clock_(); its timer calls it.
    void runDueIdleCompactions();
    // ADR 0110: the provider's credential changed, so its reported failures no longer apply.
    void forgetProviderFailure(const QString& provider) { readiness_.forget(provider); }

    using CommandCallback = std::function<void(const QJsonObject&)>;

    // `counted` is when the request counts from: its arrival, or when the client sent it if the
    // client says so. A change to the owner's files that is too old by then is refused.
    [[nodiscard]] QJsonObject
    handleCommand(const QJsonObject& request, const QString& clientId,
                  std::chrono::steady_clock::time_point counted = std::chrono::steady_clock::now());
    // Whether `clientId` came over the owner's local socket, not the hosted service.
    [[nodiscard]] static bool isLocalClient(const QString& clientId);
    // An event as a local client is shown it: a request still waiting carries its exact question
    // (ApprovalQuestion.h), which the event itself, bound for the journal and the relay, does not.
    [[nodiscard]] QJsonObject localEvent(const QJsonObject& event) const;
    // The registered checkouts the owner's fs.* and git.run operations may reach.
    [[nodiscard]] QStringList ownerWorkspaceRoots() const;
    [[nodiscard]] std::optional<std::pair<QString, qint64>>
    localRepositorySession(const QString& sessionId) const;
    [[nodiscard]] repository_facts::LocalRepositoryScope& localRepositoryScope() {
        return localRepositoryScope_;
    }
    [[nodiscard]] repository_facts::RepositoryFactApprovals& repositoryFactApprovals() {
        return repositoryFactApprovals_;
    }
    [[nodiscard]] QString repositoryFactsDeliveryStatus() const;

    void privateMemoryCommand(const repository_facts::LocalOwner& owner, const QString& action,
                              const QJsonObject& payload, CommandCallback done);
    // As handleCommand, except that session.steer answers only once the provider has taken or
    // refused the text. A phone clears its draft on success, so "accepted" before the provider
    // answers lost the text whenever the provider then refused it. A steer whose provider never
    // answers within steerOutcomeTimeoutMs, or whose daemon restarted before it answered, ends
    // as steer_outcome_unknown rather than being sent twice.
    // Whether a team's check still waits for git's answer (ADR 0114, open point 3).
    [[nodiscard]] bool teamChecksPending() const;
    // `connection` names the local socket the request came on; 0 is a caller without one.
    // `arrived` is when it reached this machine, which can be long before it was read.
    void handleCommandDeferred(
        const QJsonObject& request, const QString& clientId, CommandCallback done,
        quint64 connection = 0,
        std::chrono::steady_clock::time_point arrived = std::chrono::steady_clock::now());
    // A local socket closed: its Git commands still waiting for a turn never run.
    void connectionClosed(quint64 connection) { ownerWorkspaceGit_.connectionClosed(connection); }
    // ADR 0116: a team command a paired phone sent, already opened and scoped by the cloud
    // layer. `request` is a local team.* request whose message_id is the mailbox command id;
    // team.create names its repository by path. The command meets the same TeamCoordinator
    // rules as a local client's; the answer is the phone's read model (TeamRemoteView.h), and
    // a change's answer is kept under the command id, so a repeated delivery acts once.
    void remoteTeamCommand(const QJsonObject& request, const teams::remote::Ids& ids,
                           CommandCallback done);
    [[nodiscard]] static bool isRemoteTeamCommand(const QString& type);
    [[nodiscard]] static bool isRemoteTeamRead(const QString& type);
    // ADR 0116 §3: the `team` field {id, revision, role} of each member conversation's
    // sealed metadata, by session id.
    [[nodiscard]] QHash<QString, QJsonObject> teamMetadata() const;
    static constexpr int steerOutcomeTimeoutMs = 20'000;
    // Streamed text is journaled at most this often per session: consecutive deltas of one item
    // become one event. One event per provider chunk (a word or less) made every reader, above
    // all the phone paging a relay, read tens of thousands of events per conversation.
    static constexpr int deltaCoalesceMs = 150;
    static constexpr qsizetype maximumCoalescedDeltaBytes = 16 * 1024;
    // Cloud restore requests bind the current local projection revision while
    // validating their advertised snapshot head in one journal read transaction.
    [[nodiscard]] QJsonObject restoreTranscriptWindow(const QJsonObject& request) const;
    [[nodiscard]] bool hasActiveSessions() const;
    // Store updates (ADR 2026-12-08). While the hold is set this engine takes no new work, so
    // that Windows can replace the package without cutting a turn off. holdForUpdate() looks and
    // sets it in one step, so nothing starts in between; it fails while updateBlockers() is not
    // empty.
    [[nodiscard]] QStringList updateBlockers() const;
    [[nodiscard]] bool holdForUpdate();
    void releaseUpdateHold();
    [[nodiscard]] bool heldForUpdate() const { return updateHeld_; }
    // Git adds a worktree off the event loop, and what asked for it is only in memory: the
    // returned token holds an update off until its last copy is gone, on any thread.
    [[nodiscard]] std::shared_ptr<void> noteWorktreeBeingAdded();
    [[nodiscard]] static QJsonObject heldForUpdateError();
    // What an engine with no window also waits for before it steps aside.
    [[nodiscard]] bool hasQueuedAgentMessages() const;
    [[nodiscard]] std::optional<QDateTime> nextScheduledRunAt() const;
    // Milliseconds since a phone or paired device last asked for something; -1 if never.
    // For a request the host never sees, such as a relay command held back during an update.
    void noteRemoteRequest() { remoteRequest_.start(); }
    [[nodiscard]] qint64 sinceRemoteRequestMs() const {
        return remoteRequest_.isValid() ? remoteRequest_.elapsed() : -1;
    }
    // No turn runs, and no conversation of `provider` has a background task its process runs:
    // that process may be restarted without ending anyone's work.
    [[nodiscard]] bool mayReloadProvider(const QString& provider) const;
    // As above, but other providers' turns do not count, nor does `startingSession`: the turn
    // that needs the new process.
    [[nodiscard]] bool mayReplaceProvider(const QString& provider,
                                          const QString& startingSession) const;
    // Deletes at most one conversation archived longer than the Storage option
    // `archived_history_days` (ADR 0108; Never keeps them), through the same guards as
    // session.delete. Returns whether one was deleted.
    bool expireArchivedSessions(const QDateTime& now);
    [[nodiscard]] QJsonObject configuration(const QJsonObject& request,
                                            const QJsonArray& providerModels) const;
    // The settings a conversation started from the phone begins with, and what it can choose
    // before its first message: the same shape as `configuration`, for a session not yet made.
    [[nodiscard]] QJsonObject newConversationConfiguration(const QJsonArray& providerModels) const;
    void handleProviderQuery(const QJsonObject& request,
                             std::function<void(const QJsonObject&, const QString&)> callback);
    // session.fork: the provider copies the session's native thread and the journal copies
    // its transcript into a new session. Answers once the provider has replied.
    void forkSession(const QJsonObject& request, std::function<void(const QJsonObject&)> callback);
    // session.task.stop and session.task.output: one background task of a Claude session, by
    // the task_id its latest tasks.changed event listed. Answers once the provider has replied.
    void backgroundTaskCommand(const QJsonObject& request, CommandCallback done);
    [[nodiscard]] static bool isBackgroundTaskCommand(const QString& type);
    [[nodiscard]] static bool isManagedTaskCommand(const QString& type);
    // ADR 0015 capability of the provider behind `adapter` ("codex", "claude", "cursor" or
    // "copilot").
    [[nodiscard]] bool providerSupports(const QString& adapter, const QString& capability) const;
    // The provider for a session's adapter name, or nullptr when it is not installed.
    [[nodiscard]] ProviderAdapter* provider(const QString& adapter) const;
    [[nodiscard]] ProviderAdapter* availableProvider(const QString& adapter) const;
    [[nodiscard]] QString missingProviderMessage(const QString& adapter) const;
    // The agent a new conversation that names none starts on: Codex, or on a host without it
    // (a Linux server with only Claude) the first agent it has.
    [[nodiscard]] QString defaultAdapter() const;
    [[nodiscard]] static QString
    defaultAdapter(const std::function<bool(const QString&)>& available);
    // ADR 0027: the local socket and executable the injected faifocode_agents server uses. Until
    // set (tests that drive SessionHost directly), turns get no agent tools.
    void setAgentEndpoint(const QString& socketName, const QString& executable);
    [[nodiscard]] bool isAgentToken(const QString& token) const;
    // Conversations whose running turn another conversation's message started (ADR 0027).
    [[nodiscard]] QHash<QString, QJsonObject> agentTurnSenders() const;
    // Each conversation's live background jobs (background_task_summary.live_jobs), zero when
    // none: a turn that ended with a job still live waits on it rather than being done.
    [[nodiscard]] QHash<QString, int> liveJobCounts() const;
    // ADR 0143 §6: each conversation an agent job started, by id, with the id of the
    // conversation that started it. Read from the journal, so it covers older conversations.
    [[nodiscard]] QHash<QString, QString> agentSpawnOwners() const;
    // agents.* operations of the conversation that holds `token`.
    [[nodiscard]] QJsonObject handleAgentCommand(const QString& token, const QString& type,
                                                 const QJsonObject& payload);
    // The same, answered through `done`: at once, or for a team's task tool that asks git,
    // after git was read off the event loop (ADR 0114 §1).
    void handleAgentCommandDeferred(const QString& token, const QString& type,
                                    const QJsonObject& payload, CommandCallback done);
    [[nodiscard]] QString agentToken(const QString& sessionId);
    // The tabs of the agents' browser pages (browser_tab.view/1); always present.
    [[nodiscard]] browser_tab::Host* browserTabs() const { return browserTabs_; }
    // True while the schedule runner is waiting for its next fire.
    [[nodiscard]] bool scheduleAlarmArmed() const;
    void setRemoteJobs(runner::entry::RemoteJobPort* port);

  signals:
    void eventReady(const QJsonObject& event);
    // ADR 0114: team.changed or team.removed, for every local client.
    void teamEvent(const QString& type, const QJsonObject& payload);
    // ADR 0126: schedule.changed, for every local client. schedule.run is the runner's.
    void scheduleEvent(const QString& type, const QJsonObject& payload);
    // A change every desktop window shows at once that is not a session event (#429):
    // `tags.changed` with the catalog and/or the sessions whose labels changed.
    void noticeReady(const QString& type, const QJsonObject& payload);

  private:
    friend class ManagedTaskBridge;
    friend class RepositoryFactsTest;
    friend class ::TeamContextResetTest;
    friend class ::TeamRefreshTest;
    friend class ManagedTaskIpcTest;
    friend class ManagedTaskOriginHostTest;
    friend class WorktreeRemovalHostTest;
    void initializeManagedTasks();
    void managedTaskCommand(const QJsonObject& request, const QString& clientId,
                            CommandCallback done, bool agentCaller = false,
                            std::optional<AgentMutationGrant> origin = std::nullopt);
    void setupCommand(const QJsonObject& request, CommandCallback done);
    bool managedTaskPermission(const QJsonValue& requestId, const QJsonObject& result);
    void holdManagedTaskWake(const QString& sessionId, qint64 generation, const QString& reason);
    void resumeManagedTaskWake(const QString& sessionId, qint64 generation);
    [[nodiscard]] QJsonObject managedTaskSnapshot(const QString& sessionId,
                                                  qint64 generation) const;
    [[nodiscard]] bool workHeld() const override { return updateHeld_; }
    [[nodiscard]] bool conversationClosing(const QString& sessionId) const override;
    // SessionHostLeaderHandover.cpp
    [[nodiscard]] bool conversationHandingOver(const QString& sessionId) const override;
    [[nodiscard]] bool holdsContext(const QString& sessionId) const override;
    // Refuses a remote request while held, and notes that one arrived.
    [[nodiscard]] std::optional<QJsonObject> remoteRequestRefusal();
    bool updateHeld_{false};
    QElapsedTimer remoteRequest_;
    ManagedTaskBridge* managedTasks_{nullptr};
    ClaudeAccountUsage* claudeAccountUsage_{nullptr};
    void readClaudeAccountUsage(const QJsonObject& request, const QString& clientId,
                                CommandCallback done);
    struct LeaderCheckoutNotice final {
        QString reason;
        bool turnRuns{false};
        // The notice is about a failed fetch.
        bool fetchFailed{false};
        // A failed fetch was told and none worked since, whatever is shown now.
        bool fetchTold{false};
    };
    struct Session final {
        StoredSession stored;
        AgentMutationOrigin mutationOrigin;
        QString pendingProviderTitle;
        bool attachedToProvider{false};
        qint64 providerCompactWindow{0};
        bool startingTurn{false};
        QString privateHistoryThread;
        qint64 submittedContextRevision{0};
        QString prefixCompactionTurn;
        int prefixCompactionReports{0};
        qint64 submittedSourceCursor{0};
        QString submittedExecutionDirectory;
        QHash<QString, qint64> turnContexts;
        // A Stop can arrive while an adapter is still creating its provider-native session.
        // Keep it until that adapter has actually started the prompt and the Stop is sent.
        bool interruptPending{false};
        // This start found the turn cut off and marked it interrupted. A stored
        // "interrupted" alone does not say that: a Stop stores it too.
        bool interruptedAtStart{false};
        // A client's Stop is ending this turn, so its interrupted end says so.
        bool stopRequested{false};
        // Which Stop that is, and how many of its interrupts the provider has not refused.
        quint64 stopId{0};
        int openInterrupts{0};
        // Who asked for that Stop when it was not a client: "leader" (ADR 0114 §11).
        QString stoppedBy;
        // #125: this turn's last answer, and whether the agent asked the user to decide.
        QString lastAnswerText;
        bool decisionRequested{false};
        QJsonObject turnDecision;
        // The words of this turn's question, kept also when it has no choices to send.
        QString turnQuestion;
        bool decisionLaunchPending{false};
        // The provider turn that last completed in the current provider process. A repeated
        // completion for it, or a late turn/started, must not end or restart the turn that runs
        // now. Cleared when the process stops or reloads, since the next one may reuse ids.
        QString completedTurnId;
        // The verified process/context owning these identity caches. Only a fresh epoch ACK
        // after transport closure permits reuse of provider-native turn/item ids.
        QString providerIdentityEpoch;
        // The turn a final provider error ended (Codex `error` with willRetry false), which may
        // never send turn/completed. Its approvals are closed: a later request for it is declined.
        // Cleared with completedTurnId.
        QString failedTurnId;
        // SHA-256 digests of items whose completion is journaled or queued, oldest first and
        // bounded. A stream delta for one of them would be appended to final text. Cleared with
        // completedTurnId, since a new provider process may reuse item ids; an item.started
        // with the same id reopens it.
        QSet<QByteArray> completedItems;
        QList<QByteArray> completedItemOrder;
        // What Codex said its open file changes are, for the approvals that name them by id.
        CodexFileChanges fileChanges;
        QStringList materializedAttachments;
        QStringList stagedAttachmentIds;
        // The provider's latest background task snapshot (tasks.changed, REPLACE semantics).
        QJsonArray backgroundTasks;
        // Worktrees of the repository when a turn started without its own (deleted) checkout;
        // one the turn adds is where the conversation continues.
        QStringList worktreesBeforeTurn;
        // Explicit successful tool activity may select the next turn's default checkout.
        QString workingWorktree;
        qint64 worktreeFollowRevision{0};
        // Set when the stored thread belonged to another provider (an old journal): the next
        // turn starts a fresh thread pointed at the transcript of this provider's history.
        QString handoffFrom;
        // The worktree context the running turn was told, and the last one this provider thread
        // completed a turn with. Kept in memory: a restart only repeats the whole notice.
        QString turnContextKey;
        QString toldContextKey;
        // T-1: the note that points a fresh context of the same provider at the transcript,
        // with the team's briefing; kept, like handoffFrom, until the provider takes a turn.
        QString contextResetNote;
        // A Cursor or Copilot conversation of a team moved to another worktree: its next turn
        // starts a fresh context there unless the team's rules park and resume contexts first
        // (ADR 0142), which return the member to the thread it had in its task's worktree.
        bool contextWorktreePending{false};
        // T-10: what this daemon saw of the native thread: when its last turn ended and the
        // context size its last usage.context named (-1: none since the thread began). Kept
        // in memory; a daemon that has not seen the thread work yet reads both from the
        // journal once, before the first turn its team starts (restoreThreadActivity).
        QDateTime lastTurnEnded;
        qint64 contextTokens{-1};
        bool threadActivityRestored{false};
        // ADR 0139: the lifetime ("1h" or "5m") of the cache Claude's last writing request
        // wrote; when the resting thread compacts (invalid: it does not); whether the turn that
        // runs is that compaction, and whether the last one was.
        QString cacheTtl;
        QDateTime idleCompactionDue;
        QString idleCompactionReviewTask;
        QString compactionSource;
        qint64 turnContextTokens{-1};
        bool nativeCompactedThisTurn{false};
        // A compaction Codex reports twice, as a marker event and as a completed item: the
        // markers of this turn not yet matched by an item (negative: items by a marker).
        int unpairedCompactionMarkers{0};
        // Claude compacted and its sidecar has not yet told a size read after that.
        bool awaitsCompactedSize{false};
        // The item.started of a context compaction that has not ended yet.
        QJsonObject openCompaction;
        qint64 postTurnCompactionCursor{0};
        // The context size of the turn that cursor is for.
        qint64 postTurnContextTokens{-1};
        bool lastTurnCompacted{false};
        // The last session.compact_support this daemon announced for the conversation.
        bool announcedCompactSupport{false};
        // Session handover: the turn that writes the note (0: none), what it said last, and
        // whether it finished, so the old native context is left before anything else starts.
        qint64 handoverTurn{0};
        QString handoverNote;
        bool handoverReady{false};
        // The conversation was read up to its last event when the compaction started, so the
        // compaction's own events are marked read too.
        bool compactionFromSeen{false};
        // Set when the running turn called a FaifoCode browser tool; its end closes the sessions.
        bool browserUsedThisTurn{false};
        // Last `provider.runtime` warning journaled for this session in this daemon.
        QString noticedRuntime;
        // The checkout notice the conversation shows; read back from the journal when first
        // needed, so a restart does not journal it again.
        std::optional<LeaderCheckoutNotice> leaderNotice;
        // Why the leader's checkout stayed behind integration while its turn runs there.
        QString leaderCheckoutUnsynced;
        // Nothing in the checkout is in the way of that update: a later turn makes it.
        bool leaderCheckoutUpdateWaits{false};
        bool leaderCheckoutFollowsOrigin{false};
        // When the user's turn being started arrived, while it is started. Null for turns the
        // team starts.
        QDateTime leaderTurnAsked;
        QDeadlineTimer leaderCheckoutReady{0};
        // `provider.protocol_error` rows already journaled, keyed by method and missing fields.
        QSet<QString> reportedProtocolErrors;
        // An assistant.delta or command.output_delta not journaled yet; its `delta` grows until
        // another event, another item, the size cap or the flush timer journals it.
        QString pendingDeltaType;
        QJsonObject pendingDelta;
        struct DeferredJournalEvent final {
            QString type;
            QJsonObject payload;
            qsizetype bytes{0};
        };
        QList<DeferredJournalEvent> deferredJournal;
        qsizetype deferredJournalBytes{0};
        QDeadlineTimer journalRetryAt{0};
        QString lastJournalError;
        bool journalBufferFullReported{false};
    };
    // The session's background_task_summary: from the managed snapshot when it has one, else
    // from the provider-reported rows.
    [[nodiscard]] QJsonObject ownerTaskSummary(const Session& session,
                                               const QJsonObject& taskSnapshot) const;
    void prepareManagedTaskOrigin(Session& session, const QJsonObject& options);
    [[nodiscard]] bool isManagedTaskEpoch(const Session& session, const QString& epoch) const;
    bool acknowledgeManagedTaskOrigin(Session& session, const QString& epoch,
                                      const QJsonObject& result);

    [[nodiscard]] QJsonObject listSessions(const QJsonObject& payload) const;
    [[nodiscard]] QJsonObject storageRetention(const QString& type, const QJsonObject& payload);
    [[nodiscard]] QJsonObject storageSize(const QString& type, const QJsonObject& payload);
    [[nodiscard]] QJsonObject storageOptions(const QString& type, const QJsonObject& payload);
    // Warning, over-limit and low-disk state for the sidebar and remote clients (ADR 0108).
    [[nodiscard]] QJsonObject storageStatus() const;
    static constexpr qint64 lowDiskBytes = 5'000'000'000LL;
    JournalStorageJobs& storageJobs();
    std::unique_ptr<JournalStorageJobs> storageJobs_;
    QJsonObject workspaceCatalog(const QString& type, const QJsonObject& payload);
    void workspaceRepositoryRemoval(const QString& type, const QJsonObject& payload,
                                    CommandCallback done);
    // The machine owner's git.* operations (ADR 0144); the caller has checked the client is local.
    void ownerGitCommand(const QString& type, const QJsonObject& payload, CommandCallback done,
                         quint64 connection, std::chrono::steady_clock::time_point arrived);
    // The same for fs.find_bundles, fs.list_bundle and fs.read_bundle.
    void ownerAtlasCommand(const QString& type, const QJsonObject& payload, CommandCallback done);
    void ownerWorktreeCommand(const QString& type, const QJsonObject& payload, CommandCallback done,
                              quint64 connection, std::chrono::steady_clock::time_point arrived);
    QJsonObject workspaceRepositoryRemovalPlan(bool preview, const QString& repository,
                                               const QString& confirmedPlan,
                                               QList<team_git::Checkout>& checkouts);
    void removeWorkspaceWorktrees(const QString& repository, QList<team_git::Checkout> checkouts,
                                  QJsonObject result, CommandCallback done);
    [[nodiscard]] bool workspaceWorktreeRemovalPending(const QString& path) const;
    [[nodiscard]] bool restoreRemovedWorkspace(const QString& repository, const QString& worktree);
    void restoreWorkspaceForConversation(const StoredSession& session);
    [[nodiscard]] QJsonObject eventsAfter(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject transcriptPage(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject activityGroupPage(const QJsonObject& request) const;

  public:
    [[nodiscard]] QJsonObject activitySummaryEvent(const QJsonObject& event) const {
        return journal_->activitySummaryEvent(event);
    }
    [[nodiscard]] QJsonArray activitySummaryEvents(const QJsonArray& events) const {
        return journal_->activitySummaryEvents(events);
    }

  private:
    [[nodiscard]] QJsonObject transcriptWindow(const QJsonObject& request,
                                               bool bindCurrentProjection, bool localClient) const;
    [[nodiscard]] QJsonObject transcriptLargeEvent(const QJsonObject& request) const;
    // session.output.read / session.media.read: bounded reads a phone asks for on demand.
    [[nodiscard]] QJsonObject ephemeralRead(const QJsonObject& request);
    // session.media.read for a caller that can wait: the preview is made off the main thread.
    void mediaReadDeferred(const QJsonObject& request, CommandCallback done);
    [[nodiscard]] QJsonObject pendingApprovals(const QJsonObject& request, bool localClient) const;
    // A local client may hand the provider images by path; a remote one (the phone) stages them
    // as attachments first, since it cannot see the Mac's files and must not name them.
    // `agentOrigin` (ADR 0027) marks a turn an agent message started.
    [[nodiscard]] QJsonObject startTurn(const QJsonObject& request, bool localClient = true,
                                        const QJsonObject& agentOrigin = {},
                                        const QJsonObject& ownerDecision = {});
    void recordWorktreeActivity(Session& session, const QString& type, const QJsonObject& payload,
                                qint64 cursor);
    void processDeletionWork();
    // Several deletions close together share one run.
    void scheduleDeletionWork();
    bool deletionWorkScheduled_{false};
    [[nodiscard]] QJsonObject prepareSession(const QJsonObject& request);
    [[nodiscard]] QJsonObject cancelPreparedSession(const QJsonObject& request);
    [[nodiscard]] QJsonObject authorizePreparation(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject checkedAttachmentSession(const QJsonObject& request,
                                                       Session** session);
    void expirePreparedSessions();
    // Drives bounded passes over deleted sessions' remaining history (ADR 0093).
    void scheduleHistoryPurge(int delayMs);
    void purgeDeletedHistory();
    void purgeCutHistory();
    bool dropCutFiles(const HistoryCut& cut);
    // Deletes one provider thread nothing uses any more; `done` removes its work.
    void cleanUpThread(const QString& provider, const QString& threadId, QSet<QString>* inFlight,
                       std::function<void()> done);
    bool historyPurgeScheduled_{false};
    // Retention runs once after a drain, not after every deletion.
    bool retentionAfterPurge_{false};
    // Drives bounded passes indexing activity behind older history (ADR 0097).
    void scheduleActivityBackfill(int delayMs);
    void backfillActivity();
    bool activityBackfillScheduled_{false};
    // Every stored conversation and the provider threads it refers to.
    using ThreadOwnership = QList<QPair<QString, QJsonArray>>;
    [[nodiscard]] std::optional<ThreadOwnership> readThreadOwnership() const;
    [[nodiscard]] static std::optional<QJsonArray>
    providerCleanupTargets(const StoredSession& session, const ThreadOwnership& retained);
    QSet<QString> providerCleanupInFlight_;
    // Threads of cut conversations, with their own slots: deleted conversations waiting on a
    // provider never take them.
    QSet<QString> historyCutThreadsInFlight_;
    int providerCleanupTimeoutMs_{60'000};
    int teamDeletionTimeoutMs_{30'000};
    QSet<QString> closingSessions_; // T-69: members of a team being deleted
    // Steer images stored but not yet named by a journalled event, by command.
    QHash<QString, std::pair<QString, QJsonArray>> unjournalledImages_;
    qint64 deletionWorkCursor_{0};
    qint64 historyCutThreadCursor_{0};
    HistoryCutPosition historyCutPosition_;
    // Failed passes since the last one that worked; bounds the immediate retries to one round.
    int historyCutFailures_{0};
    void continueAfterFailedCut();
    [[nodiscard]] QJsonObject resolveResource(const QJsonObject& request);
    [[nodiscard]] QString worktreeCatalogRoot(const Session& session) const;
    // What worktreeCatalogRoot stores for an existing checkout, without git on this thread: a
    // turn start then holds up no other conversation's events (T-28).
    void rememberRepositoryIdentity(const QString& worktree);
    // Read-only filesystem identity at creation; empty is confirmed no-repo, nullopt unknown.
    [[nodiscard]] std::optional<QString>
    sidebarRepositoryAtCreation(const QString& path) const override;
    [[nodiscard]] QJsonObject sessionWorktrees(const QJsonObject& request);
    // What session.worktrees asks git, read without the journal so a deferred request reads
    // it on worktreeListingReads_ and the listing holds up no other command or event.
    struct WorktreeListing final {
        QString sessionWorktree;
        QString recordedRoot;
        QString requested;
        bool sessionExists{false};
        // The git common directory of the conversation's checkout, when it exists.
        QString sessionCommon;
        // worktreeCatalogRoot's answer, and the common directory of that root.
        QString sessionCatalogRoot;
        QString sessionCatalogCommon;
        // The repository listed: the requested one, or the conversation's.
        QString catalogRoot;
        QString catalogCommon;
        QJsonArray entries;
    };
    [[nodiscard]] static WorktreeListing readWorktreeListing(const QString& sessionWorktree,
                                                             const QString& recordedRoot,
                                                             const QString& requested);
    [[nodiscard]] QJsonObject worktreePage(Session& current, const QJsonObject& payload,
                                           const WorktreeListing& listing);
    void sessionWorktreesDeferred(const QJsonObject& request, const QString& clientId,
                                  CommandCallback done);
    // Set only while handleCommand answers a deferred session.worktrees that read it.
    const WorktreeListing* prefetchedWorktreeListing_{nullptr};
    // The checkouts recordWorktreeActivity matches a tool call's paths against, read from
    // Git's files so a provider event never waits for a git process.
    WorktreePathCache worktreePaths_;
    [[nodiscard]] QString leaderIntegrationBranch(const teams::Team& team) const override;
    [[nodiscard]] const teams::Team* leaderIntegrationTeam(const QString& sessionId) const;
    // The team decision a leader's request_user_decision shows, with its team; in
    // SessionHostAwaiting.cpp.
    [[nodiscard]] const teams::Decision* leaderTeamDecision(const QString& sessionId,
                                                            const QString& decisionId,
                                                            const teams::Team** team) const;
    [[nodiscard]] QJsonObject teamDecisionReceipt(const QString& sessionId,
                                                  const QJsonObject& request) const;
    [[nodiscard]] bool teamDecisionOpen(const QString& sessionId, const QJsonObject& request) const;
    [[nodiscard]] QJsonObject answerTeamDecision(const Session& session, const QJsonObject& request,
                                                 const QString& choiceId);
    // Empty when the leader's turn may start. `team_checkout_preparing` while Git works; the
    // callers in leaderCheckoutWaiters_ get the outcome.
    // `turnWaits`: a turn, not only the checkout's own upkeep, asks for it.
    [[nodiscard]] QJsonObject prepareLeaderIntegrationCheckout(Session& session,
                                                               bool turnWaits = true);
    // One preparation and the scope it was asked for.
    struct LeaderPreparation;
    void runLeaderPreparation(const LeaderPreparation& preparation, bool checkoutExists);
    void finishLeaderPreparation(const LeaderPreparation& preparation,
                                 const team_git::LeaderCheckout& ready);
    // Fetches the leader's integration branch in the background, also while its turn runs: only
    // remote-tracking refs move, and the checkout follows once the leader is idle.
    // `again`: a fetch already running is followed by another one.
    void fetchLeaderIntegration(const QString& sessionId, bool again = false);
    void finishLeaderFetch(const QString& key, const teams::Team& scope);
    void syncLeaderIntegration(const QString& sessionId);
    [[nodiscard]] static bool leaderBusy(const Session& session);
    [[nodiscard]] bool leaderCheckoutMatches(const Session& session, const teams::Team& team) const;
    // The branch the leader's turn runs on: a Planning round's, the open plan's, or its copy of
    // the integration branch.
    [[nodiscard]] static QString leaderCheckoutBranch(const teams::Team& team);
    void refreshLeaderIntegrationCheckout(const QString& sessionId);
    // Where a turn runs.
    [[nodiscard]] QSet<QString> busyIntegrationCheckouts() const;
    // Where a turn or a managed job runs: their files stay as they are. A job does not hold a
    // turn back, so it does not make a leader busy.
    [[nodiscard]] QSet<QString> checkoutsInUse() const;
    // The same for Git that moves a checkout later, on another thread: turns and jobs that start
    // while it is held are added to it.
    [[nodiscard]] std::shared_ptr<const CheckoutUse> checkoutUse();
    // Asked by a turn or job right before it starts in `directory`, whose checkout then stays as
    // it is. True when Git is moving that checkout now: `start` is called once it is done.
    [[nodiscard]] bool waitForCheckoutMove(const QString& directory, std::function<void()> start);
    QList<std::weak_ptr<const CheckoutUse>> checkoutUses_;
    void startLeaderTurnDeferred(const QJsonObject& request, const QString& clientId,
                                 CommandCallback done);
    // Journals why the checkout stayed behind, if somebody has to know: what passes by itself is
    // journaled only when it refuses a turn, or once for a remote a turn could not fetch.
    [[nodiscard]] LeaderCheckoutNotice& shownLeaderNotice(Session& session) const;
    void noteLeaderCheckoutResult(Session& session, const QString& notice,
                                  team_git::CheckoutDelay delay, bool turnWaits,
                                  bool turnRuns = false);
    // The text a leader's turn gets when its checkout was not updated; empty otherwise.
    [[nodiscard]] QString leaderCheckoutNote(const Session& session) const;
    // What the daemon tells the provider about this turn: its worktree, and for a leader the
    // state of planning and of its checkout (SessionHostTurnContext.cpp).
    void appendTurnContext(Session& session, QJsonArray& input, const QString& directory,
                           bool worktreeMissing) const;
    static void noteTurnContextTold(Session& session, const QJsonObject& completion);
    // The images of a Codex leader's message, unless the sender chose a detail: `high` for one
    // whose stored original (`storedImages`, by the path the provider reads) can be opened
    // again, with where to open it when it loses pixels, and `original` for any other.
    void prepareLeaderImages(const Session& session, QJsonArray& input,
                             const QHash<QString, QJsonObject>& storedImages) const;
    void cleanUnusedLeaderCheckouts();
    struct LeaderCheckoutWaiter final {
        CommandCallback done;
        // When the user asked for the turn that waits. Null for any other work.
        QDateTime asked;
    };
    QHash<QString, QList<LeaderCheckoutWaiter>> leaderCheckoutWaiters_;
    // Preparations a turn waits for. Any other one retries while the repository is busy.
    QSet<QString> leaderTurnsWaiting_;
    QHash<QString, QPointer<QTimer>> leaderCheckoutRetries_;
    // Updates no turn waited for when they were queued: a turn that comes runs its own at once.
    QHash<QString, std::function<void()>> leaderSyncsQueued_;
    QSet<QString> unusedLeaderCheckouts_;
    [[nodiscard]] QJsonObject switchWorktree(const QJsonObject& request);
    // What git says about a switch's target; read on any thread.
    struct WorktreeFacts final {
        bool repository{false};
        bool registered{false};
        QString branch;
    };
    [[nodiscard]] static WorktreeFacts worktreeFacts(const QString& target);
    // The checks of a switch that need no git. Empty when it may go on, with the target.
    [[nodiscard]] QJsonObject switchRefusal(const QJsonObject& request, Session** session,
                                            QString* target);
    [[nodiscard]] QJsonObject finishSwitch(Session& session, const QString& target,
                                           const WorktreeFacts& facts, const QString& messageId);
    [[nodiscard]] QJsonObject pointRequest(const QString& sessionId, const QString& worktree) const;
    // Where a turn runs: the conversation's worktree, or after it was deleted the repository's
    // primary worktree (else the nearest surviving parent folder).
    [[nodiscard]] QString executionDirectory(const Session& session) const;
    void noteWorktreesBeforeTurn(Session& session);
    // Follows an explicitly used checkout, or a replacement of a deleted checkout, after a turn.
    void followRecreatedWorktree(Session& session);
    [[nodiscard]] QJsonObject moveSessionWorktree(Session& session, const QString& target,
                                                  const QString& messageId,
                                                  const std::optional<QString>& branch = {});
    [[nodiscard]] QJsonObject renameSession(const QJsonObject& request);
    [[nodiscard]] QJsonObject markSessionSeen(const QJsonObject& request);
    [[nodiscard]] QJsonObject setSessionArchived(const QJsonObject& request);
    [[nodiscard]] QJsonObject setSessionTags(const QJsonObject& request);
    // #429, in SessionHostTags.cpp: the labels this Mac offers.
    [[nodiscard]] QJsonObject tagCatalog();
    [[nodiscard]] QJsonObject setTagCatalog(const QJsonObject& request);
    // #125 "Waiting for you", in SessionHostAwaiting.cpp: Mark as done, and the turn's
    // events that set or clear it.
    [[nodiscard]] QJsonObject markSessionDone(const QJsonObject& request);
    [[nodiscard]] QJsonObject answerUserDecision(const QJsonObject& request,
                                                 bool localClient = true);
    [[nodiscard]] QJsonObject activeUserDecision(const Session& session) const;
    // What session.list says a waiting conversation asks (session.open_question/1).
    [[nodiscard]] QJsonObject openQuestion(const Session& session) const;
    void noteAwaitingReply(Session& session, const QString& type, const QJsonObject& payload);
    void setAwaitingReply(Session& session, bool awaiting);
    [[nodiscard]] static bool endsWaitingForUser(const Session& session);
    // A caller deleting several conversations in one turn reads `ownership` once and passes it to
    // each deletion, which takes the deleted conversation out of it.
    [[nodiscard]] QJsonObject deleteSession(const QJsonObject& request,
                                            ThreadOwnership* ownership = nullptr);
    // With `outcome`, returns an empty object and answers through it once the provider has
    // replied; without it, answers "accepted" as soon as the text is handed to the provider.
    // Steering takes images the same way startTurn does.
    [[nodiscard]] QJsonObject steer(const QJsonObject& request, CommandCallback outcome = {},
                                    bool localClient = true, const QJsonObject& agentOrigin = {});
    [[nodiscard]] QJsonObject interrupt(const QJsonObject& request);
    // ADR 0114 §11 (SessionHostTeamInterrupt.cpp): team_member_interrupt of the leader.
    [[nodiscard]] QJsonObject teamMemberInterrupt(const QString& leaderSession,
                                                  const QJsonObject& payload);
    // The answer to one turn/interrupt of the session's Stop. Once the provider refused every
    // interrupt of that Stop, the turn is running again.
    [[nodiscard]] ProviderAdapter::Callback interruptReply(Session& session);
    void endRefusedStop(Session& session);
    // Sends the Stop that was kept while the turn was starting, for whoever asked for it.
    void sendKeptStop(Session& session);
    // A turn.completed payload; it takes the session's pending Stop and carries the work report
    // the turn ended with (ADR 0106).
    [[nodiscard]] QJsonObject turnCompletion(Session& session, const QString& status);
    [[nodiscard]] QJsonObject resolveApproval(const QJsonObject& request);
    [[nodiscard]] QJsonObject applyConfiguration(const QJsonObject& request, bool localClient);
    [[nodiscard]] QJsonObject applyExecutionPolicy(const QJsonObject& request);
    [[nodiscard]] QJsonObject applyMode(const QJsonObject& request);
    [[nodiscard]] QJsonObject beginAttachment(const QJsonObject& request);
    [[nodiscard]] QJsonObject appendAttachmentChunk(const QJsonObject& request);
    [[nodiscard]] QJsonObject commitAttachment(const QJsonObject& request);
    [[nodiscard]] QJsonObject cancelAttachment(const QJsonObject& request);
    [[nodiscard]] QJsonObject acknowledge(const QJsonObject& request, const QString& clientId);
    [[nodiscard]] QJsonObject heldAgentMessages(const QJsonObject& request, bool release);
    // ADR 0067: the conversation's reviewer, read or replaced by a local client.
    [[nodiscard]] QJsonObject conversationReviewer(const QJsonObject& request, bool apply);
    [[nodiscard]] QJsonObject reviewerJson(const QString& sessionId) const;
    QString startReviewerConversation(const Session& working, const QString& provider,
                                      QString* error);
    // ADR 0114, in SessionHostTeams.cpp.
    [[nodiscard]] bool canResumePlanningMerge(qint64 teamId) const override;
    [[nodiscard]] bool planMergeRunning(qint64 teamId) const override;
    [[nodiscard]] std::optional<teams::TeamConversation>
    teamConversation(const QString& sessionId) const override;
    [[nodiscard]] std::optional<teams::TeamConversation>
    conversationByNumber(const QString& number) const override;
    [[nodiscard]] QString conversationRepository(const QString& sessionId) const override;
    [[nodiscard]] bool onTeam(const QString& sessionId) const override;
    [[nodiscard]] bool teamLimitsMessage(const AgentMessageRecord& message) const override;
    [[nodiscard]] bool teamDeliveryAllowed(const AgentMessageRecord& message) const override;
    bool refreshTeamDigest(AgentMessageRecord& message) const override;
    void teamDigestDelivered(const AgentMessageRecord& message) override;
    bool deliversDigestThroughBroker() const override { return true; }
    [[nodiscard]] bool managedPlanningAssignment(const AgentMessageRecord& message) const override;
    [[nodiscard]] bool
    teamAssignmentWaitsForCheckout(const AgentMessageRecord& message) const override;
    [[nodiscard]] bool teamAssignmentWaitsForLane(const AgentMessageRecord& message) const override;
    void checkTeamAssignmentBranch(const AgentMessageRecord& message,
                                   std::function<void(bool)> done) override;
    [[nodiscard]] const teams::Task* planningDeliveryTask(const AgentMessageRecord& message) const;
    QString takeTeamTurn(const QString& sessionId) override;
    QStringList teamMessagesForTurn(const QString& sessionId) override;
    [[nodiscard]] qint64 leaderHoldMs(const AgentMessageRecord& message) const override;
    void leaderMessagesHeld(const QString& sessionId) override;
    std::optional<teams::TaskWorktree>
    createTaskWorktree(const teams::Team& team, const teams::Task& task, QString* error) override;
    [[nodiscard]] teams::RepositoryCheck
    checkRepository(const QString& path, const QString& integrationBranch) const override;
    void switchPlanningRepository(qint64 teamId, const QString& actor, QJsonObject payload,
                                  CommandCallback done, bool preview = false);
    [[nodiscard]] std::optional<bool> branchTaken(const QString& repository,
                                                  const QString& branch) const override;
    QString pointConversationAt(const QString& sessionId, const QString& worktree) override;
    void askPointConversationAt(const QString& sessionId, const QString& worktree,
                                teams::PointDone done,
                                std::function<bool()> canSwitch = {}) override;
    [[nodiscard]] bool worktreeExists(const QString& worktree) const override;
    [[nodiscard]] std::optional<bool> hasUncommittedWork(const QString& worktree) const override;
    void askTasks(const teams::Team& team, const QList<teams::Task>& tasks,
                  teams::TaskQuestion question, teams::TaskFactsDone done) override;
    TeamPullRequestStreams* githubStreams();
    void watchPullRequests(const teams::Team& team) override;
    void pullRequestOriginsRead(qint64 teamId, const QHash<QString, QString>& origins);
    void askPullRequests(const teams::Team& team, const QStringList& urls,
                         teams::PullRequestsDone done) override;
    void askPullRequestLinks(const teams::Team& team, const QList<teams::Task>& tasks,
                             teams::PullRequestLinksDone done) override;
    void askPostReviewComment(const teams::Team& team, const teams::Task& task, const QString& body,
                              teams::ReviewCommentDone done) override;
    void askDiff(const teams::Team& team, const teams::Task& task,
                 teams::TaskDiffDone done) override;
    void askWorktree(const teams::Team& team, const teams::Task& task,
                     teams::WorktreeDone done) override;
    void askHandoff(const teams::Team& team, const teams::Task& task,
                    teams::HandoffDone done) override;
    // ADR 0114 §10 (SessionHostTeamStorage.cpp): the disk under a team's worktrees and the
    // removal of a done task's worktree, for the desktop's team.storage.get and
    // team.worktree.remove.
    void askStorage(const QString& volumePath, const QStringList& worktrees,
                    teams::StorageDone done) override;
    void askRemoveWorktree(const QString& repository, const QString& worktree,
                           teams::RemovalDone done) override;
    [[nodiscard]] QString cleanupWorktreeIdentity(const QString& path) const override;
    void askCheckouts(const teams::Team& team, const QList<teams::Task>& tasks,
                      teams::CheckoutFactsDone done) override;
    // ADR 0140 (SessionHostTaskPlaces.cpp): the folders of a team task and their removal.
    teams::places::Made makeTaskPlaces(const QString& repository, const QString& name,
                                       const QString& marker) override;
    [[nodiscard]] teams::places::Identity placeIdentity(const QString& path) const override;
    [[nodiscard]] bool isTaskPlace(const QString& path, const teams::places::Identity& identity,
                                   const QString& marker) const override;
    void askRemovePlaces(const teams::places::Request& request,
                         teams::places::Removed done) override;
    void askFreeSpace(const QStringList& paths, bool simulators,
                      teams::places::FreeSpace done) override;
    void askRemoveVerifiedWorktree(const QString& repository, const QString& worktree,
                                   const QJsonObject& request, teams::RemovalDone done) override;
    void schedulesDeleted(const QList<ScheduleRecord>& schedules) override;
    void schedulesChanged() override;
    void scheduledTeamMayStart(qint64 teamId) override;
    [[nodiscard]] QString conversationRunningIn(const QString& path) const override;
    [[nodiscard]] QList<teams::FolderConversation>
    conversationsIn(const QString& path) const override;
    [[nodiscard]] QString busyWith(const Session& session) const;
    // Ends the idle Codex and ACP processes FaifoCode started for `folder`, also those of
    // conversations that work elsewhere now. `done` gets why one stays, or an empty text.
    void closeIdleTransportsIn(const QString& folder, std::function<void(const QString&)> done);
    void removeTeamWorktree(const QString& repository, const QString& worktree,
                            const QJsonObject& verified, teams::RemovalDone done);
    void teamStorageCommand(const QJsonObject& request, CommandCallback done);
    // T-69 (SessionHostTeamWorktrees.cpp).
    struct LeftWorktree {
        QString path; // canonical
        QString repository;
        QString branch;
        QString taskId; // empty: a member's own worktree
        QString taskState;
        QString title;        // the task's, else the member conversation's
        QStringList workers;  // the task's owners and reviewers
        QStringList sessions; // member conversations that work in it
        QString blocked;      // why nothing may remove it now, or empty
    };
    [[nodiscard]] QList<LeftWorktree> leftWorktrees(qint64 teamId) const;
    void teamWorktreesCommand(qint64 teamId, bool forRefresh, CommandCallback done);
    // T-69 (SessionHostTeamDeletion.cpp).
    struct TeamDeletion;
    void removeSelectedWorktrees(const std::shared_ptr<TeamDeletion>& deletion);
    void deleteTeamWithConversations(const QJsonObject& request, CommandCallback done);
    void stopForDeletion(const std::shared_ptr<TeamDeletion>& deletion, const QString& sessionId);
    void awaitTeamStopped(const std::shared_ptr<TeamDeletion>& deletion);
    void finishTeamDeletion(const std::shared_ptr<TeamDeletion>& deletion);
    [[nodiscard]] QString deletionBlocker(const Session& session) const;
    [[nodiscard]] QJsonObject
    deleteTeamConversations(const QList<QPair<QString, qint64>>& conversations);
    void resumeTeamConversationDeletions();
    [[nodiscard]] std::optional<QJsonObject> teamClosingRefusal(const QString& type,
                                                                const QJsonObject& payload) const;
    [[nodiscard]] QString taskCommit(const teams::Team& team,
                                     const teams::Task& task) const override;
    [[nodiscard]] std::optional<QString>
    completionRepository(const teams::Team& team, const teams::Task& task) const override;
    [[nodiscard]] std::optional<bool> branchExists(const teams::Team& team,
                                                   const teams::Task& task) const override;
    [[nodiscard]] std::optional<QString> ownHead(const teams::Team& team,
                                                 const teams::Task& task) const override;
    [[nodiscard]] std::optional<teams::TaskDiff> taskDiff(const teams::Team& team,
                                                          const teams::Task& task) const override;
    [[nodiscard]] std::optional<bool> isMerged(const teams::Team& team,
                                               const teams::Task& task) const override;
    [[nodiscard]] std::optional<review_integrity::Scope>
    teamReviewScope(const QString& reviewerSession, const QString& requestId) const override;
    void teamReviewTampered(const QString& reviewerSession, const AgentMessageRecord& request,
                            const QJsonArray& changes) override;
    void teamRequestFinished(const QString& sessionId, const AgentMessageRecord& request,
                             const QString& text, const QString& failure) override;
    void agentMessageFailed(const AgentMessageRecord& message, const QString& reason) override;
    void prepareAssignment(const teams::TeamMessage& message,
                           std::function<void(const QString&)> done) override;
    QString postTeamMessage(const teams::TeamMessage& message) override;
    [[nodiscard]] bool teamMessagePosted(const QString& id) const override;
    [[nodiscard]] bool teamMessagePending(const QString& id) const override;
    void retryPendingTeamDelivery(const QString& sessionId) override;
    [[nodiscard]] QJsonObject teamMembership(const QString& sessionId) const override;
    [[nodiscard]] QString memberNumber(const QString& sessionId) const;
    [[nodiscard]] QString teamRoleNumber(const QString& sessionId,
                                         const QString& role) const override;
    QJsonObject teamOperation(const QString& sessionId, const QString& operation,
                              const QJsonObject& payload) override;
    QJsonObject teamDecisionOperation(const QString& sessionId, const QString& operation,
                                      const QJsonObject& payload);
    QJsonObject teamRoutingOperation(const QString& sessionId, const QString& operation,
                                     const QJsonObject& payload);
    void prepareTeamRouting(const QString& sessionId, const QJsonObject& payload,
                            std::function<void()> then);
    [[nodiscard]] std::optional<teams::risk::VerifiedEvidence>
    routingEvidence(const teams::Team& team, const teams::Task& task,
                    const QString& id) const override;
    teams::RoutingEvidence routingEvidence_;
    QHash<QString, QJsonObject> routingReplies_;
    void prepareTeamCleanup(const QString& sessionId, const QJsonObject& payload,
                            std::function<void()> then);
    // Set only while the broker reads it.
    QJsonObject cleanupReply_;
    int routingVerifications_{0};
    [[nodiscard]] agent_messaging::TeamRoleContext teamContextFor(const QString& sessionId) const;
    void noteInConversation(const QString& sessionId, const QJsonObject& note) override;
    void releaseTeamHeldMessages(const QStringList& sessionIds) override;
    void holdTeamDelivery(const QString& sessionId, bool hold) override;
    void leaderHoldsChanged(const QString& leaderSession) override;
    [[nodiscard]] std::optional<teams::LeaderWaiting>
    messagesWaitingForLeader(const QString& leaderSession) const override;
    [[nodiscard]] QString repositoryOf(const QString& worktreePath) const;
    [[nodiscard]] bool repositoryKnown(const QString& worktreePath) const;
    void noteRepository(const QString& worktreePath, const QString& repository) const;
    void learnRepositories(const QStringList& paths, std::function<void()> then);
    [[nodiscard]] QStringList teamCommandPaths(const QJsonObject& payload) const;
    void startTeams();
    // Reads the teams and gives back the member name to members an agent message titled.
    void loadTeams();
    [[nodiscard]] QJsonObject teamCommand(const QString& type, const QJsonObject& request);
    // ADR 2026-12-28 (SessionHostTeamRefresh.cpp).
    // `present` turns the answer of a refresh that ran into the one the sender reads. It is
    // stored with the refresh, so a command delivered again gets the same form.
    using RefreshPresenter =
        std::function<QJsonObject(const teams::Team& team, const QJsonObject& answer)>;
    // teams.refresh_worktrees/1 (SessionHostTeamRefreshWorktrees.cpp).
    struct RefreshRun;
    void refreshTeamRemovingWorktrees(const QJsonObject& request, CommandCallback done);
    [[nodiscard]] QList<LeftWorktree> refreshWorktrees(qint64 teamId) const;
    void removeForRefresh(const std::shared_ptr<RefreshRun>& run);
    void finishRefreshRun(const std::shared_ptr<RefreshRun>& run);
    QHash<qint64, std::shared_ptr<RefreshRun>> refreshRuns_;
    [[nodiscard]] QJsonObject refreshRefusal(const QJsonObject& payload) const;
    [[nodiscard]] QJsonObject
    refreshFailure(qint64 teamId, const teams::TeamCoordinator::Refreshed& refreshed) const;
    [[nodiscard]] QJsonObject refreshTeam(const QString& messageId, const QJsonObject& payload,
                                          const RefreshPresenter& present = {});
    [[nodiscard]] QJsonObject teamRoundsCommand(const QString& type, const QJsonObject& payload);
    void closeMemberContext(const QString& sessionId, bool historyDeleted, const QString& reason,
                            qint64 round = 0);
    // ADR 0126, in SessionHostSchedules.cpp. Parses with the shared schedule contract,
    // then reads and writes LocalJournal. schedule.runNow calls the runner.
    [[nodiscard]] QJsonObject scheduleCommand(const QString& type, const QJsonObject& request);
    void startScheduleRunner();
    void stopScheduleRunner();
    void noteSchedulesChanged();
    void noteScheduleClockChanged();
    void noteScheduleTurnEnded(const QString& sessionId, bool succeeded, const QString& errorCode,
                               const QString& errorMessage);
    [[nodiscard]] QJsonObject runScheduleNow(const QString& id);
    friend class HostScheduleRuntime;
    struct ScheduleEngine;
    ScheduleEngine* scheduleEngine_{nullptr};
    void publishScheduleChange(const QString& change, const ScheduleRecord& record);
    void publishDisabledSessionSchedules(const QString& sessionId);
    [[nodiscard]] QJsonObject teamTaskCommand(const QString& type, const QJsonObject& request);
    // Has the git a task command will ask for read off the event loop, then calls `then`,
    // where the command runs as always: a client's request, and a member's team_task_* tool.
    void prepareTeamTask(const QJsonObject& request, std::function<void()> then);
    void prepareTeamOperation(const QString& sessionId, const QString& operation,
                              const QJsonObject& payload, std::function<void()> then);
    void writePlanningArtifact(const QString& sessionId, qint64 generation,
                               const QJsonObject& payload, CommandCallback done);
    void dispatchApprovedSdd(qint64 teamId);
    void sddHandoff(qint64 teamId, const QString& actor, qint64 generation,
                    const QJsonObject& payload, CommandCallback done);
    void recoverSddPlanning(const QJsonObject& payload, bool confirming, CommandCallback done);
    void prepareSddArchive(qint64 teamId, const QString& taskId, CommandCallback done);
    void sddPlanningTool(const QString& sessionId, qint64 generation, const QString& action,
                         const QJsonObject& payload, CommandCallback done);
    void planningTool(const QString& sessionId, qint64 generation, const QString& action,
                      const QJsonObject& payload, CommandCallback done);
    void finalizePlanning(qint64 teamId, const QJsonObject& payload, CommandCallback done);
    void applyPlanningMergePreflight(const teams::Team& scope,
                                     const teams::planning::Round& snapshot,
                                     const teams::planning::PullRequest& fact,
                                     CommandCallback done);
    void readDesktopPlan(qint64 teamId, const QJsonObject& payload, CommandCallback done);
    void teamPlanDocument(qint64 teamId, const QString& actor, bool write,
                          const QJsonObject& payload, CommandCallback done);
    QSet<qint64> planningOperations_;
    QSet<qint64> planningRepositorySwitches_;
    std::shared_ptr<std::atomic_int> worktreesBeingAdded_ = std::make_shared<std::atomic_int>(0);
    // The member a leader names by its conversation number; empty when it is not on the team.
    [[nodiscard]] QString teamMemberByNumber(const teams::Team& team, const QString& number) const;
    [[nodiscard]] QJsonObject createTeam(const QJsonObject& payload);
    // SessionHostTeamMembers.cpp: team.member.add, one member or (T-4) several developers.
    [[nodiscard]] QJsonObject addTeamMembers(qint64 teamId, const QJsonObject& payload);
    // T-2 (SessionHostTeamProvider.cpp): team.provider.set, and the three steps of startTurn
    // that apply a member's pending switch through the provider handoff. Nothing in the team
    // changes until the turn is accepted, so a refused start_turn keeps the switch pending.
    // takeTeamProviderSwitch runs once the session may take a turn, before the turn picks its
    // adapter: it points `options` at a switch that applies, or says why one no longer does.
    // applyTeamProviderSwitch runs after the turn captured the settings it compares: the
    // model, effort and a reviewer's policy follow the switch, so the turn reports them as
    // changed. finishTeamProviderSwitch runs once the turn was accepted.
    struct TeamProviderSwitch {
        std::optional<teams::ProviderSwitch> applies;
        // Why a pending switch no longer applies; the member stays where it is.
        QString dropped;
        // T-59: the turn names another agent than both, the user's newer choice; `refused`
        // says why the member cannot take it.
        bool chosen{false};
        QJsonObject refused;
        // T-3: the execution policy the team's Full access gives this member's conversation.
        QString policy;
    };
    [[nodiscard]] QJsonObject setTeamProvider(const QJsonObject& payload);
    [[nodiscard]] TeamProviderSwitch takeTeamProviderSwitch(const Session& session,
                                                            QJsonObject& options) const;
    void applyTeamProviderSwitch(Session& session, const TeamProviderSwitch& change) const;
    void finishTeamProviderSwitch(Session& session, const TeamProviderSwitch& change);
    // Why `provider` cannot take a turn now, as {error_code, error_message}; empty when it can.
    [[nodiscard]] QJsonObject providerNotReady(const QString& provider) const;
    // Why `session` (a member with `role`) cannot move to `provider`, as {error_code, reason};
    // empty when it can.
    [[nodiscard]] QJsonObject providerSwitchBlocker(const Session& session, const QString& role,
                                                    const QString& provider,
                                                    const QString& teamPolicy) const;
    // ADR 0116, in SessionHostTeamsRemote.cpp: the local answer of a phone's team command,
    // for the phone.
    [[nodiscard]] QJsonObject remoteTeamAnswer(const QString& type, const QJsonObject& request,
                                               const teams::remote::Ids& ids);
    // A member conversation that has not had a turn yet. Returns its id, or empty with
    // `problem` set.
    QString createMemberConversation(const QString& worktree, const QString& provider,
                                     const QString& model, const QString& effort,
                                     const QString& title, QString* problem,
                                     const QString& executionPolicy = {},
                                     const QString& reservedSessionId = {});
    void discardMemberConversation(const QString& sessionId);
    // Copies the source history in bounded event-loop passes (ADR 0094), then answers.
    struct PendingFork;
    // ADR 0143: a managed fork's job title, checkout and policy; empty ones are the source's.
    struct ForkOptions final {
        QString forkId, title, worktreePath, executionPolicy;
    };
    void forkConversation(const QString& sourceId, qint64 sourceGeneration, const ForkOptions&,
                          std::function<void(const QJsonObject&)> finish);
    void storeFork(const QString& sourceId, qint64 sourceGeneration, const ForkOptions& options,
                   const QString& threadId, std::function<void(const QJsonObject&)> finish);
    void advanceFork(const std::shared_ptr<PendingFork>& pending);
    void completeFork(const std::shared_ptr<PendingFork>& pending);
    void abandonFork(const std::shared_ptr<PendingFork>& pending, const QJsonObject& failure);
    QSet<QString> forksInFlight_;
    // Forks the provider has not answered yet; forksInFlight_ covers the copy that follows.
    int providerForks_{0};
    [[nodiscard]] QJsonObject checkedSession(const QJsonObject& request, Session** session);
    [[nodiscard]] QJsonObject configurationOf(const StoredSession& stored,
                                              const QJsonArray& mergedCatalog) const;
    struct RetryTurnScope {
        QString directory;
        qint64 turn;
        ProviderAdapter::DispatchGuard check;
    };
    using RetryScope = std::shared_ptr<const RetryTurnScope>;
    // Wraps a reply that uses this host. An adapter keeps it until the provider answers, which can
    // be after this host is destroyed; the reply is then dropped. Every callback given to an
    // adapter that captures `this` goes through here.
    template <typename Reply> [[nodiscard]] auto whileAlive(Reply reply) {
        return [host = QPointer<SessionHost>(this),
                reply = std::move(reply)](const auto&... answer) mutable {
            if (host)
                reply(answer...);
        };
    }
    // Asks each provider in turn for its models and appends them to `merged`; one that fails or is
    // gone adds nothing. Once this host is destroyed, no further provider is asked.
    void appendModelLists(QList<QPointer<ProviderAdapter>> providers, QJsonArray merged,
                          std::function<void(const QJsonArray&)> done);
    [[nodiscard]] RetryScope pinRetryTurnScope(const Session& session, const QString& directory);
    bool checkRetryScopeAfterSetup(Session& session, const RetryScope& retry);
    void prepareTurn(const QString& sessionId, qint64 generation, const QJsonArray& input,
                     const QJsonObject& options, const RetryScope& retry = {});
    // ADR 0015: installed provider CLI versions and their support status.
    void providerRuntimeStatus(std::function<void(const QJsonObject&, const QString&)> callback);
    // Codex readiness from account/read (#170); answers within codexAccountReadTimeoutMs.
    void codexReadiness(const compat::Runtime& runtime,
                        std::function<void(const QJsonObject&)> callback);
    static constexpr int codexAccountReadTimeoutMs = 5000;
    // runtime.error gains `code` (and Codex limits their reset) and updates readiness; a
    // completed turn clears an earlier failure. Other events pass through unchanged.
    [[nodiscard]] QJsonObject noteProviderOutcome(const Session& session, const QString& type,
                                                  const QJsonObject& payload);
    // Codex limits carry no reset in their error; account/rateLimits/read has it.
    void readCodexLimitReset(const QString& message);
    // Journals `provider.runtime` once when a session's CLI is untested or unreadable.
    void noteProviderRuntime(const QString& sessionId, qint64 generation);
    void beginTurn(const QString& sessionId, qint64 generation, const QJsonArray& input,
                   const QJsonObject& options, const RetryScope& retry);
    void beginClaudeTurn(const QString& sessionId, qint64 generation, const QJsonArray& input,
                         const QJsonObject& options, const RetryScope& retry);
    void beginAcpTurn(const QString& sessionId, qint64 generation, const QJsonArray& input,
                      const QJsonObject& options, const RetryScope& retry);
    void handleProviderNotification(const QString& method, const QJsonObject& params);
    // ADR 0015 §5: false when a Codex notification must not be handled. Methods FaifoCode does
    // not act on are counted; known ones missing a required field journal
    // `provider.protocol_error` instead of being read as empty values.
    [[nodiscard]] bool acceptProviderNotification(Session* session, const QString& method,
                                                  const QJsonObject& params);
    void handleCanonicalEvent(const QString& provider, const QString& sessionId,
                              const QString& type, const QJsonObject& payload);
    void handleProviderRequest(const QJsonValue& requestId, const QString& method,
                               const QJsonObject& params);
    void handleCanonicalPermission(const QString& adapterName, const QJsonValue& requestId,
                                   const QJsonObject& params);
    void registerAssistantQuestions(Session& session, const QJsonObject& item);
    bool answerAssistantQuestions(const QJsonValue& id, const QJsonObject& result);
    QSet<QString> assistantQuestions_;
    void handleCanonicalQuestion(const QJsonValue& requestId, const QJsonObject& params,
                                 const QString& provider = QStringLiteral("cursor"));
    void routeProviderResponse(const QJsonValue& requestId, const QJsonObject& result);
    void routeProviderError(const QJsonValue& requestId, const QString& code,
                            const QString& message);
    // Answers a provider request FaifoCode cannot handle with a refusal and journals
    // `provider.request_declined` so the transcript explains the refusal.
    void declineProviderRequest(Session& session, const QJsonValue& requestId,
                                const QString& method, const QString& reason,
                                const QString& serverName);
    // A turn ended: its pending approvals and questions expire without a provider answer.
    void abandonTurnApprovals(const QString& sessionId);
    // Drops the Codex routes of requests that were abandoned without an answer.
    void forgetProviderRoutes(const QList<QJsonValue>& requestIds);
    // A turn that never started: clears the start and any Stop pressed meanwhile, then fails.
    void failTurnStart(Session& session, const QString& message);
    void providerStopped(const QString& adapterName, const QString& reason);
    // Journals the snapshot as tasks.changed and keeps it for restarts and task commands.
    void recordBackgroundTasks(Session& session, const QJsonArray& tasks);
    static bool hasLiveBackgroundTasks(const Session& session);
    // The process that ran the session's background tasks is gone: whatever still ran ended.
    void endBackgroundTasks(Session& session, const QString& reason);
    void providerReloaded(const QString& provider, const QString& reason,
                          const QString& startingSession = {});
    // Adds a message's images and text files to its provider input and records each image in
    // `messageImages`, and in `storedImages` by the path the provider reads. Staged attachments
    // and temporary copies join the turn's, released when it ends; on failure only those this
    // call added are dropped, and the error is returned.
    [[nodiscard]] QJsonObject attachMessageMedia(Session& session, const QJsonObject& payload,
                                                 bool localClient, QJsonArray& input,
                                                 QJsonArray& messageImages,
                                                 QHash<QString, QJsonObject>& storedImages);
    void releaseTurnAttachments(Session& session);
    // What a provider that takes a single prompt reads from a message's input, and the paths of
    // its images.
    [[nodiscard]] static QString promptText(const QJsonArray& input);
    [[nodiscard]] static QJsonArray imagePaths(const QJsonArray& input);
    [[nodiscard]] bool updateSessionTitle(Session& session, const QString& title, bool customTitle);
    void syncProviderTitle(Session& session);
    void refreshProviderTitle(const QString& sessionId, qint64 generation);
    // Returns false (and logs) when the journal rejects the event; no eventReady is emitted.
    // Deltas are held back and coalesced (see deltaCoalesceMs); any other event first journals
    // the session's held delta so the journal keeps provider order.
    bool appendEvent(Session& session, const QString& type, const QJsonObject& payload,
                     QString* error = nullptr);
    bool journalTurnStart(Session& session, const QJsonObject& prompt,
                          const QJsonObject& configuration, const QString& directory,
                          const QString& executionSource, QString* error,
                          const QJsonObject& decisionLaunch = {});
    void recoverDecisionLaunches();
    [[nodiscard]] bool decisionLaunchScopeMatches(const Session& session,
                                                  const QJsonObject& launch) const;
    ProviderAdapter::DispatchGuard
    turnDispatchGuard(const Session& session, const QString& directory, const RetryScope& retry);
    ProviderAdapter::DispatchGuard decisionDispatchGuard(const Session& session,
                                                         const QString& directory);
    bool journalEvent(Session& session, const QString& type, const QJsonObject& payload,
                      QString* error = nullptr);
    bool flushDelta(Session& session, QString* error = nullptr);
    void flushDeltas();
    bool deferJournalEvent(Session& session, const QString& type, const QJsonObject& payload,
                           QString* error);
    qsizetype deferredJournalBytes_{0};
    qsizetype deferredJournalCount_{0};
    QTimer deltaFlush_;
    [[nodiscard]] Session* sessionForThread(const QString& threadId);
    void noteBrowserToolItem(Session& session, const QJsonObject& item);
    void closeTurnBrowserSessions(Session& session);
    [[nodiscard]] static bool isMutating(const QString& messageType);
    [[nodiscard]] static QString normalizedWorktree(const QString& path);

    // AgentHostPort (ADR 0027), in SessionHostAgents.cpp.
    [[nodiscard]] std::optional<AgentConversation>
    agentConversation(const QString& sessionId) const override;
    [[nodiscard]] QList<AgentConversation> agentConversations() const override;
    QString startAgentTurn(const QString& sessionId, qint64 generation, const QString& providerText,
                           const QJsonObject& origin, QString* errorCode = nullptr) override;
    bool prepareAgentTurnCheckout(const QString& sessionId) override;
    QString steerAgentTurn(const QString& sessionId, qint64 generation, const QString& providerText,
                           const QJsonObject& origin) override;
    [[nodiscard]] qint64 agentTurnSequence(const QString& sessionId) const override;
    void appendAgentNotice(const QString& sessionId, qint64 generation,
                           const QJsonObject& payload) override;
    // ADR 0112, in SessionHostAwaiting.cpp.
    QJsonObject recordUserDecision(const QString& sessionId, qint64 generation,
                                   const QJsonObject& payload) override;
    // ADR 0106, in SessionHostWorkReports.cpp.
    void publishWorkReportScope(Session& session, qint64 acceptedCursor);
    // A team's developer or reviewer keeps no work report: the team board holds its tasks.
    [[nodiscard]] bool keepsWorkReport(const QString& sessionId) const;
    QJsonObject recordWorkReport(const QString& sessionId, qint64 generation,
                                 const QJsonObject& payload) override;
    [[nodiscard]] QJsonObject readAgentWorkReport(const QString& sessionId, qint64 generation,
                                                  const QJsonObject& payload) const override;
    QJsonObject agentSchedule(const QString& sessionId, const QString& operation,
                              const QJsonObject& payload) override;
    void disableAgentSchedules(const QString& sessionId);
    [[nodiscard]] QJsonObject readWorkReport(const QJsonObject& request);
    [[nodiscard]] AgentConversation agentConversationOf(const Session& session) const;
    // The faifocode_agents launch for a conversation generation, when an endpoint is set.
    [[nodiscard]] std::optional<agent_tools::Launch> agentLaunch(const QString& sessionId,
                                                                 qint64 generation);
    // Provider instructions naming the conversation's number; empty without an endpoint.
    [[nodiscard]] QString agentInstructions(const Session& session) const;
    void addCodexAgentTools(Session& session, QJsonObject& params, QJsonObject config);
    // What a conversation's browser server needs to reach this daemon; empty without an endpoint.
    // A fork asks before its conversation exists.
    [[nodiscard]] QJsonObject browserTabChannel(const QString& sessionId, qint64 generation);
    void addBrowserTabChannel(QJsonObject& params, const QString& sessionId, qint64 generation);
    [[nodiscard]] QJsonObject interruptTurn(const QJsonObject& request);
    // Prepends queued agent messages and appends `#NNNN` references to a user turn's input.
    void addAgentContext(Session& session, const QString& userText, QJsonArray& input,
                         bool userTurn);

    ProviderCatalogCache catalogCache_;
    LocalJournal* journal_{nullptr};
    // Codex is also reached through `adapter_` for what only it has: app-server notifications,
    // thread listing and the browser-settings reload.
    CodexAdapter* adapter_{nullptr};
    // Every installed provider by adapter name, Codex included; the order is the merge order
    // of model lists and catalogs.
    QList<ProviderAdapter*> providers_;
    ApprovalBroker* approvals_{nullptr};
    QHash<QString, Session> sessions_;
    // Never enumerated by session/catalog APIs; only attachment staging uses these contexts.
    QHash<QString, Session> preparedSessions_;
    QHash<QString, QString> sessionsByThread_;
    QHash<QString, QString> pendingProviderByRequest_;
    // Codex notifications ignored since the daemon started, per method (diagnostics only).
    QHash<QString, qint64> ignoredNotifications_;
    // Where a conversation's handoff transcript is written; readable by the providers it hands
    // over to.
    [[nodiscard]] QString handoffDirectory(const QString& sessionId) const;
    // T-1 (SessionHostContextReset.cpp): what a fresh native context replaced, to put back
    // when the step that follows it fails.
    struct FreshContextUndo final {
        QString adapter;
        QString threadId;
        QString providerThreads;
        bool attachedToProvider{false};
        QDateTime lastTurnEnded;
        qint64 contextTokens{-1};
    };
    // The one way a conversation leaves its native thread, for a provider handoff and a team's
    // context reset alike: writes the transcript (its path in `transcript`), keeps the thread
    // in providerThreads for scoped deletion and leaves the session on `adapter` with no
    // thread. When the transcript cannot be written nothing changes: nullopt, `error` set.
    // The transcript of what the conversation still carries: "" when a team refresh closed all
    // of it, nothing with *error when it cannot be written.
    prefix_memory::RepositoryPrefixTarget repositoryPrefixTarget(const Session& session) const;
    std::optional<prefix_memory::RepositoryPrefixEvidence>
    repositoryPrefixEvidence(const prefix_memory::RepositoryPrefixTarget& target,
                             const QJsonObject& params) const;
    bool journalContextTransition(Session& session, const QString& type, const QJsonObject& payload,
                                  QString* error);
    QString checkRepositoryTransfer(const StoredSession& session) const;
    QString checkRepositoryHistory(const Session& session, const QJsonObject& params);
    std::optional<QString> writeContextTranscript(const Session& session, QString* error);
    // SessionHostLeaderHandover.cpp: moves every handover on as far as its leader allows, and
    // looks again later while one waits.
    void scheduleLeaderHandover(int delayMs = 0);
    void advanceLeaderHandovers();
    bool finishLeaderHandover(Session& session);
    QJsonObject requestLeaderHandover(qint64 teamId);
    // team.refresh_handover.* (SessionHostHandoverDraft.cpp).
    QJsonObject handoverDraftCommand(const QString& type, const QJsonObject& payload);
    void replayHandoverEnds();
    void noteHandoverEvent(const QString& sessionId, const QString& type,
                           const QJsonObject& payload);
    // The provider took the turn: what was kept for this one is delivered.
    void noteTurnContextAccepted(Session& session);
    // SessionHostHandover.cpp: a conversation outside a team hands over to a new context.
    QJsonObject handoverSession(const QJsonObject& request);
    QJsonObject startSessionHandover(Session& session, const QString& messageId);
    [[nodiscard]] QJsonObject handoverRefusal(const Session& session) const;
    void noteSessionHandover(const QString& sessionId, const QString& type,
                             const QJsonObject& payload);
    bool finishSessionHandover(const QString& sessionId);
    QTimer handoverTimer_;
    std::optional<FreshContextUndo> startFreshContext(Session& session, const QString& adapter,
                                                      QString* transcript, QString* error,
                                                      bool boundedBriefingOnly = false);
    void undoFreshContext(Session& session, const FreshContextUndo& undo);
    // ADR 0142: the conversation goes back to `thread` of the same provider, the context a
    // team member left for the task it returns to; its current thread is retired as a fresh
    // context retires it. What it replaced is returned, to put back if the event fails.
    FreshContextUndo resumeContext(Session& session, const QString& thread,
                                   const QDateTime& lastTurnEnded, qint64 contextTokens);
    // T-1: a turn its team starts may begin a fresh context of the same provider
    // (TeamCoordinator::planContextReset); sets contextResetNote when it does. A failure keeps
    // the current thread and the turn runs on it.
    QString resetTeamContext(Session& session, const QString& taskHint);
    // Whether `adapter` resumes its native thread in another worktree (Codex, Claude). Cursor
    // and Copilot are told the working directory once, when their session starts.
    [[nodiscard]] static bool resumesInAnotherWorktree(const QString& adapter);
    // After a move to another worktree, a provider that cannot resume there starts a fresh
    // native context in it, pointed at the transcript (session.context_reset, reason
    // worktree_changed). A failure keeps the thread, which then resumes with the new cwd.
    void startContextInWorktree(Session& session);
    // What the journal knows of the session's current thread, read once per daemon run: a
    // restart must not make a large cold context look warm (LocalJournal::threadActivity).
    void restoreThreadActivity(Session& session);
    // ADR 0139 (SessionHostIdleCompaction.cpp): the next time a resting thread compacts.
    void scheduleIdleCompaction(Session& session);
    void armIdleCompactionTimer();
    // Starts the compaction as a turn of its own; false, with the reason logged, when refused.
    [[nodiscard]] std::function<void()> postTurnCompaction(Session& session,
                                                           const QJsonObject& completion);
    void dispatchPostTurnCompaction(const StoredSession& completed, qint64 teamId,
                                    const QString& role, const QString& task,
                                    const QJsonObject* checkoutResult = nullptr);
    void noteNativeCompaction(Session& session, const QString& turnId, bool legacy = false);
    bool startCompaction(Session& session, const QString& source);
    [[nodiscard]] QJsonObject requestCompaction(Session& session, const QString& source,
                                                const QString& messageId, const QString& text);
    // SessionHostManualCompaction.cpp: the compaction the user asks for (session.compact).
    [[nodiscard]] QJsonObject compactSession(const QJsonObject& request);
    [[nodiscard]] bool compactionHasPendingMessage(const StoredSession& session) const;
    [[nodiscard]] QJsonObject manualCompactionRefusal(const Session& session,
                                                      const QJsonObject& payload) const;
    ProviderAdapter::DispatchGuard manualCompactionGuard(const Session& session);
    // Whether this conversation's ACP agent offers its compact command now; no value for a
    // provider whose threadCompact capability already answers.
    [[nodiscard]] std::optional<bool> sessionCompactSupport(const StoredSession& stored) const;
    void announceCompactSupport(const QString& sessionId);
    void markCompactionSeen(Session& session);
    // SessionHostReadMarker.cpp: a read conversation stays read past the daemon's bookkeeping.
    void keepReadPast(Session& session, const QString& type, qint64 cursor);
    [[nodiscard]] QJsonObject agentOptions(const QString& type, const QJsonObject& payload);
    QTimer idleCompactionTimer_;
    // T-10: the clock the cold-cache reason reads; tests set a fake one.
    std::function<QDateTime()> clock_{[] { return QDateTime::currentDateTimeUtc(); }};
    // T-1: the task a team message names, kept by the message's id until the turn it is
    // delivered in starts (a team wake reads it) or it is delivered otherwise.
    struct TeamWakeTask final {
        QString sessionId;
        QString taskId;
    };
    QHash<QString, TeamWakeTask> teamWakeTasks_;
    // The task of the last message the turn delivers that names one; forgets the session's
    // hints for messages already delivered (a user's turn, a steer).
    QString takeTeamWakeTask(const QString& sessionId, const QJsonObject& agentOrigin);
    void forgetTeamWakeTasks(const QJsonObject& agentOrigin);
    // ADR 0114 §2: the one directory a team's reviewer may write in during a review round.
    [[nodiscard]] QString reviewScratchDirectory(const QString& sessionId) const;
    [[nodiscard]] QString reviewScratchRoot() const;
    // A review in flight for the reviewer, or a turn of it that runs, keeps its scratch.
    [[nodiscard]] bool reviewScratchInUse(const QString& sessionId) const;
    // Removes every scratch, and anything else under the root, that nothing uses.
    void sweepReviewScratch();
    void scheduleReviewScratchSweep();
    bool reviewScratchSweepPending_{false};
    QTemporaryDir attachmentDirectory_;
    McpMediaStore mediaStore_;
    OwnerFileParts ownerFileParts_;
    // Whether each provider can start a turn (#170); observed failures persist next to the journal.
    ProviderReadiness readiness_;
    AgentBroker* agents_{nullptr};
    teams::TeamCoordinator* teams_{nullptr};
    // T-8: per team, how often one of its members started or ended a turn since the daemon
    // started. The sealed `team` metadata carries it, so a phone reads team.list again when
    // the team's activity changes, without a revision a phone command would be fenced on.
    QHash<qint64, qint64> teamActivity_;
    // Worktree path → the repository's main worktree, for team membership.
    mutable QHash<QString, QString> repositoryByWorktree_;
    // Paths git did not answer for, until the event loop turns: one command asks once.
    mutable QSet<QString> failedRepositoryLookups_;
    QString agentSocket_;
    browser_tab::Host* browserTabs_{nullptr}; // A child of this.
    QString agentExecutable_;
    // Previews decode on their own small pool and queue: one decode may hold a 64-megapixel
    // image, and a phone asks for a screen of previews at once (#68).
    static constexpr int mediaReadThreads = 2;
    static constexpr int maximumMediaReads = 16;
    void startMediaRead(std::function<QJsonObject()> work, CommandCallback done);
    int mediaReadsInFlight_{0};
    // Last member: its destructor waits for running decodes before anything else goes away.
    QThreadPool mediaReads_;
    // T-93: the branch names of each repository as git last listed them, read on
    // teamBranchNames_ so a new task's name is checked without git on the event loop. `read`
    // is invalid until the first listing arrives; a listing older than branchNamesAgeMs is
    // asked again.
    struct BranchNames final {
        QSet<QString> names;
        QDateTime read;
        bool reading{false};
    };
    static constexpr qint64 branchNamesAgeMs = 30 * 1000;
    mutable QHash<QString, BranchNames> branchNames_;
    // One thread for what a team's own checks ask git, in the order they were asked.
    QThreadPool teamGit_;
    // Apart from teamGit_, so a leader's turn waits for no other team's git and for no remote:
    // the leaders' existing checkouts, and the fetches those follow. RepositoryWrite keeps two
    // writing commands out of one repository.
    QThreadPool leaderCheckouts_;
    // Checkout updates nobody waits for, apart from the threads a turn needs.
    QThreadPool leaderSyncs_;
    QThreadPool integrationFetches_;
    // Repository and branch to the leader whose turn wants another fetch after this one.
    QHash<QString, QString> integrationFetchesRunning_;
    // Worktree deletions for teams. Kept apart from Git checks so a large deletion does not
    // block worktree switches, merge checks or review diffs.
    QThreadPool teamWorktreeRemovals_;
    [[nodiscard]] QStringList turnPlaces(const Session& session, const QJsonObject& options) const;
    struct PlacesRemoval;
    void clearNextPlace(const std::shared_ptr<PlacesRemoval>& removal);
    // T-93: one thread for the branch listings, apart from teamGit_ so a listing never holds
    // a worktree, a switch or a merge check behind it.
    QThreadPool teamBranchNames_;
    // ADR 0118: the remote's pull requests, apart from git, so a slow network holds no merge
    // check, review diff or worktree. Set when the host stops, to end a batch early.
    QThreadPool teamRemote_;
    TeamPullRequestStreams* pullRequestStreams_{};
    // Shared with the workers that read them, and the teams whose origins are being read.
    std::shared_ptr<TeamRepositoryOrigins> pullRequestOrigins_;
    std::shared_ptr<team_pull_requests::WorkflowRunMemory> workflowRuns_;
    QSet<qint64> pullRequestOriginReads_;
    struct WorkspacePullRequestSnapshot final {
        QStringList source;
        QJsonObject result;
        QDateTime checkedAt;
        quint64 request{};
        bool reading{};
    };
    QHash<QString, WorkspacePullRequestSnapshot> workspacePullRequests_;
    // Reads for the Pull requests pane, apart from teamRemote_ so an open pane never waits
    // behind the team monitor's batches.
    QThreadPool workspacePullRequestPool_;
    quint64 nextWorkspacePullRequestRead_{0};
    int workspacePullRequestReads_{0};
    void readWorkspacePullRequests(const QJsonObject& payload, CommandCallback done);
    void updateWorkspaceTeamPullRequests(const teams::Team& team, const QStringList& urls,
                                         const QJsonArray& rows);
    // session.worktrees listings, apart from the team's git so a picker never waits on a team.
    static constexpr int worktreeListingThreads = 2;
    QThreadPool worktreeListingReads_;
    QSet<QString> workspaceRepositoryOperations_;
    QSet<QString> workspaceWorktreesBeingRemoved_;
    // Scan worktrees for repository removal without holding the session host or team Git queues.
    // One thread per repository, so a large one does not hold up the removal of another.
    static constexpr int workspaceRepositoryThreads = 3;
    QThreadPool workspaceRepositoryGit_;
    QThreadPool workspaceWorktreeRemovals_;
    void initializePrivateMemory();
    [[nodiscard]] std::optional<StoredSession> privateMemorySession(const QString& id) const;
    void probePrivateMemoryAccount(std::function<void(QString)> done);
    struct PrivateRecallRequest {
        repository_facts::LocalOwner owner;
        memory::Scope scope;
        QString searchTurn;
        QList<memory::Version> versions;
        QList<qint64> grantRevisions;
        qint64 turn = 0;
        qint64 generation = 0;
        qint64 configuration = 0;
        quint64 accountEpoch = 0;
        bool excerpt = false;
    };
    QHash<QString, PrivateRecallRequest> pendingPrivateRecall_;
    void discardPendingPrivateRecall(const StoredSession& session);
    struct PrivateRecallReport {
        PrivateRecallRequest request;
        prefix_memory::Window window;
        QString outcome;
        qint64 charge = 0;
        QString answer;
    };
    QHash<QString, PrivateRecallReport> privateRecallReports_;
    struct PrivateRecallExposure {
        PrivateRecallRequest request;
        prefix_memory::Window window;
    };
    QHash<QString, QList<PrivateRecallExposure>> privateRecallExposures_;
    [[nodiscard]] std::optional<QList<memory::SelectedSummary>>
    resolvePrivateRecall(const PrivateRecallRequest& recall,
                         const prefix_memory::RepositoryPrefixTarget& target,
                         const prefix_memory::RepositoryPrefixEvidence& evidence,
                         bool readExcerpt = false, bool retained = false);
    [[nodiscard]] bool verifyPrivateRecallHistory(
        const PrivateRecallRequest& recall, const prefix_memory::RepositoryPrefixTarget& target,
        const std::optional<prefix_memory::RepositoryPrefixEvidence>& evidence);
    std::unique_ptr<memory::PrivateLessons> privateLessons_;
    std::function<bool(const memory::Scope&)> privateMemoryCurrent_;
    std::function<memory::Evidence(const memory::Source&, bool)> privateMemoryEvidence_;
    quint64 memoryAccountEpoch_{0};
    repository_facts::LocalRepositoryScope localRepositoryScope_;
    repository_facts::RepositoryFactApprovals repositoryFactApprovals_;
    prefix_memory::RepositoryPrefixDelivery repositoryPrefixDelivery_;
    // Internal adapter evidence source. The current app-server cannot report the bounded
    // envelope. There is no IPC setting or provider JSON field that enables this source.
    prefix_memory::RepositoryPrefixDelivery::Resolve repositoryPrefixEvidenceSource_;
    OwnerWorkspaceGitQueue ownerWorkspaceGit_{[this] { return journal_->worktreePaths(); }};
    std::function<void()> ownerCheckoutRead_;
    std::function<void()> leaderPrepared_;
    QThreadPool ownerAtlasBundles_;
    // A child, made for the first search of a machine window.
    OwnerWorkspaceSearch* ownerWorkspaceSearch_{nullptr};
    std::shared_ptr<std::atomic_bool> teamRemoteStopping_{
        std::make_shared<std::atomic_bool>(false)};
};

} // namespace faifocode::daemon
