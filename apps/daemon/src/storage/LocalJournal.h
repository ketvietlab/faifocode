#pragma once

#include "storage/AgentMessageRecord.h"
#include "storage/ConversationReviewer.h"
#include "storage/JournalRetentionPolicy.h"
#include "storage/JournalSizePolicy.h"
#include "storage/JournalSpace.h"
#include "storage/JournalStorageOptions.h"
#include "storage/ScheduleRecord.h"
#include "storage/SessionPreparation.h"

#include "storage/HistoryCut.h"
#include "storage/TeamRounds.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QHash>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QVariant>

namespace faifocode::daemon {

class BackgroundTaskLedger;

struct StoredSession final {
    QString id;
    QString worktreePath;
    QString adapter;
    QString threadId;
    QString turnId;
    QString state;
    qint64 generation{1};
    qint64 lastCursor{0};
    qint64 currentTurnSequence{0};
    QString title;
    qint64 configurationRevision{1};
    QString model;
    QString effort;
    QString executionPolicy{QStringLiteral("ask")};
    QString mode{QStringLiteral("default")};
    // JSON object: provider id -> {"thread_id", "retired_thread_ids"} for providers this
    // conversation has used besides the current one (whose thread is threadId). Earlier daemons
    // also stored a "seen_cursor" number per provider; it is read and ignored.
    QString providerThreads{QStringLiteral("{}")};
    // Desktop sidebar read marker. Unread completed turns when lastSeenCursor < lastCursor.
    qint64 lastSeenCursor{0};
    // UTC ISO time of the latest user.message, empty before the first turn. Desktop and phones
    // list conversations and repositories by it, so every client shows the same order.
    QString lastTurnStartedAt;
    // Independent of provider/process generation and filesystem content revisions.
    qint64 contextRevision{1};
    // Requested native auto-compaction window. Zero inherits provider configuration.
    qint64 compactWindow{0};
    // UTC ISO time the conversation was archived, empty when it is not. Written only by
    // setSessionArchived; upsertSession leaves it as it is.
    QString archivedAt;
    // The user's labels for this conversation, in the order they were added. Written only by
    // setSessionTags; upsertSession leaves them as they are.
    QStringList tags;
    // #125: the last turn ended asking the user to approve or decide. Written only by
    // setSessionAwaitingReply; upsertSession leaves it as it is.
    bool awaitingReply{false};
    // Navigation placement is independent of execution. nullopt is legacy/unknown; an
    // engaged empty value means the conversation was explicitly created without a repository.
    std::optional<QString> sidebarRepository{std::nullopt};
    QString conversationPath;
};

// One command a paired device sent this Mac through the relay that could change something
// (#86): who sent it, what it was and how it ended. The relay keeps its own record; this one
// stays on the Mac.
struct RemoteCommandAudit final {
    QString commandId;
    QString kind;
    // As the command's content names it; the result code says whether its signature was
    // verified against a pinned device.
    QString deviceId;
    int deviceKeyVersion{0};
    QString sessionId;
    QString resultCode;
    QDateTime recordedAt;
    // ADR 0116 §5: the team a team command acted on, which names no conversation.
    QString teamId;
};

// One staged fork's read snapshot and copy position. Destroying it releases the snapshot;
// an unfinished copy is recovered as purge work when the journal next opens.
struct ForkCopy final {
    ForkCopy() = default;
    ForkCopy(const ForkCopy&) = delete;
    ForkCopy& operator=(const ForkCopy&) = delete;
    ~ForkCopy();
    QString readerName;
    QString sourceId;
    qint64 sourceGeneration{0};
    QString forkId;
    qint64 forkGeneration{1};
    qint64 lastCursor{0};
    qint64 currentTurnSequence{0};
    int table{0};
    QVariantList after;
    qint64 copiedRows{0};
    // The source's activity_files were still being listed when the snapshot was taken.
    bool filesPending{false};
    bool settled{false};
};

struct SessionHead final {
    qint64 generation{0};
    qint64 cursor{0};
};

struct StagedAttachment final {
    QString id;
    QString name;
    QString mediaType;
    QByteArray bytes;
    qint64 revision{1};
    qint64 totalBytes{0};
    int chunkCount{0};
    QString digestSha256;
    QString status;
};

struct SessionTombstone final {
    QString sessionId;
    qint64 generation{0};
    qint64 lifecycleRevision{0};
    QString operationId;
    QString deletedAt;
};

struct SessionTombstonePage final {
    QJsonArray tombstones;
    QJsonObject next;
};

struct EventReplayPage final {
    QJsonArray events;
    qint64 nextCursor{0};
};

struct TranscriptPage final {
    QJsonArray events;
    qint64 snapshotCursor{0};
    qint64 earliestTurnSequence{0};
    bool hasMoreBefore{false};
    // When the byte/event budget cuts a page, the oldest events are dropped so the newest tail
    // survives; firstCursor is the oldest cursor kept, and older content in the page's turns
    // was cut (truncated == true).
    bool truncated{false};
    qint64 firstCursor{0};
};

// A bounded suffix, not a claim that the first turn/item is fully loaded.
struct TranscriptWindow final {
    QJsonArray events;
    QJsonArray partialItems;
    qint64 snapshotCursor{0};
    qint64 projectionRevision{0};
    qint64 beforeCursor{0};
    bool hasMoreBefore{false};
    // Last event cursor of the page (exclusive continuation for after_cursor paging) and
    // whether a newer projected event exists at or below snapshotCursor.
    qint64 afterCursor{0};
    bool hasMoreAfter{false};
    bool partialFirstTurn{false};
    QString errorCode;
    QString errorMessage;
};

struct LargeEventFragment final {
    QString transferId;
    QString eventType;
    QString itemId;
    QString digestSha256;
    QByteArray data;
    qint64 offset{0};
    qint64 totalBytes{0};
    qint64 revision{0};
    qint64 nextOffset{0};
    bool complete{false};
    QString errorCode;
    QString errorMessage;
};

// ADR 0114: one entry of a team's append-only Updates log.
struct TeamUpdateRecord final {
    qint64 id{0};
    qint64 teamId{0};
    QString at;
    QString actor;
    QString kind;
    QString taskId;
    QString text;
    QJsonObject data;
    // Starts the leader's digest (ADR 0114 §7); other updates ride along.
    bool actionable{false};
    bool digested{false};
};

class LocalJournal final {
  public:
    // 2: mcpToolCall metadata-only projection with sanitized argument summaries (ADR 0008).
    static constexpr int currentCloudProjectionPolicyVersion = 2;
    explicit LocalJournal(const QString& path);
    ~LocalJournal();

