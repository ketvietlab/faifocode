#pragma once

#include "agent/McpToolResultMedia.h"
#include "agent/TranscriptCacheBudget.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "agent/AgentTranscriptWindowBudget.h"
#include "agent/CallbackGuard.h"

#include <chrono>
#include <functional>
#include <memory>

class QSettings;

namespace faifocode {

class ActivityGroupLoader;
class CodexAppServer;
class CodexRateLimits;
class ProviderRuntimeStatus;
class ConversationWorktreeStore;
namespace remote {
class DaemonMachineBackend;
class MachineImageStage;
} // namespace remote

class AgentSessionManager final : public QObject {
    Q_OBJECT

  public:
    explicit AgentSessionManager(QObject* parent = nullptr);
    explicit AgentSessionManager(CodexAppServer* server, QObject* parent = nullptr);
    ~AgentSessionManager() override;

    // ADR 0144: the conversations of a machine reached over SSH. Paths are that host's: they are
    // normalized lexically and never resolved or checked on this computer; whether a worktree
    // still exists is the host daemon's to say. Set before the first activation.
    void setRemoteHost(bool remote);
    // Keeps another machine's conversation lists apart (agent_storage). Set before the first
    // folder is opened; empty is this computer.
    void setStorageScope(const QString& scope) { storageScope_ = scope; }
    [[nodiscard]] bool isRemoteHost() const noexcept { return remoteHost_; }
    // How long a message waits, once its images arrived, for what it still needs to know from the
    // machine. Exposed for tests.
    void setImageSendWait(std::chrono::milliseconds wait) { imageSendWait_ = wait; }
    // Whether a worktree folder exists where the conversations run. A remote host's folders are
    // assumed present: its daemon refuses work in one that is gone and the error is shown.
    [[nodiscard]] bool worktreeExists(const QString& path) const;

    [[nodiscard]] bool isAvailable() const noexcept;
    [[nodiscard]] bool isRestoring() const noexcept { return restoring_; }
    CodexRateLimits* rateLimits() const { return rateLimits_; }
    ProviderRuntimeStatus* providerStatus() const { return providerStatus_; }
    CodexAppServer* appServer() const { return server_; }
    [[nodiscard]] QVariantList messages(const QString& worktreePath) const;
    [[nodiscard]] QVariant transcriptPayload(const QString& worktreePath, const QString& scope,
                                             const QString& messageKey, const QString& kind) const;
    [[nodiscard]] QVariantList conversations(const QString& worktreePath) const;
    [[nodiscard]] QVariantList archivedConversations() const;
    // ADR 0027: every listed conversation with a daemon number, latest activity first.
    [[nodiscard]] QVariantList numberedConversations() const;
    [[nodiscard]] QString title(const QString& worktreePath) const;
    [[nodiscard]] QString status(const QString& worktreePath) const;
    // The running turn's latest reasoning heading; empty when idle or unknown.
    [[nodiscard]] QString workingDetail(const QString& worktreePath) const;
    [[nodiscard]] bool isRunning(const QString& worktreePath) const;
    [[nodiscard]] QSet<QString> runningPaths() const;
    // Checkouts a running agent uses: each running session's execution worktree (canonical),
    // which can differ from the conversation path runningPaths() is keyed by, plus that path.
    [[nodiscard]] QSet<QString> runningCheckoutPaths() const;
    [[nodiscard]] QSet<QString> completedPaths() const;
    [[nodiscard]] QSet<QString> conversationPaths() const;
    [[nodiscard]] QString activeConversationId(const QString& worktreePath) const;
    // The engine's session of the active conversation; empty before it has one.
    [[nodiscard]] QString activeSessionId(const QString& worktreePath) const;
    [[nodiscard]] QVariantMap conversationConfiguration(const QString& worktreePath) const;
    [[nodiscard]] QVariantMap usageSnapshot(const QString& worktreePath) const;
    [[nodiscard]] QVariantList backgroundTasks(const QString& worktreePath) const;
    void heldMessageAction(const QString& worktreePath, const QString& messageId, bool release);
    // ADR 0106: reads the active conversation's work report; workReportChanged answers, and
    // follows the conversation's later reports.
    void readWorkReport(const QString& worktreePath);
    void stopBackgroundTask(const QString& worktreePath, const QString& taskId);
    [[nodiscard]] QVariantMap backgroundTaskState(const QString& worktreePath) const;
    void loadBackgroundTasks(const QString& worktreePath, bool more);
    void readBackgroundTaskOutput(const QString& worktreePath, const QString& taskId,
                                  const QString& cursor = {}, quint64 request = 0);