    LocalJournal(const LocalJournal&) = delete;
    LocalJournal& operator=(const LocalJournal&) = delete;

    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] QString errorString() const;
    [[nodiscard]] QString databasePath() const { return database_.databaseName(); }
    // Uses the journal connection so terminal state, outbox and wake acceptance
    // share the same durable transaction boundary.
    [[nodiscard]] BackgroundTaskLedger backgroundTasks() const;

    bool upsertSession(const StoredSession& session);
    // Inactive allocations have no sessions/events row until activation.
    bool prepareSession(SessionPreparation& preparation, QString* error = nullptr);
    [[nodiscard]] std::optional<SessionPreparation>
    sessionPreparation(const QString& sessionId) const;
    [[nodiscard]] QList<SessionPreparation> sessionPreparations() const;
    bool pruneSessionPreparations(qint64 nowMs, int limit = 128);
    bool activatePreparedSession(const StoredSession& session, const QString& owner, qint64 nowMs,
                                 QString* error = nullptr);
    bool discardPreparedSession(const QString& sessionId, const QString& owner, qint64 nowMs,
                                QString* error = nullptr);

    // Advances last_seen_cursor with MAX so stale callers cannot move it backwards.
    bool markSessionSeen(const QString& sessionId, qint64 generation, qint64 cursor);
    // The last event a client that read through cursor has nothing left to read in: cursor
    // itself, or the end of the bookkeeping events (ReadMarker.h) that directly follow it.
    [[nodiscard]] qint64 readThrough(const QString& sessionId, qint64 generation,
                                     qint64 cursor) const;
    bool deleteSession(const QString& sessionId, qint64 generation, QString* error = nullptr);
    bool deleteSession(const QString& sessionId, qint64 generation, const QString& operationId,
                       qint64 lifecycleRevision, QString* error = nullptr,
                       const QJsonArray& providerTargets = {});
    // One bounded pass over deleted generations' remaining history (ADR 0093). A busy
    // writer defers the pass; it commits all of its progress or none of it.
    // One bounded pass indexing a session's activity behind its history (ADR 0097).
    enum class ActivityBackfill { Idle, Progress, Deferred, Failed };
    ActivityBackfill backfillActivityGroups();
    [[nodiscard]] bool hasPendingActivityBackfill() const;
    enum class HistoryPurge { Idle, Progress, Deferred, Failed };
    // ADR 2026-12-28: cutting the history of a conversation that lives on. writeHistoryCut runs
    // in the refresh's transaction; one pass of purgeHistoryCut deletes a bounded slice and
    // hands back a cut whose rows are gone, for finishHistoryCut after what lies outside the
    // journal is gone too.
    // Every refresh, with or without deleting: transcripts start after this point. A floor of
    // cursor 0 means none; nothing means it could not be read.
    bool writeContextFloor(const QString& sessionId, qint64 generation, const ContextFloor& floor,
                           QString* error);
    [[nodiscard]] std::optional<ContextFloor> contextFloor(const QString& sessionId,
                                                           qint64 generation) const;
    bool writeHistoryCut(const HistoryCut& cut, const QList<HistoryCutThread>& threads,
                         QString* error);
    [[nodiscard]] qint64 historyFloor(const QString& sessionId, qint64 generation) const;
    // Every live conversation's floor, by session id, for the catalog.
    [[nodiscard]] QHash<QString, qint64> historyFloors() const;
    // One pass over the cut after `position` (wrapping). It ends on a full slice, or after
    // `budgetMs` at the next table; the same cut then goes on from there.
    HistoryPurge purgeHistoryCut(HistoryCutPosition* position, std::optional<HistoryCut>* drained,
                                 qint64 budgetMs = 20);
    bool finishHistoryCut(const HistoryCut& cut);
    [[nodiscard]] bool hasPendingHistoryCut() const;
    [[nodiscard]] int pendingHistoryCutCount() const;
    [[nodiscard]] std::optional<QSet<QString>> mediaReferences(const QString& sessionId) const;
    // At most `limit` of them after `afterRow`, in row order. The caller moves on page by
    // page, so that one that cannot be deleted never holds back the others.
    [[nodiscard]] QList<HistoryCutThread> historyCutThreads(qint64 afterRow, int limit) const;
    void completeHistoryCutThread(const QString& provider, const QString& threadId);
    [[nodiscard]] QList<HistoryCutStatus> historyCutStatus(qint64 teamId) const;
    HistoryPurge purgeDeletedSessionHistory();
    [[nodiscard]] bool hasPendingHistoryPurge() const;
    [[nodiscard]] QJsonArray deletionWork(int limit = 64, bool pendingCloudOnly = false,
                                          qint64 afterRow = 0) const;
    [[nodiscard]] std::optional<SessionTombstonePage>
    sessionTombstones(const QJsonObject& after = {}, bool legacy = false) const;
    [[nodiscard]] std::optional<QString> sessionTombstoneSnapshot() const;
    bool completeProviderCleanup(const QString& sessionId, qint64 generation,
                                 const QString& provider, const QString& threadId);
    bool acknowledgeCloudDeletion(const QString& sessionId, qint64 generation,
                                  const QString& operationId);
    // Stores `fork` as a new session holding a copy of the source generation's transcript,
    // running the staged copy below to completion. Fills the fork's cursor counters from the
    // source. The optional synchronous preparation must succeed before the session is stored;
    // its external effects may remain if the subsequent database commit fails. A failure
    // removes everything it staged before returning.
    bool forkSession(const QString& sourceId, qint64 sourceGeneration, StoredSession& fork,
                     QString* error = nullptr,
                     const std::function<bool(QString*)>& beforeCommit = {});
    // A staged fork (ADR 0094) copies history from one read snapshot in bounded passes into
    // an unlisted identity; finishFork stores the session in one transaction. An abandoned
    // or interrupted copy becomes history purge work (ADR 0093).
    enum class ForkStep { Progress, Copied, Deferred, Failed };
    [[nodiscard]] std::unique_ptr<ForkCopy> beginFork(const QString& sourceId,
                                                      qint64 sourceGeneration, StoredSession& fork,
                                                      QString* error);
    ForkStep continueFork(ForkCopy& copy, QString* error);
    bool finishFork(ForkCopy& copy, StoredSession& fork, QString* error,
                    const std::function<bool(QString*)>& beforeCommit = {});
    bool abandonFork(ForkCopy& copy, QString* error = nullptr);
    [[nodiscard]] SessionTombstone sessionTombstone(const QString& sessionId,
                                                    qint64 generation) const;
    // Ownership-sensitive work must distinguish an empty catalog from any read
    // failure, including errors after some rows have already been fetched.
    [[nodiscard]] std::optional<QList<StoredSession>> readSessions() const;
    [[nodiscard]] QList<StoredSession> sessions() const;
    // Records or clears (empty archivedAt) the time this generation was archived.
    bool setSessionArchived(const QString& sessionId, qint64 generation, const QString& archivedAt);
    // Replaces the labels of this generation.
    bool setSessionTags(const QString& sessionId, qint64 generation, const QStringList& tags);
    // #429: the labels this Mac offers, [{label, color}] in order. Until a catalog is stored
    // (or when it cannot be read) the defaults; an empty array is a catalog with no tags.
    [[nodiscard]] QJsonArray tagCatalog();
    bool setTagCatalog(const QJsonArray& catalog);
    bool setSessionAwaitingReply(const QString& sessionId, qint64 generation, bool awaiting);
    // The id of every session, or nullopt when they could not all be read. sessions() returns
    // an empty list on a failed read, which must not pass for every session being deleted.
    [[nodiscard]] std::optional<QSet<QString>> sessionIds() const;
    [[nodiscard]] SessionHead sessionHead(const QString& sessionId) const;
    [[nodiscard]] QStringList worktreePaths() const;
    // Keyset page in catalog path order. The first page starts after an empty string.
    [[nodiscard]] QStringList worktreePathsAfter(const QString& after, int limit,
                                                 bool conversationsOnly) const;
    // Each catalog path with the repository recorded for it, empty when none was recorded.
    [[nodiscard]] QHash<QString, QString> worktreeRepositories() const;
    bool rememberWorktreeRepository(const QString& worktreePath, const QString& repositoryPath);
    qint64 turnContextRevision(const QString& sessionId, qint64 generation,
                               const QString& turnId) const;
    bool recordWorktreeActivity(const StoredSession& session, const QString& path, qint64 cursor);
    QSet<QString> touchedWorktreePaths(const QString& sessionId, qint64 generation) const;
    bool rememberWorktree(const QString& path);
    bool forgetWorktree(const QString& path);
    [[nodiscard]] std::optional<QStringList> removedWorkspaceRepositories() const;
    bool forgetWorkspaceRepository(const QString& repository, const QStringList& worktrees);
    bool restoreWorkspaceRepository(const QString& repository);
    QString conversationPath(const StoredSession& session) const;
    std::optional<QString> conversationSidebarRepository(const StoredSession& session) const;
    bool recordConversationPath(const StoredSession& session);
    bool recordTurnCheckout(const StoredSession& session, qint64 cursor, const QString& path);
    bool recordSessionContext(const StoredSession& session);
    [[nodiscard]] QJsonArray sessionContexts(const QString& sessionId, qint64 generation) const;
    [[nodiscard]] QString recordedTurnCheckoutRoot(const StoredSession& session, qint64 revision,
                                                   qint64 acceptedCursor) const;
    [[nodiscard]] QString transcriptCheckoutRoot(const StoredSession& session, qint64 revision,
                                                 qint64 cursor, const QString& turnId,
                                                 bool requireTurnReceipt = false) const;
    // Context, event, catalog and idempotency result commit in one transaction.
    [[nodiscard]] qint64 switchSessionWorktree(const StoredSession& previous, const QString& target,
                                               const QString& messageId, const QJsonObject& result,
                                               QString* error = nullptr);
    [[nodiscard]] qint64 appendEvent(const QString& sessionId, qint64 generation,
                                     const QString& type, const QJsonObject& payload,
                                     QString* error = nullptr);
    // Persist local turn acceptance before publishing any of its two/three events.
    [[nodiscard]] QJsonArray appendTurnStart(const StoredSession& session,
                                             const QJsonObject& prompt,
                                             const QJsonObject& configuration,
                                             QString* error = nullptr,
                                             const std::optional<QString>& executionSource = {},
                                             const QJsonObject& decisionLaunch = {});
    [[nodiscard]] QJsonObject pendingDecisionLaunch(const StoredSession& session) const;
    [[nodiscard]] bool claimDecisionLaunch(const StoredSession& session);
    [[nodiscard]] QJsonObject decisionTurnEvent(const QString& sessionId, qint64 generation,
                                                qint64 turn, const QString& type) const;
    [[nodiscard]] std::optional<bool> hasBackgroundWakeHoldNotice(const QString& sessionId,
                                                                  qint64 generation,
                                                                  const QString& eventId) const;
    // The overloads without maxBytes cap a page at protocol::maximumReplayPayloadBytes. They are
    // overloads so that this header does not need the daemon protocol.
    [[nodiscard]] QJsonArray eventsAfter(const QString& sessionId, qint64 generation, qint64 cursor,
                                         int limit = 500) const;
    [[nodiscard]] QJsonArray eventsAfter(const QString& sessionId, qint64 generation, qint64 cursor,
                                         int limit, qsizetype maxBytes) const;
    [[nodiscard]] bool recordsCompletedFileAccess(const QString& sessionId, qint64 generation,
                                                  const QString& absolutePath) const;
    // False for an event a fork copied from its source: it grants no file access here.
    [[nodiscard]] bool ownsResourceEvent(const QString& sessionId, qint64 generation,
                                         qint64 cursor) const;
    // True when the newest turn.started has no turn.completed after it.
    [[nodiscard]] bool hasOpenTurn(const QString& sessionId, qint64 generation) const;
    [[nodiscard]] EventReplayPage compactedEventsAfter(const QString& sessionId, qint64 generation,
                                                       qint64 cursor, int limit) const;
    [[nodiscard]] EventReplayPage compactedEventsAfter(const QString& sessionId, qint64 generation,
                                                       qint64 cursor, int limit,
                                                       qsizetype maxBytes) const;
    [[nodiscard]] TranscriptPage transcriptPage(const QString& sessionId, qint64 generation,
                                                qint64 beforeTurnSequence, int turnLimit,
                                                qint64 beforeCursor = 0) const;
    [[nodiscard]] TranscriptWindow transcriptWindow(const QString& sessionId, qint64 generation,
                                                    qint64 beforeCursor = 0,
                                                    qint64 snapshotCursor = -1,
                                                    qint64 projectionRevision = -1,
                                                    int turnLimit = 3, int eventLimit = 128) const;
    [[nodiscard]] TranscriptWindow restoreTranscriptWindow(const QString& sessionId,
                                                           qint64 generation, qint64 beforeCursor,
                                                           qint64 snapshotCursor, int turnLimit = 3,
                                                           int eventLimit = 128) const;
    // Pages forward from an exclusive event cursor inside a fenced snapshot/projection.
    [[nodiscard]] TranscriptWindow
    transcriptWindowAfter(const QString& sessionId, qint64 generation, qint64 afterCursor,
                          qint64 snapshotCursor, qint64 projectionRevision, int turnLimit = 3,
                          int eventLimit = 128) const;
    // Summary projection and bounded, revision-fenced on-demand group events.
    [[nodiscard]] QJsonObject activitySummaryEvent(const QJsonObject& event) const;
    [[nodiscard]] QJsonArray activitySummaryEvents(const QJsonArray& events) const;
    // What detail retention reduced in one turn: counts by kind and the bytes it freed. Empty
    // when the turn still holds all of its detail.
    [[nodiscard]] QJsonObject turnDetailTrimmed(const QString& sessionId, qint64 generation,
                                                qint64 turnSequence) const;
    [[nodiscard]] QJsonObject activityGroupPage(const QString& sessionId, qint64 generation,
                                                const QJsonObject& params) const;
    static constexpr int maximumTranscriptWindowTurns = 20;
    [[nodiscard]] LargeEventFragment largeEventFragment(const QString& sessionId, qint64 generation,
                                                        const QString& transferId, qint64 offset,
                                                        int maximumBytes = 128 * 1024) const;
    [[nodiscard]] QJsonObject retainedEventPayload(const QString& sessionId, qint64 generation,
                                                   const QJsonObject& event) const;
    [[nodiscard]] qint64 earliestCursor(const QString& sessionId, qint64 generation) const;
    [[nodiscard]] qint64 earliestCompactedCursor(const QString& sessionId, qint64 generation) const;
    [[nodiscard]] bool containsMediaReference(const QString& sessionId, qint64 generation,
                                              const QString& reference) const;
    // The tail of one command's output (64 KiB, 40 lines), read on demand by a phone.
    [[nodiscard]] QJsonObject commandOutput(const QString& sessionId, qint64 generation,
                                            qint64 turnSequence, const QString& itemId) const;
    [[nodiscard]] QJsonObject commandResult(const QString& messageId) const;
    bool storeCommandResult(const QString& messageId, const QJsonObject& result);
    // For an operation whose outcome is recorded in two steps: a provisional result before
    // the side effect, then the real one once it is known.
    bool replaceCommandResult(const QString& messageId, const QJsonObject& result);
    // Records how a remote command ended. A redelivered command keeps the row of its first
    // outcome, so the record shows what was done once.
    bool recordRemoteCommand(const RemoteCommandAudit& entry);
    // Newest first, at most `limit`, only those of deviceId unless it is empty; nullopt on a
    // failed read, with errorString() set.
    [[nodiscard]] std::optional<QList<RemoteCommandAudit>> remoteCommands(const QString& deviceId,
                                                                          int limit) const;
    // The journal's pages (#128); nullopt on a failed read, with errorString() set.
    [[nodiscard]] std::optional<journal_space::Usage> space() const;
    // Advisory file lengths and filesystem availability, sampled without scanning content.
    // Excludes media/backups; nullopt for unavailable/non-file journals.
    [[nodiscard]] std::optional<QJsonObject> diskUsage() const;
    // Returns up to `maximumPages` free pages to the disk when the journal is on incremental
    // vacuum and holds at least minimumReclaimPages of them, then checkpoints the log so the
    // file shrinks (again at the next call when a reader held that back): how many it returned,
    // nullopt on a failed write. A batch is one short write, so it can run between turns.
    static constexpr qint64 minimumReclaimPages = 256;
    std::optional<qint64> reclaimFreePages(qint64 maximumPages);
    // Missing settings use defaults; invalid stored settings disable automatic detail pruning.
    [[nodiscard]] std::optional<JournalRetentionPolicy> retentionPolicy() const;
    [[nodiscard]] std::optional<JournalSizePolicy> sizePolicy() const;
    bool setSizePolicy(const JournalSizePolicy& policy, qint64 expectedRevision);
    bool setRetentionPolicy(const JournalRetentionPolicy& policy, qint64 expectedRevision);
    [[nodiscard]] std::optional<JournalStorageOptions> storageOptions() const;
    bool setStorageOptions(const JournalStorageOptions& options, qint64 expectedRevision);
    // ADR 0139: whether resting conversations compact while their cache is warm. A missing
    // row is the default (on, revision 0); nullopt only when the row cannot be read.
    struct AgentOptions final {
        bool idleCompaction{true};
        // A finished turn above this many context tokens hands over to a new context; 0: off.
        qint64 handoverTokens{0};
        qint64 revision{0};
    };
    [[nodiscard]] std::optional<AgentOptions> agentOptions() const;
    bool setAgentOptions(const AgentOptions& options, qint64 expectedRevision);
    // The last Compact now run (ADR 0108): an empty object when none has finished.
    [[nodiscard]] std::optional<QJsonObject> lastCompaction() const;
    bool recordCompaction(const QDateTime& completedAt, qint64 beforeBytes, qint64 afterBytes);
    std::optional<qint64> pruneConfiguredReplayDetails(const QDateTime& now, int maximumRows = 128);
    // Counts detail sweeps that reached the end of the replay rows (or had nothing to scan
    // because detail is kept forever), and how far the current one has come, from 0 to 1.
    [[nodiscard]] qint64 completedDetailSweeps() const { return completedDetailSweeps_; }
    [[nodiscard]] double detailSweepProgress() const;
    // Scan at most maximumRows replay rows per idle pass, retaining the last usage sample
    // of each type in old, acknowledged completed turns outside the newest 20 turns.
    // Also trim eligible completed command output to UTF-8 head/tail with an explicit marker.
    // Returns changed rows, or nullopt on error. The scan resumes in the next call.
    std::optional<qint64> pruneReplayDetails(const QDateTime& olderThan, int maximumRows = 128);
    // Each tasks.changed replaces the one before it. Removes from the replay projection those a
    // newer one replaced and every client acknowledged; the newest of a conversation always
    // stays (ADR 2026-12-27). Returns nullopt on an error; a pass another writer held up
    // removes nothing and is repeated by the next one.
    struct TaskSnapshotPass final {
        int rows{0};
        qint64 bytes{0};
        // The sweep over the conversations has not reached its end: call again soon.
        bool more{false};
    };
    static constexpr int taskSnapshotPassRows = 32;
    static constexpr qint64 taskSnapshotPassBytes = 1024 * 1024;
    // No further row or conversation is taken up after this long; every pass does at least one.
    static constexpr qint64 taskSnapshotPassMs = 10;
    std::optional<TaskSnapshotPass>
    pruneSupersededTaskSnapshots(int maximumRows = taskSnapshotPassRows,
                                 qint64 maximumBytes = taskSnapshotPassBytes,
                                 qint64 maximumMs = taskSnapshotPassMs);
    // SQLite copies the log back into the file inside the commit that fills it. JournalCheckpoint
    // turns that off on this connection for one copy of its own. Resuming twice is harmless.
    bool suspendCheckpoints();
    bool resumeCheckpoints();
    // Every commit waits until the disk has it (synchronous=FULL). Between these two calls, both
    // made outside a transaction, one does not: a power loss may undo it, and the journal stays
    // consistent. Restoring reads the setting back. Where that fails it replaces the connection,
    // and where that fails too it leaves the journal closed and returns false: nothing is written
    // until the next of these calls has opened it with every commit waiting again.
    bool relaxCommits();
    bool restoreCommits();
    // Stores a bounded preview of an image the detail pass compacts and returns its media
    // reference, or an empty object to keep the caption only (#128). Unset means caption only.
    using ImagePreviewWriter =
        std::function<QJsonObject(const QByteArray& image, const QString& sessionId)>;
    void setImagePreviewWriter(ImagePreviewWriter writer) { imagePreview_ = std::move(writer); }
    bool beginAttachment(const QString& sessionId, qint64 generation, const QString& attachmentId,
                         qint64 expectedRevision, const QString& name, const QString& mediaType,
                         qint64 totalBytes, int chunkCount, const QString& digestSha256,
                         QString* error = nullptr);
    bool appendAttachmentChunk(const QString& sessionId, qint64 generation,
                               const QString& attachmentId, qint64 expectedRevision, int chunkIndex,
                               const QByteArray& bytes, const QString& digestSha256,
                               QString* error = nullptr);
    bool commitAttachment(const QString& sessionId, qint64 generation, const QString& attachmentId,
                          qint64 expectedRevision, QString* error = nullptr);
    bool cancelAttachment(const QString& sessionId, qint64 generation, const QString& attachmentId,
                          qint64 expectedRevision, QString* error = nullptr);
    [[nodiscard]] StagedAttachment attachment(const QString& sessionId, qint64 generation,
                                              const QString& attachmentId) const;
    [[nodiscard]] QJsonObject cloudEvent(const QString& sessionId, qint64 generation,
                                         qint64 cursor) const;
    [[nodiscard]] int cloudEventProjectionPolicyVersion(const QString& sessionId, qint64 generation,
                                                        qint64 cursor) const;
    bool storeCloudEvent(const QString& sessionId, qint64 generation, qint64 cursor,
                         const QJsonObject& event,
                         int projectionPolicyVersion = currentCloudProjectionPolicyVersion);
    // Invalidation is exact and synchronous; ACK cache reclamation is eventual/bounded.
    bool discardCloudEvent(const QString& sessionId, qint64 generation, qint64 cursor);
    bool prepareCloudEventUpload(const QJsonArray& envelopes);
    bool acknowledgeCloudEventUpload(const QString& scope, const QString& sessionId,
                                     qint64 generation, const QJsonArray& envelopes,
                                     qint64 acceptedThrough);
    [[nodiscard]] qint64 cloudUploadCursor(const QString& scope, const QString& sessionId,
                                           qint64 generation) const;
    bool pruneAcknowledgedCloudEvents();
    bool acknowledgeCursor(const QString& clientId, const QString& sessionId, qint64 generation,
                           qint64 cursor);
    // Eventual age/cap cleanup for metadata and unreferenced payloads. Each metadata table
    // has an independent transactional 256-row/1-MiB deletion budget per pass (ADR 0050).
    static constexpr int commandResultRetentionDays = 7;
    static constexpr int maximumCommandResults = 10000;
    static constexpr int tombstoneRetentionDays = 90;
    static constexpr int remoteCommandRetentionDays = 90;
    static constexpr int maximumRemoteCommands = 10000;
    bool pruneRetention();
    // Opportunistic bounded orphan maintenance; busy transactions defer without advancing.
    bool pruneLargePayloadGarbage();
    // Physical raw delivery cleanup is eventual; ACK and its retry queue commit together.
    bool pruneAcknowledgedEvents();
    // Expired staging identities remain reserved until bounded chunk cleanup finishes.
    bool purgeExpiredAttachments();
    // The latest background task snapshot of each session that reported one.
    bool storeBackgroundTasks(const QString& sessionId, qint64 generation, const QJsonArray& tasks);
    [[nodiscard]] QHash<QString, QJsonArray> backgroundTaskSnapshots() const;