    void executionWorktreeCommand(const QString& path, const QString& type,
                                  const QJsonObject& payload,
                                  std::function<void(const QJsonObject&, const QString&)> callback);
    void setModelOverride(const QString& model, const QString& effort = {});
    [[nodiscard]] QVariantList models() const { return models_; }
    void loadModels(const QString& cursor = {});
    // With a conversation id, that conversation becomes the worktree's current one before
    // anything is published, so opening it from another worktree resets the transcript once.
    void activate(const QString& worktreePath, bool loadTranscript = true,
                  const QString& conversationId = {});
    [[nodiscard]] QVariantMap unsentTurn(const QString& worktreePath) const;
    void actOnUnsentTurn(const QString& worktreePath, const QString& id, bool retry);
    void submitPrompt(const QString& worktreePath, const QString& prompt,
                      const QVariantMap& options = {}, const QVariantList& attachments = {});
    void cancel(const QString& worktreePath);
    // `prompt` goes to the provider; the transcript shows `displayText` when the composer
    // wrapped what the user typed (skills, file references).
    void steerPrompt(const QString& worktreePath, const QString& prompt,
                     const QVariantList& attachments = {}, const QString& displayText = {});
    // On a remote host a message's images go to the machine first and the message follows once
    // all of them arrived. This stops that; the message stays a draft.
    void cancelImageSend(const QString& worktreePath);
    void selectConversation(const QString& worktreePath, const QString& conversationId);
    void markConversationSeen(const QString& worktreePath, const QString& conversationId);
    // Names the worktree whose current conversation the user is looking at, empty for none. A
    // turn that ends there is read at once. Without a source it is the active worktree.
    void setShownWorktreeSource(std::function<QString()> source);
    void renameConversation(const QString& worktreePath, const QString& conversationId,
                            const QString& title);
    // #125 "Mark as done": the conversation no longer waits for the user (`session.mark_done`).
    void markConversationDone(const QString& worktreePath, const QString& conversationId);
    // The same conversations named by their daemon session, for Attention, which lists them
    // outside their worktrees.
    using AnswerCallback = std::function<void(const QString& errorCode, const QString& message)>;
    // Sends the picked reply of the open question `identity` names (session.decision.answer).
    void answerOpenQuestion(const QString& sessionId, const QVariantMap& identity,
                            const QString& choiceId, AnswerCallback done);
    void markSessionDone(const QString& sessionId, AnswerCallback done);
    void markSessionSeen(const QString& sessionId);
    bool archiveConversation(const QString& worktreePath, const QString& conversationId);
    bool restoreConversation(const QString& worktreePath, const QString& conversationId);
    bool cancelConversation(const QString& worktreePath, const QString& conversationId);
    bool deleteConversation(const QString& worktreePath, const QString& conversationId);
    // Copies an idle conversation into a new one in the same worktree and selects it. Answers
    // with conversationForkFinished.
    void forkConversation(const QString& worktreePath, const QString& conversationId);
    bool cancelWorktree(const QString& worktreePath);
    void archiveConversationsForWorktree(const QString& worktreePath);
    void setConversationConfiguration(const QString& worktreePath, const QString& model,
                                      const QString& effort, const QString& permission = {},
                                      const QString& provider = {},
                                      const QVariantMap& changes = {});
    // Moves one conversation, open or not, to another agent from its next message on. The
    // permission stays, a running turn finishes, and the settings new conversations start on
    // stay. `done` takes an empty string, or why nothing changed.
    void setConversationAgent(const QString& worktreePath, const QString& conversationId,
                              const QString& provider, const QString& model, const QString& effort,
                              std::function<void(const QString&)> done);
    // T-59: a team member's agent is the team's to keep, so a choice made in its conversation
    // goes to the daemon at once (team.provider.set for that member). The members are keyed by
    // session id, with `team_id`. A change sends an agent only when `agent_picked` says so.
    using TeamAgentSender = std::function<void(
        const QString& teamId, const QString& sessionId, const QString& provider,
        const QString& model, const QString& effort, std::function<void(const QString&)> done)>;
    void setTeamAgentSender(TeamAgentSender sender) { teamAgentSender_ = std::move(sender); }
    void setTeamMembers(const QVariantMap& members) { teamMembers_ = members; }
    void newSession(const QString& worktreePath);
    void markActiveConversationOwnsWorktree(const QString& worktreePath);
    // A worktree the user created for this conversation from its picker; deleting the
    // conversation offers to remove it.
    void claimConversationWorktree(const QString& worktreePath, const QString& conversationId,
                                   const QString& ownedPath);
    [[nodiscard]] bool conversationOwnsWorktree(const QString& worktreePath,
                                                const QString& conversationId) const;
    [[nodiscard]] QStringList conversationOwnedWorktreePaths(const QString& worktreePath,
                                                             const QString& conversationId) const;
    [[nodiscard]] QVariantList ownedWorktrees(const QString& worktreePath) const;
    // The checkout the conversation's newest commands and edits ran in, when it is not
    // `worktreePath` itself; empty when the transcript names none that still exists.
    [[nodiscard]] QString recentWorkingCheckout(const QString& worktreePath) const;
    void hideOwnedWorktree(const QString& worktreePath, const QString& conversationId,
                           const QString& ownedPath);
    [[nodiscard]] QVariantMap historyState(const QString& worktreePath) const;
    // requestToken (> 0) is echoed as historyState.requestToken once the request completes,
    // fails, or is declined, so the view never completes a request on an unrelated update.
    // True while the reader is scrolling the active transcript. History ready to
    // be inserted waits until it turns false.
    void setTranscriptInputActive(bool active);
    // True from the first scroll input until the transcript comes to rest, near
    // the edges of the loaded window too. readingKey is the row being read when
    // it comes to rest; the window is trimmed around it shortly afterwards.
    void setTranscriptScrolling(bool scrolling, const QString& readingKey = {});
    // The row being read, reported as it changes rather than only when a scroll
    // comes to rest: a jump, find or keyboard navigation moves the reader
    // without scrolling. Empty while following the tail.
    void setTranscriptReadingKey(const QString& readingKey);
    // How tall the active transcript renders its loaded messages; sizes the
    // window that later history pages are trimmed to.
    void setTranscriptExtent(double renderedHeight, double viewportHeight);
    void loadOlderMessages(const QString& worktreePath, double viewportHeight = 0,
                           double averageRowHeight = 0, qint64 requestToken = 0);
    // Appends the next newer page (after_cursor) of a trimmed historical window.
    void loadNewerMessages(const QString& worktreePath, double viewportHeight = 0,
                           double averageRowHeight = 0, qint64 requestToken = 0);
    void loadLatestMessages(const QString& worktreePath);
    void copyConversation(const QString& worktreePath);
    void cancelConversationCopy(const QString& worktreePath);
    void setActivityGroupOpen(const QString& path, const QString& scope, const QString& key,
                              bool expanded);
    void answerQuestion(const QString& worktreePath, const QString& messageKey,
                        const QVariantMap& answers);
    void answerDecision(const QString& worktreePath, const QString& messageKey,
                        const QString& choiceId);