    // ADR 0027: host-unique conversation numbers. A number is an alias of a session generation;
    // deletion releases it into a quarantine before it can name another conversation.
    static constexpr int conversationNumberQuarantineDays = 30;
    [[nodiscard]] QString conversationNumber(const QString& sessionId, qint64 generation) const;
    QString assignConversationNumber(const QString& sessionId, qint64 generation,
                                     QString* error = nullptr);
    [[nodiscard]] std::optional<std::pair<QString, qint64>>
    sessionForConversationNumber(const QString& number) const;
    // Session id -> number for every conversation that holds one.
    [[nodiscard]] QHash<QString, QString> conversationNumbers() const;
    // ADR 0027: agent-to-agent messages.
    bool insertAgentMessage(const AgentMessageRecord& message, QString* error = nullptr);
    bool updateAgentMessage(const AgentMessageRecord& message, QString* error = nullptr);
    // Local UI authorization of exactly these held messages. All-or-nothing, generation fenced.
    bool authorizeAgentMessages(const QString& sessionId, qint64 generation, const QStringList& ids,
                                const QString& authorizationId, QString* error = nullptr);
    // Claim either an authorized batch or a single durable Planning assignment before opening
    // its turn. The journal lets recovery distinguish a pending turn from an already opened one.
    bool claimAgentRelease(const QList<AgentMessageRecord>& messages, qint64 turnSequence,
                           QString* error = nullptr);
    [[nodiscard]] std::optional<bool>
    agentReleaseJournaled(const AgentMessageRecord& message) const;
    [[nodiscard]] std::optional<AgentMessageRecord> agentMessage(const QString& id) const;
    // Messages addressed to a conversation in the given states, oldest first.
    [[nodiscard]] QList<AgentMessageRecord>
    agentMessagesTo(const QString& sessionId, qint64 generation, const QStringList& states) const;
    // The latest messages a conversation sent or received, newest first.
    [[nodiscard]] QList<AgentMessageRecord> agentMessagesOf(const QString& sessionId,
                                                            qint64 generation, int limit) const;
    // Current-generation senders with at least one unexpired, unanswered expect-reply message.
    [[nodiscard]] QSet<QString>
    sessionsAwaitingAgentReply(const QDateTime& when = QDateTime::currentDateTimeUtc()) const;
    // Turns started automatically by messages of one chain, or for one receiver since a time.
    [[nodiscard]] int automaticAgentTurnsInChain(const QString& chainId) const;
    [[nodiscard]] int automaticAgentTurnsSince(const QString& sessionId, qint64 generation,
                                               const QDateTime& since) const;
    // Messages one sender has queued or held for one receiver that it has not received yet.
    [[nodiscard]] int undeliveredAgentMessages(const QString& fromSession, qint64 fromGeneration,
                                               const QString& toSession, qint64 toGeneration) const;
    [[nodiscard]] QList<AgentMessageRecord> overdueAgentRequests(const QDateTime& now) const;
    [[nodiscard]] QStringList sessionsWithQueuedAgentMessages() const;
    // ADR 0067: the conversation that reviews another's finished turns.
    bool setConversationReviewer(const ConversationReviewer& reviewer, QString* error = nullptr);
    bool clearConversationReviewer(const QString& sessionId, QString* error = nullptr);
    [[nodiscard]] std::optional<ConversationReviewer>
    conversationReviewer(const QString& sessionId) const;
    // Whether the conversation reviews another conversation's turns.
    [[nodiscard]] bool isConversationReviewer(const QString& sessionId) const;
    // Review requests a conversation sent in one chain of turns.
    [[nodiscard]] int reviewRequestsInChain(const QString& chainId, const QString& sessionId) const;
    // ADR 0114: teams. The document is the team's JSON; `sessions` are its members, each on at
    // most one team. insertTeam returns the new id, which is never reused.
    [[nodiscard]] std::optional<qint64> insertTeam(const QString& repository, QJsonObject document,
                                                   const QStringList& sessions,
                                                   QString* error = nullptr);
    // Replaces the document when the stored revision is `expectedRevision`.
    // `within` adds writes to the same transaction; false rolls all of it back.
    bool saveTeam(qint64 teamId, qint64 expectedRevision, const QJsonObject& document,
                  const QStringList& sessions, QString* error = nullptr,
                  const QList<TeamUpdateRecord>& updates = {},
                  const std::function<bool(QString*)>& within = {});
    // ADR 2026-12-28: closed rounds (LocalJournalTeamRounds.cpp).
    bool writeTeamRound(const TeamRoundRecord& round, const QList<TeamRoundItem>& items,
                        QString* error);
    bool saveTeamRoundItem(const TeamRoundItem& item, QString* error = nullptr);
    // Newest first, below `before` when it is positive.
    // ADR 2026-12-29: the leader's handover a round was closed with.
    bool writeTeamRoundHandover(qint64 teamId, qint64 round, const QJsonObject& document,
                                QString* error);
    [[nodiscard]] std::optional<QJsonObject> teamRoundHandover(qint64 teamId, qint64 round) const;
    [[nodiscard]] QList<TeamRoundRecord> teamRounds(qint64 teamId, qint64 before, int limit) const;
    [[nodiscard]] std::optional<TeamRoundRecord> teamRound(qint64 teamId, qint64 round) const;
    [[nodiscard]] QList<TeamRoundItem> teamRoundItems(qint64 teamId, qint64 round,
                                                      const QString& kind, qint64 before,
                                                      int limit) const;
    [[nodiscard]] std::optional<TeamRoundItem> teamRoundItem(qint64 teamId, const QString& kind,
                                                             const QString& itemId) const;
    [[nodiscard]] QList<TeamRoundItem> teamRoundItemsWithPlaces() const;
    // Every round's, such as the archived tasks of a team.
    [[nodiscard]] QList<TeamRoundItem> teamRoundItemsOfKind(qint64 teamId,
                                                            const QString& kind) const;
    [[nodiscard]] qint64 newestTeamUpdate(qint64 teamId) const;
    bool writeTeamRoundNote(qint64 teamId, const QString& sessionId, const QString& note,
                            QString* error);
    [[nodiscard]] QString teamRoundNote(const QString& sessionId) const;
    void forgetTeamRoundNote(const QString& sessionId);
    // `conversations`, the members' session ids and generations, are recorded in the same
    // transaction as still to be deleted (T-69).
    bool deleteTeam(qint64 teamId, QString* error = nullptr,
                    const QList<QPair<QString, qint64>>& conversations = {});
    // Conversations a deleted team's deletion has not removed yet.
    [[nodiscard]] QList<QPair<QString, qint64>> pendingTeamConversationDeletions() const;
    void forgetTeamConversationDeletion(const QString& sessionId);
    // T-36: the whole text of a task history entry cut in the team's document, by entry index.
    bool saveTeamHistoryText(qint64 teamId, const QString& taskId, qsizetype entry,
                             const QString& text, QString* error = nullptr);
    [[nodiscard]] std::optional<QString> teamHistoryText(qint64 teamId, const QString& taskId,
                                                         qsizetype entry) const;
    [[nodiscard]] QSet<qsizetype> teamHistoryTextEntries(qint64 teamId,
                                                         const QString& taskId) const;
    // `read` is false when the journal could not be read, which is not "no teams".
    [[nodiscard]] QList<QJsonObject> teamDocuments(bool* read = nullptr) const;
    // ADR 0114: the settings every new team starts from (Settings → Teams); empty when none
    // were saved. `read` is false when the journal could not be read.
    [[nodiscard]] QJsonObject teamSettings(bool* read = nullptr) const;
    bool saveTeamSettings(const QJsonObject& settings, QString* error = nullptr);
    // ADR 0140: six characters, made once, that tell what this daemon's tasks make on a computer
    // from what another daemon's do. Empty when the journal could not keep it.
    [[nodiscard]] QString daemonLabel();
    [[nodiscard]] std::optional<qint64> teamOfSession(const QString& sessionId) const;
    [[nodiscard]] std::optional<qint64> appendTeamUpdate(const TeamUpdateRecord& update,
                                                         QString* error = nullptr);
    // Newest first, or with `undigestedOnly` the waiting ones oldest first; with `beforeId`,
    // only those older than it. A negative limit reads all of them.
    [[nodiscard]] QList<TeamUpdateRecord> teamUpdates(qint64 teamId, bool undigestedOnly, int limit,
                                                      qint64 beforeId = 0,
                                                      const QString& planningRound = {},
                                                      qint64 fromId = 0) const;
    [[nodiscard]] QSet<QString> tasksCreatedAfterPlanningMerge(qint64 teamId,
                                                               const QString& roundId) const;
    [[nodiscard]] bool teamQuestionWasDigested(qint64 teamId, const QString& taskId,
                                               const QString& leader, const QString& key) const;
    // Whether an undigested update is a reason to wake `leader`: actionable, not the leader's
    // own and not a wait, however many others came before it.
    [[nodiscard]] bool teamDigestIsDue(qint64 teamId, const QString& leader) const;
    bool markTeamUpdatesDigested(qint64 teamId, qint64 throughId);
    // What the journal keeps of a conversation's current native thread: when its last turn
    // ended (ISO, empty: none) and the context size its last usage.context named (-1: none).
    // Only events after the thread began (its last context reset or provider change) count.
    struct ThreadActivityRecord final {
        QString lastTurnEndedAt;
        qint64 contextTokens{-1};
    };
    [[nodiscard]] ThreadActivityRecord threadActivity(const QString& sessionId,
                                                      qint64 generation) const;
    // The payload of the checkout notice the conversation shows; empty when it shows none, or
    // when the notice is older than the newest cursors this reads from each event table.
    static constexpr qint64 checkoutNoticeCursorWindow = 2000;
    [[nodiscard]] QJsonObject latestCheckoutNotice(const QString& sessionId,
                                                   qint64 generation) const;
    // ADR 0106: audit ledger plus the latest accepted direct-user request marker.
    // Before its first report the ledger can contain scope metadata without items.
    [[nodiscard]] QJsonObject workReport(const QString& sessionId, qint64 generation) const;
    // Last report actually published by a matching terminal event, never the pending ledger.
    [[nodiscard]] QJsonObject publishedWorkReport(const QString& sessionId,
                                                  qint64 generation) const;
    // Stores a ledger whose version is newer than the stored one.
    bool storeWorkReport(const QString& sessionId, qint64 generation, const QJsonObject& ledger,
                         QString* error = nullptr);