  signals:
    void executionContextChanged(const QString& path, const QString& conversation,
                                 const QString& branch, const QString& executionPath,
                                 qint64 revision);
    // Another machine's conversation moved at `revision`, and the machine is asked where to.
    void executionContextMoved(const QString& path, const QString& conversation, qint64 revision);
    // Another machine's conversation moved at `revision`, and the machine could not say where to.
    void executionContextUnavailable(const QString& path, const QString& conversation,
                                     qint64 revision, const QString& errorCode);
    void modelsLoaded(const QVariantList& models);
    void messagesReset(const QString& worktreePath, const QVariantList& messages);
    void messagesPrepended(const QString& worktreePath, const QVariantList& messages);
    void messagesWindowReset(const QString& worktreePath, const QVariantList& messages);
    void historyStateChanged(const QString& worktreePath, const QVariantMap& state);
    void conversationCopyReady(const QString& worktreePath, const QString& conversationId,
                               const QString& text);
    void messageAppended(const QString& worktreePath, int index, const QVariantMap& message);
    void messageUpdated(const QString& worktreePath, int index, const QVariantMap& message);
    void sessionStateChanged(const QString& worktreePath, const QString& title,
                             const QString& status, bool running);
    void workingDetailChanged(const QString& worktreePath, const QString& detail);
    void conversationsChanged(const QString& worktreePath, const QVariantList& conversations);
    void conversationConfigurationChanged(const QString& worktreePath,
                                          const QVariantMap& configuration);
    void conversationConfigurationApplyFinished(const QString& path, const QString& conversationId,
                                                const QString& error);
    void usageSnapshotChanged(const QString& worktreePath, const QVariantMap& snapshot);
    void backgroundTasksChanged(const QString& worktreePath, const QVariantList& tasks);
    // result: {output,total_bytes,truncated}, or {error} when the task cannot be read or stopped.
    void heldMessageResult(const QString& worktreePath, const QString& conversationId,
                           const QString& messageId, const QVariantMap& result);
    // report is the daemon ledger, empty before the first report. error is set when it cannot
    // be read.
    void workReportChanged(const QString& worktreePath, const QString& conversationId,
                           const QVariantMap& report, const QString& error);
    // The same report when it belongs to the running turn: the transcript shows it while
    // the turn runs (mock workspace/report-running).
    void turnWorkReportChanged(const QString& worktreePath, const QString& conversationId,
                               const QVariantMap& report);
    void backgroundTaskResult(const QString& worktreePath, const QString& taskId,
                              const QString& action, const QVariantMap& result);
    void activityChanged();
    void ownedWorktreesChanged(const QString& worktreePath);
    void errorOccurred(const QString& message);
    // A deleted conversation left the list, wherever it was deleted; also when a saved list is
    // restored after that.
    void conversationForgotten(const QString& worktreePath, const QString& conversationId);
    void conversationDeletionFinished(const QString& worktreePath, const QString& conversationId,
                                      const QString& error);
    // forkId is empty when the fork failed; error then says why.
    void conversationForkFinished(const QString& worktreePath, const QString& conversationId,
                                  const QString& forkId, const QString& error);
    void steeringFinished(const QString& worktreePath, const QString& conversationId,
                          const QString& prompt, bool accepted);
    void restoreStateChanged(bool restoring);
    // Remote hosts only: a message whose images are being sent to the machine. While it is
    // under way `state` is {active: true, phase: "uploading"|"submitting", progress: 0..1,
    // images: {path: {progress}}}; after it failed, {active: false, error, images: {path:
    // {error}}}; empty once it was sent or stopped.
    void imageSendChanged(const QString& worktreePath, const QString& conversationId,
                          const QVariantMap& state);
    // The machine took the message with these attachments, so its draft can go.
    void imageSendAccepted(const QString& worktreePath, const QString& conversationId,
                           const QVariantList& attachments);
    // The host answered a submitted message, or the user discarded it unsent. Also comes when a
    // running turn fails, so only the answer after a submission counts.
    void submissionSettled(const QString& worktreePath, const QString& conversationId, bool failed);