    // Scheduled runs. The tables are created on open. A journal from before them gains empty
    // tables; existing rows stay. The format version stays put: an older daemon ignores the
    // new tables (ADR 0095).
    static constexpr int maximumScheduleRuns = 50;
    bool createSchedule(const ScheduleRecord& schedule, QString* error = nullptr);
    // No row and a failed read are both empty; errorString() is set only when the read failed.
    [[nodiscard]] std::optional<ScheduleRecord> schedule(const QString& id) const;
    [[nodiscard]] std::optional<QList<ScheduleRecord>>
    schedules(const ScheduleFilter& filter) const;
    bool updateSchedule(const ScheduleRecord& schedule, QString* error = nullptr);
    bool deleteSchedule(const QString& id, QString* error = nullptr);
    // Flips enabled. Refuses to enable a schedule whose conversation was deleted.
    // `code`, when set, is a stable protocol code (target_deleted, schedule_not_found) or
    // empty when the failure is a journal error. The message stays in `error`.
    bool setScheduleEnabled(const QString& id, bool enabled, QString* error = nullptr,
                            QString* code = nullptr);
    // A live conversation row. A tombstone does not count.
    [[nodiscard]] bool sessionExists(const QString& sessionId) const;
    // A team row. `teamId` is the integer primary key, not a label.
    [[nodiscard]] bool teamExists(qint64 teamId) const;
    // Deletes team and team_start schedules for this team id, and their runs. deleteTeam does
    // this for the journal's decimal team id.
    bool deleteSchedulesForTeam(const QString& teamId, QString* error = nullptr);
    // Disables conversation schedules that target this session and records status
    // target_deleted. The rows stay. deleteSession does this in its own transaction.
    bool disableSchedulesForSession(const QString& sessionId, QString* error = nullptr);
    // Disables schedules this conversation created. Status stays empty so a person can
    // enable one again. Returns the ids that were enabled.
    QStringList disableAgentSchedules(const QString& sessionId, QString* error = nullptr);
    bool appendScheduleRun(const ScheduleRunRecord& run, QString* error = nullptr);
    bool updateScheduleRun(const ScheduleRunRecord& run, QString* error = nullptr);
    // `limit` above maximumScheduleRuns is clamped to it. `beforeId` empty reads the newest page.
    [[nodiscard]] std::optional<ScheduleRunPage> scheduleRuns(const QString& scheduleId, int limit,
                                                              const QString& beforeId = {}) const;
    // No row and a failed read are both empty; errorString() is set only when the read failed.
    [[nodiscard]] std::optional<ScheduleRunRecord> scheduleRun(const QString& id) const;
    [[nodiscard]] std::optional<ScheduleRunRecord>
    queuedScheduleRun(const QString& scheduleId) const;
    // Queued and running runs, oldest first. A restart closes the ones it cannot resume.
    [[nodiscard]] QList<ScheduleRunRecord> unfinishedScheduleRuns() const;