  private:
    struct Session;
    using SessionPtr = std::shared_ptr<Session>;
    struct ImageSend;
    using ImageSendPtr = std::shared_ptr<ImageSend>;
    // After a deletion the daemon answered or announced, the saved workspace and the lists
    // follow shortly after, once for all deletions that arrive together.
    enum class DeletedBy { Here, Daemon };
    void forgetDeletedConversation(const SessionPtr& target, DeletedBy by = DeletedBy::Here);
    static constexpr int deletionUpdateDelayMs = 30;
    // Hides the conversation while its deletion is on the way, or shows it again in its place.
    // Conversations marked together change the lists once.
    void setDeleting(const SessionPtr& target, bool deleting);
    // Neither archived nor on its way out.
    [[nodiscard]] static bool isListed(const SessionPtr& session);

    [[nodiscard]] SessionPtr ensureSession(const QString& worktreePath);
    // The composer's attachments as provider input after `text`: images by path (and as file
    // URLs for the transcript), text files folded into the text. Returns why one cannot be sent.
    [[nodiscard]] QString attachmentInput(const QVariantList& attachments, const QString& text,
                                          QJsonArray& input, QStringList& imageSources,
                                          bool pinImages = false) const;
    // Sends a message to one conversation. `staged` is set once its images are on the remote
    // host. Returns why it was not sent, for the caller to show.
    [[nodiscard]] QString submitTo(const SessionPtr& session, const QString& prompt,
                                   const QVariantMap& options, const QVariantList& attachments,
                                   const ImageSendPtr& staged);
    void steerTo(const SessionPtr& session, const QString& worktreePath, const QString& prompt,
                 const QVariantList& attachments, const QString& displayText,
                 const ImageSendPtr& staged);
    // AgentSessionImageSends.cpp.
    void beginImageSend(const SessionPtr& session, const ImageSendPtr& send);
    // Ends the send when the machine said that its provider takes no images.
    bool refuseImages(const SessionPtr& session, const ImageSendPtr& send);
    void stageImages(const SessionPtr& session, const ImageSendPtr& send);
    void continueImageSend(const SessionPtr& session, const ImageSendPtr& send);
    void acceptImageSend(const SessionPtr& session);
    // Ends a message that was being submitted: its row leaves the transcript and the composer
    // says why. False when there is none.
    bool stopImageSend(const SessionPtr& session, const QString& error);
    void failImageSend(const SessionPtr& session, const QString& error, const QString& image = {},
                       bool unconfirmed = false);
    void acceptUnconfirmedImageSend(const SessionPtr& session, const QString& clientMessageId);
    void dropImageSend(const SessionPtr& session);
    void withdrawStage(const SessionPtr& session, const ImageSendPtr& send);
    void forgetThread(const SessionPtr& session);
    void publishImageSend(const SessionPtr& session);
    remote::DaemonMachineBackend* machineBackend();
    remote::DaemonMachineBackend* machineBackend_{nullptr};
    std::chrono::milliseconds imageSendWait_{std::chrono::seconds(30)};
    [[nodiscard]] SessionPtr sessionForThread(const QString& threadId) const;
    // The open question keeps its words and loses what an answer needs.
    void withdrawQuestionChoices(const SessionPtr& session);
    [[nodiscard]] bool isForkable(const SessionPtr& session) const;
    void ensureThread(const SessionPtr& session);
    void startTurn(const SessionPtr& session);
    void dispatchTurn(const SessionPtr& session, const QJsonObject& params);
    void cancelSession(const SessionPtr& session);
    ActivityGroupLoader* activityGroups_{nullptr};
    void settleActivityGroups(const SessionPtr& session);
    void acceptActivityGroup(const SessionPtr& session, const QJsonObject& params);
    void publishActivityGroupDetails(const QString& session, const QString& group);
    void handleNotification(const QString& method, const QJsonObject& params);
    void acceptDaemonConfiguration(const SessionPtr& session, const QJsonObject& settings);
    void handleDaemonSession(const QJsonObject& stored);
    void handleUserInputRequest(const QJsonValue& requestId, const QJsonObject& params);
    void handleItem(const SessionPtr& session, const QJsonObject& item, bool completed);
    void hydrateHistory(const SessionPtr& session, const QJsonObject& thread);
    void hydrateConversation(const SessionPtr& session, bool loadOlder = false);
    void loadHistoryPage(const SessionPtr& session);
    void loadDaemonHistoryPage(const SessionPtr& session, bool newer = false,
                               int turnLimitOverride = 0);
    void scheduleLatestBackfill(const SessionPtr& session);
    void catchUpDaemonHistory(const SessionPtr& session);
    void cancelDaemonHistoryCatchup(const SessionPtr& session);
    void failDaemonHistoryCatchup(const SessionPtr& session, const QJsonObject& page,
                                  const QString& error);
    void continueDaemonHistoryCatchup(const SessionPtr& session, const QJsonObject& page);
    void loadLatestWindow(const SessionPtr& session, bool force = false);
    // Shows a conversation selected from another one: its retained window when that
    // is still current, otherwise a fresh newest window.
    void reopenConversation(const SessionPtr& session);
    struct DaemonHistoryPageSlot final {
        QJsonObject page;
        QVariantList projected;
        QString cursor;
        qint64 snapshotCursor{0};
        qint64 projectionRevision{0};
        qsizetype bytes{0};
        bool cached{false};
        bool done{false};
    };
    struct DaemonHistoryBatch final {
        quint64 epoch{0};
        bool initial{false};
        bool newer{false};
        int turnLimit{0};
        int pagesWanted{1};
        int pages{0};
        // One entry per page read, in reading order. A page is requested as soon
        // as the one before it arrives, so several are built at once; these keep
        // them in order until they are merged.
        QVector<DaemonHistoryPageSlot> readPages;
        // Pages still being built, and whether a page request is in flight.
        int projecting{0};
        bool fetching{false};
        // Set once the pages read are known to be the last of the batch.
        bool ended{false};
        QVariantList messages;
        QJsonObject firstPage;
        QJsonObject lastPage;
        QString next;
        // Layout trace: where a lazy load spends its time.
        QElapsedTimer clock;
        int cachedPages{0};
        qint64 readMs{0};
        qint64 measuredMs{0};
        qint64 preparedMs{0};
        qint64 idleMs{0};
        // The session's state serial when the first page was read.
        quint64 stateSerial{0};
    };
    using HistoryPageReceiver =
        std::function<void(const QJsonObject&, const QString&, bool, const QVariantList&)>;
    void refenceDaemonHistory(const SessionPtr& session, bool newer);
    void readDaemonHistoryBatchPageUncached(const SessionPtr& session,
                                            const std::shared_ptr<DaemonHistoryBatch>& batch,
                                            const QString& cursor, qint64 snapshotCursor,
                                            qint64 projectionRevision,
                                            const HistoryPageReceiver& received);
    static void releasePageWaiters(Session& session, bool newer, bool cached);
    void readDaemonHistoryBatchPage(const SessionPtr& session,
                                    const std::shared_ptr<DaemonHistoryBatch>& batch,
                                    const QString& cursor, qint64 snapshotCursor,
                                    qint64 projectionRevision);
    void finishDaemonHistoryBatch(const SessionPtr& session,
                                  const std::shared_ptr<DaemonHistoryBatch>& batch);
    void advanceDaemonHistoryBatch(const SessionPtr& session,
                                   const std::shared_ptr<DaemonHistoryBatch>& batch);
    // A batch merged into the session's window, computed off the GUI thread
    // against `basis`, a snapshot of the session's messages.
    struct PreparedDaemonWindow final {
        QString readingKey;
        QVector<QVariantMap> basis;
        QVector<QVariantMap> bounded;
        QVector<QVariantMap> untrimmed;
        transcript_window::TrimResult trim;
        QVariantList projected;
        QSet<QString> retainedTurns;
        QVariantList prefix;
        bool appended{false};
        QList<QPair<int, QVariantMap>> updates;
        // Outstanding requests the journal shows were already decided or expired.
        QSet<QString> settledPending;
    };
    static PreparedDaemonWindow
    prepareDaemonWindow(const QVariantList& batchMessages, const QVector<QVariantMap>& basis,
                        const QSet<QString>& pendingQuestionKeys, bool initial, bool newer,
                        const QHash<QString, qint64>& liveRowCursors, qint64 snapshotCursor,
                        int messageLimit, qsizetype byteLimit, const QString& readingKey);
    void prepareDaemonHistoryBatch(const SessionPtr& session,
                                   const std::shared_ptr<DaemonHistoryBatch>& batch);
    void applyDaemonHistoryBatch(const SessionPtr& session, const DaemonHistoryBatch& batch,
                                 const PreparedDaemonWindow& prepared);
    void whenTranscriptIdle(std::function<void()> run);
    void runIdleWaiters();
    bool transcriptInputActive_{false};
    bool transcriptScrolling_{false};
    QTimer historyTrimSettle_;
    [[nodiscard]] int historyWindowLimit(const Session& session) const;
    [[nodiscard]] qsizetype historyWindowByteLimit() const;
    [[nodiscard]] int historyBatchLimit(const Session& session,
                                        const DaemonHistoryBatch& batch) const;
    [[nodiscard]] qsizetype historyBatchByteLimit(const Session& session,
                                                  const DaemonHistoryBatch& batch) const;
    // Trims a window grown while scrolling back to its budget, centred on the
    // reader's row. Emits the new window only for the conversation on screen.
    void trimDaemonHistoryWindow(const SessionPtr& session, bool emitWindow);
    void installDaemonWindow(const SessionPtr& session, const QVector<QVariantMap>& bounded);
    void resumeNewerAfterTrim(const SessionPtr& session, const QVector<QVariantMap>& untrimmed,
                              qsizetype retained);
    void resumeOlderAfterTrim(const SessionPtr& session, const QVector<QVariantMap>& untrimmed,
                              const QVector<QVariantMap>& bounded);
    QList<std::function<void()>> idleWaiters_;
    QTimer idleSettle_;
    QTimer idleDeadline_;
    void pruneDaemonHistory();
    void collectCachedTranscripts(std::vector<transcript_cache::Entry>& entries);
    static void releaseCachedTranscript(Session& session);
    void schedulePreload();
    void preloadNext();
    QTimer preloadTimer_;
    SessionPtr preloading_;
    // Conversations already read ahead; a released one waits to be opened.
    QSet<QString> preloaded_;
    transcript_cache::Registration cacheRegistration_{
        [this](std::vector<transcript_cache::Entry>& entries) {
            collectCachedTranscripts(entries);
        }};
    void prefetchDaemonHistory(const SessionPtr& session);
    void prefetchDaemonHistoryPage(const SessionPtr& session, bool newer);
    static void clearDaemonHistoryCache(Session& session);
    static void cacheDaemonHistoryPage(Session& session, bool newer, const QString& cursor,
                                       qint64 snapshotCursor, qint64 projectionRevision,
                                       const QJsonObject& page, const QVariantList& messages,
                                       qsizetype bytes);
    void copyDaemonHistoryPage(const SessionPtr& session, int generation);
    void emitHistoryState(const SessionPtr& session);
    void readHistoryPage(const SessionPtr& session, const QString& cursor,
                         std::function<void(QJsonArray, QString, QString)> callback);
    void copyHistoryPage(const SessionPtr& session, int generation);
    void emitConfiguration(const SessionPtr& session);
    // The shared body of the two public configuration calls; `remember` keeps the choice for
    // new conversations.
    void sendTeamAgent(const SessionPtr& session, const QString& teamId, const QString& provider,
                       const QString& model, const QString& effort, const QString& permission,
                       const QVariantMap& changes, bool remember,
                       std::function<void(const QString&)> finish);
    // Whether the user picked a provider, model or effort in this change, even the running one.
    enum class AgentChoice { Picked, Unchanged };
    void applyConfiguration(const SessionPtr& session, const QString& model, const QString& effort,
                            const QString& permission, const QString& provider,
                            const QVariantMap& changes, AgentChoice choice, bool remember,
                            std::function<void(const QString&)> finish);
    // Whether the agent of provider offers its compact command in this conversation now.
    void noteCompactSupport(const SessionPtr& session, const QString& provider, bool supported);
    // A conversation with no turn yet whose provider the user did not pick moves to one the
    // machine can run when its remembered one cannot. Returns whether it moved.
    bool settleDefaultProvider(const SessionPtr& session);
    // Reads the model list again once a provider that could not start a turn is set up: what
    // the list said of it before no longer holds.
    void reloadModelsAfterSetup();
    void emitUsageSnapshot(const SessionPtr& session);
    void emitBackgroundTasks(const SessionPtr& session);
    void refreshBackgroundTaskMetadata(const SessionPtr& session);
    void updateBackgroundTaskProjection(const SessionPtr& session, const QVariantList& tasks);
    void callBackgroundTask(const QString& worktreePath, const QString& taskId,
                            const QString& action, const QJsonObject& parameters = {});
    int appendMessage(const SessionPtr& session, QVariantMap message);
    // Moves turnStartedAt to a user row's send time; true when it moved.
    bool noteUserMessage(const SessionPtr& session, const QVariantMap& entry);
    // Removes the local copy of a sent prompt the daemon never journaled.
    void removeLocalUserMessage(const SessionPtr& session, const QString& clientMessageId);
    [[nodiscard]] int messageIndexForItem(const SessionPtr& session, const QString& itemId);
    void updateMessage(const SessionPtr& session, int index, QVariantMap message);
    void appendAgentDelta(const SessionPtr& session, const QString& itemId, const QString& delta);
    void flushAgentDelta(const SessionPtr& session, const QString& itemId,
                         quint64 selectionGeneration = 0);
    void flushAgentDeltas(const SessionPtr& session);
    void publishDeferredFinal(const SessionPtr& session);
    void dismissPendingQuestions(const SessionPtr& session);
    void updateState(const SessionPtr& session, const QString& status, bool running);
    // Lays compacting or thinking over the status of a running conversation.
    static void applyActivity(const SessionPtr& session);
    void endThoughts(const SessionPtr& session);
    void setWorkingDetail(const SessionPtr& session, const QString& detail);
    // `code` is the daemon's runtime.error code (ADR 0110), when it gave one.
    // A coded error (ADR 0110) keeps the provider's words and the failed turn's model.
    void failSession(const SessionPtr& session, const QString& error, const QString& code = {},
                     const QString& model = {});
    void recordSessionError(const SessionPtr& session, const QString& error, bool notify,
                            const QString& code = {}, const QString& model = {},
                            bool refresh = true);
    void syncConversationTitle(const SessionPtr& session);
    void syncArchived(const SessionPtr& session);
    void applyDaemonArchiveState(const SessionPtr& session, bool archivedByDaemon);
    void selectAwayFromArchived(const SessionPtr& session);
    // Writes the workspace's conversations to the settings. While a daemon catalog is applied,
    // the writes and the list and activity signals wait for the next event-loop turn, once per
    // workspace: a catalog of thousands of conversations would otherwise write each workspace and
    // rebuild each list again for every one of them.
    void persistWorkspace(const QString& path) const;
    void writeWorkspace(QSettings& settings, const QString& path) const;
    void notifyConversationsChanged(const QString& path);
    void notifyActivityChanged();
    void writeDeferredWorkspaces();
    void flushDeferredUpdates();
    void snapshotTurnWorktrees(const SessionPtr& session);
    void captureTurnWorktrees(const SessionPtr& session);
    // Calls `done(ok, paths)` once, asynchronously when git runs.
    void listRepositoryWorktrees(const QString& cwd,
                                 std::function<void(bool, const QStringList&)> done);
    [[nodiscard]] static bool turnMentionsPath(const SessionPtr& session, const QString& turnId,
                                               const QString& path);
    [[nodiscard]] static QString mainCheckoutPath(const QStringList& worktrees);
    void updateRestoreState(const SessionPtr& session);
    void selectSessionGeneration(const SessionPtr& session);
    bool markSeen(const SessionPtr& session);
    [[nodiscard]] bool isActiveSession(const SessionPtr& session) const;
    [[nodiscard]] bool isShownSession(const SessionPtr& session) const;
    void applyModelOverride(QJsonObject& params, bool includeEffort) const;
    // Work report reads that failed, often because the daemon had not listed its sessions yet.
    // Each is tried once more when the daemon finishes restoring.
    QSet<QString> workReportReadsToRetry_;
    // This computer's canonical path, or the remote host's path cleaned lexically.
    [[nodiscard]] QString normalizedPath(const QString& path) const;
    // A path on This Mac, canonical; normalizedPath() for a remote host is lexical only.
    [[nodiscard]] static QString localPath(const QString& path);
    [[nodiscard]] mcp_media::Machine rowMachine() const noexcept {
        return remoteHost_ ? mcp_media::Machine::Other : mcp_media::Machine::This;
    }
    bool remoteHost_{false};
    QString storageScope_;

    CodexAppServer* server_{nullptr};
    // The server may outlive the manager (or, as its child, be destroyed after the members its
    // callbacks use); callbacks given to it go through this so they stop once the manager goes.
    CallbackGuard callbackGuard_;
    using ServerCallback = CallbackGuard::Callback;
    void serverCall(const QString& method, const QJsonObject& params, ServerCallback done);
    void serverReadDaemonTranscriptWindow(const QString& sessionId, const QJsonObject& params,
                                          ServerCallback done, bool preserveLiveBuffer = false);
    void serverExecutionWorktreeCommand(const QString& sessionId, const QString& type,
                                        const QJsonObject& payload, ServerCallback done);
    void serverSetDaemonSessionArchived(const QString& sessionId, bool archived,
                                        ServerCallback done);
    void serverReadDaemonActivityGroup(const QString& sessionId, const QJsonObject& params,
                                       ServerCallback done);
    void serverMarkDaemonSessionSeen(const QString& sessionId, qint64 cursor, ServerCallback done);
    void serverMarkDaemonSessionDone(const QString& sessionId, ServerCallback done);
    void serverFinishDaemonTranscriptCatchup(const QString& sessionId, const QJsonObject& page,
                                             ServerCallback done);
    CodexRateLimits* rateLimits_{nullptr};
    ProviderRuntimeStatus* providerStatus_{nullptr};
    std::unique_ptr<ConversationWorktreeStore> worktreeStore_;
    QHash<QString, SessionPtr> sessions_;
    QHash<QString, QVector<SessionPtr>> conversationsByPath_;
    TeamAgentSender teamAgentSender_;
    QVariantMap teamMembers_;
    QHash<QString, SessionPtr> sessionsByThread_;
    QHash<QString, QSet<QString>> deletedThreadsByPath_;
    int deferUpdates_{0};
    bool deferredFlushScheduled_{false};
    mutable QSet<QString> deferredWorkspaces_;
    QSet<QString> deferredConversationPaths_;
    bool deferredActivity_{false};
    QHash<QString, qint64> deletedDaemonGenerations_;
    QVariantList models_;
    // The answer being read; models_ stays whole until it is complete.
    QVariantList incomingModels_;
    bool loadingModels_{false};
    // A provider was set up while the list was being read: read it once more.
    bool modelsStale_{false};
    // The setup guide each provider last had (its id), of those that had one.
    QHash<QString, QString> setupGuides_;
    QString modelOverride_;
    QString effortOverride_;
    QString activePath_;
    std::function<QString()> shownWorktree_;
    quint64 nextSelectionGeneration_{0};
    bool restoring_{false};
};

} // namespace faifocode