  private:
    bool initializeManagedTasks();
    bool initializeSchedules();
    bool removeSchedulesForTeam(const QString& teamId, QString* error);
    bool initializeAgents();
    bool initializeTeams();
    bool initializeTeamRounds();
    bool initializeHistoryCuts();
    bool writeTeamMembers(qint64 teamId, const QStringList& sessions, QString* error);
    bool initializeRemoteAudit();
    // The audit's eventual 90-day, 10,000-row cap. Run from pruneRetention and every 256 audit
    // rows, because commands refused before they ran store no command result to trigger it.
    bool pruneRemoteAudit();
    bool checkpointReclaimedPages();
    // Inside a transaction: removes one bounded batch of a generation's bulky history and
    // reports whether any remains. Fails when a statement makes no progress.
    bool purgeHistoryBatch(const QString& sessionId, qint64 generation, bool* remaining,
                           QSqlError* error);
    bool historyRemains(const QString& table, const QString& sessionId, qint64 generation,
                        bool* remains, QSqlError* error);
    // Inside deleteSession's transaction: a purge marker when the generation has bulky history.
    // Deletes none of it, so the caller never waits for a long conversation's rows.
    bool startHistoryPurge(const QString& sessionId, qint64 generation, QString* error);
    // At open: refuses a journal newer than journal_format::current before writing anything,
    // and records the current format once every migration has succeeded (ADR 0095).
    bool acceptsFormat();
    bool markFormat();
    // Indexes one bounded page of a marked session's replay rows inside the caller's
    // transaction, and removes the marker once its history is indexed (ADR 0097).
    bool catchUpActivity(const QString& session, qint64 generation, bool* indexed,
                         QSqlError* error);
    bool activityBackfillPending(const QString& session, qint64 generation, bool* pending,
                                 QString* error) const;
    // `deferred` when the session is still marked; its event is then indexed by the backfill.
    // Groups are projected only once both the index and the files listing are drained. Live
    // events defer only to the index (deferActivityToBackfill): the listing reads its own rows.
    bool activityProjectionPending(const QString& session, qint64 generation, bool* pending) const;
    // One bounded pass listing the files of groups indexed before activity_files existed.
    bool listActivityFiles(const QString& session, qint64 generation, bool* listed,
                           QSqlError* error);
    bool deferActivityToBackfill(const QString& session, qint64 generation, bool* deferred,
                                 QString* error);
    // At open: turns interrupted fork copies into purge work, or keeps them staged.
    bool recoverForkStaging();
    // Removes a staged fork's rows now (synchronous forkSession) or leaves purge work.
    bool discardForkStaging(ForkCopy& copy, bool immediately, QString* error);
    // Inside deleteSession's transaction: releases the number and ends undelivered messages.
    bool releaseAgentState(const QString& sessionId, qint64 generation, QString* error);
    bool writeCommandResult(const QString& messageId, const QJsonObject& result, bool replace);
    [[nodiscard]] qint64 appendEventWithMutation(const QString& sessionId, qint64 generation,
                                                 const QString& type, const QJsonObject& payload,
                                                 QString* error,
                                                 const std::function<bool()>& mutation,
                                                 bool ownTransaction = true);
    bool initializeContexts();
    bool initializeRecordedFileAccess();
    bool indexRecordedFileAccess(const QString& sessionId, qint64 generation, qint64 cursor,
                                 const QString& type, const QJsonObject& payload, QString* error,
                                 bool historical = false);
    bool initializeWorkReports();
    bool advanceWorkReportRequest(const QString& sessionId, qint64 generation, qint64 cursor,
                                  const QString& type, const QJsonObject& payload, QString* error);
    [[nodiscard]] TranscriptWindow transcriptWindowImpl(const QString& sessionId, qint64 generation,
                                                        qint64 beforeCursor, qint64 snapshotCursor,
                                                        qint64 projectionRevision, int turnLimit,
                                                        int eventLimit, bool bindCurrentProjection,
                                                        qint64 afterCursor = 0) const;
    bool initialize();
    bool migrateTranscriptSchema();
    bool backfillTurnSequences();
    bool backfillReplayProjection();
    bool updateReplayProjection(const QString& sessionId, qint64 generation, qint64 cursor,
                                qint64 turnSequence, const QString& type,
                                const QString& encodedPayload, const QString& sentAt,
                                QString* error = nullptr);
    [[nodiscard]] qint64 appendLargeEvent(const QString& sessionId, qint64 generation,
                                          qint64 firstCursor, qint64 turnSequence,
                                          const QString& type, const QJsonObject& payload,
                                          const QByteArray& encodedPayload,
                                          QString* error = nullptr);
    bool pruneUnreferencedLargePayloads(const QString& sessionId, qint64 generation,
                                        const QStringList& transferIds);
    bool initializeActivityGroups();
    // The group an event's item belongs to (0 for none), and whether it has left it.
    [[nodiscard]] std::pair<qint64, bool> activityMembership(const QJsonObject& event,
                                                             const QString& itemId) const;
    using ActivitySummaryCache = QHash<QPair<QPair<QString, qint64>, qint64>, QJsonObject>;
    [[nodiscard]] QJsonObject activitySummaryEvent(const QJsonObject& event,
                                                   ActivitySummaryCache* summaries) const;
    [[nodiscard]] QJsonObject activityGroupSummaryPayload(const QJsonObject& event,
                                                          qint64 group) const;
    // The group's last step as {item, completed}, its item trimmed of output (T-91).
    [[nodiscard]] QJsonObject activityGroupLatest(const QJsonObject& event, qint64 group) const;
    bool updateActivityGroups(const QString& sessionId, qint64 generation, qint64 cursor,
                              qint64 turnSequence, const QString& type, const QJsonObject& payload,
                              QString* error);
    // Replaces the files one completed fileChange item changed in its activity group.
    bool recordActivityFiles(const QString& sessionId, qint64 generation, qint64 group,
                             const QString& itemId, qint64 itemCursor,
                             const QJsonObject& fileChange, QString* error);
    void setError(const QString& error) const;

    QString connectionName_;
    // PRAGMA user_version as found at open; legacy backfills run only below format 1.
    int openedFormat_{0};
    bool activityCatchUp_{false};
    QSqlDatabase database_;
    // All ledger facades on this journal arbitrate against the same live IPC reservations.
    std::shared_ptr<QHash<QString, QDeadlineTimer>> managedStartReplies_{
        std::make_shared<QHash<QString, QDeadlineTimer>>()};
    mutable QString error_;
    int commandResultsSincePrune_{0};
    int remoteCommandsSincePrune_{0};
    // A reclaim whose checkpoint a reader held back: the file has not shrunk yet.
    bool reclaimCheckpointPending_{false};
    std::optional<int> suspendedCheckpointPages_;
    bool commitsRelaxed_{false};
    qint64 detailRetentionScanRow_{0};
    // Where the current task snapshot sweep has come to; empty between sweeps.
    struct TaskSnapshotPosition final {
        QString finished; // the last conversation it is done with
        QString current;  // one it stopped in, after this row
        qint64 row{0};
    };
    TaskSnapshotPosition taskSnapshotPosition_;
    ImagePreviewWriter imagePreview_;
    bool sizePressureRecent_{false};
    bool sizePressureActive_{false};
    qint64 completedDetailSweeps_{0};
    JournalStorageOptions::GeneratedImages generatedImages_{
        JournalStorageOptions::GeneratedImages::Preview};
};

} // namespace faifocode::daemon
