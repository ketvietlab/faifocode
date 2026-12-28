#pragma once

#include "cloud/CloudCrypto.h"
#include "cloud/DevicePins.h"
#include "cloud/NetworkWatch.h"
#include "cloud/OwnedElsewhereSessions.h"
#include "cloud/RelayWakeups.h"
#include "cloud/RemoteWorktreeQuota.h"
#include "cloud/SessionCredentials.h"
#include "cloud/UnchangedHeartbeat.h"
#include "cloud/WorktreeCatalogKey.h"
#include "cloud/WorktreeRevisionCache.h"
#include "transport/PushSignals.h"
#include "transport/RemotePeers.h"
#include "transport/Signaling.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <QHash>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace faifocode::daemon {

namespace runner {
class CloudRunnerRelay;
class RunnerService;
} // namespace runner

namespace schedule {
class WakeWatch;
} // namespace schedule

class BrowserSignIn;
class LocalJournal;
class SessionHost;
struct StoredSession;

class CloudControlClient final : public QObject {
    Q_OBJECT

  public:
    // A peer further behind the journal head than this many events is reset instead of paged
    // (docs/remote-clients.md), so no peer needs older events.
    static constexpr qint64 peerEventWindow = 2000;
    // The largest transcript.restore_window page a WebRTC peer may ask for. The page goes back
    // in one sealed command result; the frame codec carries it as one transfer of at most
    // 8 MiB, which holds 5 MiB once the ciphertext is base64url-encoded.
    static constexpr qint64 peerRestoreByteCap = 5 * 1024 * 1024;
    // Retention is released in steps of this many events, not on every event. A step stays under
    // the 128 rows one acknowledgement cleanup pass removes, so cleanup keeps up with it.
    static constexpr qint64 forwardOnlyReleaseStep = 64;
    // After the relay refuses an upload because it stores no events (`events_forward_only`), the
    // daemon stays forward-only this long even if a heartbeat answer leaves forward-only out, so a
    // host the relay does not offer it to sends one refused upload per period, not one per event.
    static constexpr qint64 relayRefusalHoldMilliseconds = 5 * 60 * 1000;

    using LocalCallback = std::function<void(const QJsonObject&, const QString&)>;

    CloudControlClient(LocalJournal* journal, SessionHost* host, QObject* parent = nullptr);
    // Direct links to paired devices that are open now.
    [[nodiscard]] int openPeerSessions() const { return peers_ ? peers_->size() : 0; }
    // Live Atlas views a paired device has open, until their idle lease ends.
    [[nodiscard]] int openAtlasViews() const;
    ~CloudControlClient() override;

    void start();
    // The relay this build talks to: the FAIFOCODE_CONTROL_URL compiled in, or, in a Debug build
    // with the remote demo, the FAIFOCODE_CONTROL_URL environment variable.
    [[nodiscard]] static QUrl configuredControlUrl();
    [[nodiscard]] bool handles(const QString& messageType) const;
    // `clientId` names the local connection that sent the request; empty when there is none.
    void handleLocal(const QString& messageType, const QJsonObject& payload, LocalCallback callback,
                     const QString& clientId = {});

    // The relay drops an unclaimed Stop after 15s (interruptTtlSeconds); a Stop whose wake-up
    // is lost must still be polled before then.
    static constexpr int wakeupBackstopPollMilliseconds = 10'000;
    static constexpr int disconnectedPollMilliseconds = 2'000;
    static constexpr qsizetype machineChallengeBytes = 32;
    static constexpr int relayInterruptTtlMilliseconds = 15'000;
    static constexpr int senderKeyCacheMilliseconds = 10 * 60'000;
    static constexpr qsizetype maximumCachedSenderKeys = 64;
    static_assert(wakeupBackstopPollMilliseconds + 2 * disconnectedPollMilliseconds <
                      relayInterruptTtlMilliseconds,
                  "a Stop must be claimed before the relay expires it");

    // ADR 0119 "Machine identity": the fingerprint of this host's key set, the same one a pairing
    // QR code carries. The keys are created on first use, so a host has one without signing in.
    [[nodiscard]] QString hostKeyFingerprint(QString* error = nullptr);
    // Runner pairing and management (runner/RunnerService.h), created on first use.
    [[nodiscard]] runner::RunnerService& runners();

    // Messages of the Relay socket for remote jobs. `take` answers true for a message it handled;
    // any other message, and every message while none is set, takes the device path. `opened`
    // runs each time the socket opens. Neither may destroy this client; `take` may send.
    using RelayMessageTake = std::function<bool(const QJsonObject& message)>;
    void setRunnerMessages(RelayMessageTake take, std::function<void()> opened);
    // One message on the Relay socket; false when it is not open.
    bool sendRelayMessage(const QJsonObject& message);

  private:
    friend class CloudPrivacyTestAccess;
    // Calls the runner routes only, with this client's machine credential.
    friend class runner::CloudRunnerRelay;
    using ReplyCallback = std::function<void(int, const QJsonValue&, const QString&)>;
    using ReadyCallback = std::function<void(bool, const QString&)>;

    // Null when nothing was sent because this process has no TLS; the callback still runs.
    QNetworkReply* request(const QByteArray& method, const QString& path, const QJsonValue& body,
                           const QString& bearer, const QHash<QByteArray, QByteArray>& headers,
                           ReplyCallback callback);
    void ensureDaemonCredential(ReadyCallback callback);
    void finishCredentialWaiters(bool ready, const QString& error);
    // Starts a browser sign-in and answers with the page to open; see CloudControlSignIn.cpp.
    void signIn(LocalCallback callback);
    void signInDevice(LocalCallback callback);
    void pollDeviceSignIn(quint64 signInEpoch);
    QTimer deviceSignInTimer_;
    QString deviceCode_;
    QString deviceVerifier_;
    QString deviceInstallationId_;
    QJsonObject deviceKeys_;
    QDateTime deviceSignInExpires_;
    int devicePollInterval_{5000};
    bool devicePollInFlight_{false};
    bool deviceSignInStarting_{false};
    void cancelSignIn(LocalCallback callback);
    void dropBrowserSignIn();
    void finishSignIn(quint64 signInEpoch, const QString& error);
    void redeemSignIn(quint64 signInEpoch, const QString& code, const QString& verifier,
                      const QString& redirectUri, const QString& installationId,
                      const QJsonObject& keys);
    void enrollMachine(quint64 signInEpoch, const QString& access, const QJsonObject& subject,
                       const QString& installationId, const QJsonObject& keys,
                       LocalCallback callback);
    void signOut(LocalCallback callback);
    void listDevices(LocalCallback callback);
    void createPairing(LocalCallback callback);
    void pairingStatus(const QJsonObject& payload, LocalCallback callback);
    void approvePairing(const QJsonObject& payload, LocalCallback callback);
    void revokePairing(const QJsonObject& payload, LocalCallback callback);
    // Tickets this daemon created, approved as soon as a claim whose keys reproduce its digest
    // arrives (ADR "Pairing without a second approval"): ticket id -> when to stop watching, in
    // ms since the epoch.
    QHash<QString, qint64> pairingWatches_;
    QSet<QString> pairingWatchesBusy_;
    // Watched ticket -> why its last approval failed, for remote.pairing.status.
    QHash<QString, QString> pairingApprovalErrors_;
    QTimer* pairingWatchTimer_{nullptr};
    int pairingWatchMilliseconds_{2000};
    void watchPairing(const QString& ticketId, const QJsonValue& expiresAt);
    void pollPairingWatches();
    void revokeDevice(const QJsonObject& payload, LocalCallback callback);
    QString uploadScope() const;
    qint64 uploadedCursor(const QString& sessionId, qint64 generation);
    bool registerCloudCursors();
    bool registerCloudCursor(const StoredSession& session);
    void initializePeerTransport();
    void negotiatePeerTransport(const QJsonValue& heartbeat);
    transport::EventPage peerEvents(const QString& sessionId, qint64 generation, qint64 cursor,
                                    qsizetype maxBytes = std::numeric_limits<qsizetype>::max());
    QJsonObject sealEvent(const QJsonObject& event, const QString& sessionId, qint64 generation,
                          QString* error);
    void sync();
    void heartbeat();
    // CloudControlReachability.cpp: staying reachable across sleep, network changes and
    // requests that are never answered.
    void initializeReachability();
    // True, once with an error in the log, when the relay needs TLS and this process has none.
    [[nodiscard]] bool secureTransportMissing();
    [[nodiscard]] static QString tlsUnavailableMessage();
    void notePathChange(const char* cause);
    void checkRelayPath();
    // Drops the pooled connections; requests in flight end as canceled.
    void dropConnections();
    quint64 beginHeartbeat();
    void armHeartbeatDeadline();
    void heartbeatAccepted();
    // `failure` is a code, for the log.
    void heartbeatFailed(const QString& failure);
    void noteHeartbeatFailure(const QString& failure);
    void abandonHeartbeat();
    void heartbeatOverdue();
    void abandonCredentialRequest();
    void sendPresence();
    struct AccountFence {
        quint64 epoch;
        quint64 enrollmentRevision;
        QString machine;
        QString workspace;
    };
    void sendHeartbeatBatches(const QList<QJsonArray>& batches, qsizetype index,
                              const AccountFence& account,
                              const std::optional<QJsonArray>& catalog = std::nullopt);
    void uploadEvents();
    // events.forward_only/1 in a heartbeat answer: events reach clients only as live frames and
    // host pages, so nothing is uploaded. Withdrawing it resumes uploads from the journal head.
    void followEventsForwardOnly(bool forwardOnly);
    [[nodiscard]] bool eventsForwardOnly();
    bool advanceUploadCursorsToHead();
    // While forward-only, nothing is acknowledged by uploads, so the events journaled beyond what
    // a peer can still page (peerEventWindow) are released for retention. Clients that have not
    // acknowledged them keep them: retention still stops at the slowest client. A journaled event
    // releases only its own session, from the cursor the event carries and without reading the
    // journal; a whole pass over every session runs only with each heartbeat answer.
    void noteForwardOnlyEvent(const QString& sessionId, qint64 generation, qint64 cursor);
    void releaseForwardOnlyRetention();
    bool releaseSessionRetention(const QString& sessionId, qint64 generation, qint64 head);
    void uploadSessionEvents(const QString& sessionId, qint64 generation, qint64 afterCursor);
    // A deleted generation's history awaits purge but must never leave the machine (ADR 0093).
    [[nodiscard]] bool isLiveGeneration(const QString& sessionId, qint64 generation) const;
    void distributeKeys();
    // The most envelopes the relay takes in one approval or one append.
    static constexpr qsizetype maximumSessionKeyEnvelopes = 500;
    [[nodiscard]] WorktreeCatalogKey::Enrollment catalogEnrollment() const;
    // The catalogue as it leaves this machine: no readable names, sealed ones when the relay
    // takes them; nothing when the credential store cannot be read. A `required` checkout that the
    // catalogue leaves out comes first, in place of the last one when the catalogue is full.
    [[nodiscard]] std::optional<QJsonArray> publishedWorktrees(const QString& required = {});
    // Sends a heartbeat, once more without the sealed worktree names when the relay refuses it
    // with them. The callback also gets the worktrees that were sent last. The periodic heartbeat
    // names its attempt and is dropped with it; one sent for a device's command names none.
    using HeartbeatCallback =
        std::function<void(int, const QJsonValue&, const QString&, const QJsonArray& worktrees)>;
    void postHeartbeat(const QJsonObject& body, HeartbeatCallback callback,
                       std::optional<quint64> attempt = std::nullopt);
    void distributeWorktreeKey(const QJsonArray& devices);
    void retireWorktreeKey(const QString& deviceId);
    // With `deliveries`, leaves out keys the relay accepted within the resend interval and
    // lists the delivery key of each envelope returned, for noteSessionKeysDelivered().
    QJsonArray sessionKeyEnvelopes(const QJsonArray& devices, bool requirePins, qsizetype limit,
                                   QJsonArray* trusted, QString* error,
                                   QStringList* deliveries = nullptr);
    void noteSessionKeysDelivered(const QStringList& deliveries);
    void pollCommands();
    // A wake-up that lands while a poll is in flight polls again once it returns: that poll
    // may have read before the command it announces was written.
    void wakeCommandPoll();
    void noteCommandPollFailure(int status);
    [[nodiscard]] AccountFence accountFence() const;
    [[nodiscard]] bool accountCurrent(const AccountFence& fence) const;
    // Only a restored legacy enrollment can adopt its first device list.
    QJsonArray trustedDevices(const QJsonArray& devices, const AccountFence& fence);
    // Logs once why this Mac refuses a device the relay lists or that sent a command.
    void logUntrustedDevice(const QString& deviceId, int keyVersion, const QString& reason);
    void invalidateSenderKeys();
    using SenderKeysCallback = std::function<void(const QJsonObject&, const QString&)>;
    // Cached published keys remain usable only within the current enrollment and local pin.
    void withSenderKeys(const QString& senderId, int version, SenderKeysCallback callback);
    void executeCommand(const QJsonObject& command);
    // While an update holds the engine, a command already taken from the relay waits unanswered
    // and runs once the hold ends (CloudControlHeldCommands.cpp).
    struct HeldCommand {
        QString id;
        std::function<void()> run;
    };
    void holdCommand(const QJsonObject& command, std::function<void()> run);
    void runHeldCommands();
    void executeWorkspaceFiles(const QJsonObject& command, const QJsonObject& payload);
    void notePublishedRevisions(const QList<QJsonArray>& batches);
    [[nodiscard]] bool revisionPublished(const QString& sessionId, const QString& revision) const;
    void executeRestoreWindow(const QJsonObject& command, const QJsonObject& payload);
    // nullopt: the reassembled large item is cloud-safe as raw bytes; otherwise its projection.
    [[nodiscard]] std::optional<QJsonObject> largeEventCloudProjection(const QString& sessionId,
                                                                       qint64 generation,
                                                                       const QString& transferId,
                                                                       const QJsonObject& manifest);
    void uploadRestoreResponses(const QJsonObject& command, const QJsonArray& responses,
                                const QJsonObject& localResult);
    // session.worktrees: the opaque, paged answer for `listed`, which the host read off this
    // thread, after the discovered targets reach the catalog.
    void answerWorktrees(const QJsonObject& command, QJsonObject listed);
    void acknowledgeCommand(const QJsonObject& command, const QJsonObject& localResult,
                            const QByteArray& recipientAgreementKey = {});
    [[nodiscard]] QJsonObject status() const;
    bool clearUploadProgress(QString* error);
    // Removes what the credential file keeps for conversations no longer in the journal (#84).
    void pruneSessionCredentials();
    // Stops the Atlas runtimes, and with them their tunnels, that `matches` selects.
    void stopAtlasRuntimes(const std::function<bool(const QObject& runtime)>& matches);
    // Ends Atlas access for one device, or for every device when `device` is empty: running
    // runtimes stop, and an atlas.start still scanning for them creates none (#105).
    void revokeAtlasAccess(const QString& device = {});
    // What an atlas.start captures before its scan and checks before creating a runtime.
    struct AtlasAccessFence final {
        quint64 machine{0};
        quint64 device{0};
        AccountFence account{};
    };
    [[nodiscard]] AtlasAccessFence atlasAccessFence(const QString& device) const;
    [[nodiscard]] bool atlasAccessCurrent(const QString& device,
                                          const AtlasAccessFence& fence) const;
    [[nodiscard]] static QJsonArray
    sessionSnapshots(const QList<StoredSession>& stored, const QString& workspaceId,
                     const QString& machineId, const QByteArray& pathIdSalt,
                     const QHash<QString, QString>& repositories,
                     QHash<QString, QJsonObject>* metadata = nullptr,
                     const QHash<QString, QJsonObject>& agentMetadata = {},
                     const QHash<QString, QString>& tagColors = {},
                     WorktreeRevisionCache* revisionCache = nullptr, qint64 nowMs = 0,
                     bool everyAdapter = false);
    // Seals each snapshot's metadata (branch, machine name, whether its worktree still
    // exists, conversation number, the conversation whose message started its turn) for the
    // phone. A failed credential transaction cancels publication of this heartbeat.
    [[nodiscard]] QList<QJsonArray>
    withSessionMetadata(const QList<QJsonArray>& batches,
                        const QHash<QString, QJsonObject>& metadata);
    [[nodiscard]] QJsonObject sealedSessionMetadata(const QJsonObject& snapshot,
                                                    const QJsonObject& metadata,
                                                    CloudCrypto& crypto);
    QByteArray ensurePathIdSalt(QString* error = nullptr);
    // Where a conversation can start: every checkout of each repository a conversation
    // ran in, those with conversations first.
    [[nodiscard]] QStringList catalogWorktreePaths() const;
    [[nodiscard]] static std::optional<bool> sidebarRepositoryVisible(const QString& path);
    // The catalogue as known here, with readable names; heartbeats send publishedWorktrees().
    [[nodiscard]] QJsonArray worktreeSnapshots() const;
    [[nodiscard]] QJsonObject worktreeSnapshot(const QString& path) const;
    // session.create and worktree.branches.read: checked against the catalog worktree they
    // name, answered sealed to the phone that asked.
    void executeWorktreeCommand(const QJsonObject& command, const QJsonObject& payload,
                                const QByteArray& senderAgreementKey);
    void publishPreparedSession(const QJsonObject& command, const QJsonObject& result,
                                const QByteArray& senderAgreementKey);
    // ADR 0116: a team command, checked against this Mac, its owner and the capability it
    // names, run by the session host and answered sealed to the device that sent it.
    void executeTeamCommand(const QJsonObject& command, const QJsonObject& payload,
                            const QByteArray& senderAgreementKey);
    // ADR 0116 §3: a team change reaches the phones with the next heartbeat, at most one
    // every teamHeartbeatMilliseconds.
    void noteTeamChanged();
    static constexpr int teamHeartbeatMilliseconds = 2'000;
    void startCreatedConversation(const QJsonObject& command, const QJsonObject& payload,
                                  const QString& worktreePath,
                                  const QByteArray& senderAgreementKey);
    [[nodiscard]] QByteArray eventAssociatedData(const QJsonObject& event,
                                                 const QJsonObject& content) const;
    [[nodiscard]] QByteArray commandAssociatedData(const QJsonObject& command) const;
    [[nodiscard]] QByteArray commandResultAssociatedData(const QJsonObject& command, int attempt,
                                                         const QString& status,
                                                         const QString& resultCode,
                                                         const QJsonObject& content) const;
    [[nodiscard]] QByteArray restoreResponseAssociatedData(const QJsonObject& command,
                                                           qint64 responseCursor, bool terminal,
                                                           const QString& responseDigest,
                                                           const QJsonObject& content) const;
    void restoreEnrollment();
    [[nodiscard]] QString storedString(const QString& account) const;
    // This host's installation id, created and stored on first sign-in. Empty with *error naming
    // the credential store's own failure (for example a Keychain refusal) when it cannot be read
    // or kept: a read failure is never taken as "no id yet".
    [[nodiscard]] QString installationIdentity(QString* error);
    bool storeString(const QString& account, const QString& value, QString* error = nullptr);

    LocalJournal* journal_{nullptr};
    SessionHost* host_{nullptr};
    CredentialStore credentials_;
    CloudCrypto crypto_;
    DevicePins pins_;
    SessionCredentials sessionCredentials_;
    WorktreeCatalogKey worktreeCatalogKey_;
    QNetworkAccessManager network_;
    QNetworkAccessManager* transport_{&network_};
    int requestTimeoutMilliseconds_{30'000};
    // Replies that carried an HTTP status, and times the connection pool was dropped: a request
    // that timed out with neither changing since it was sent found the pool stuck.
    quint64 transportAnswers_{0};
    quint64 transportResets_{0};
    QTimer syncTimer_;
    QTimer commandTimer_;
    QTimer stateSyncTimer_;
    QTimer teamSyncTimer_;
    // Conversations deleted in one turn share one rewrite of the credential store.
    QTimer credentialPruneTimer_;
    QElapsedTimer lastTeamSync_;
    QUrl baseUrl_;
    RelayWakeups wakeups_;
    transport::RemotePeers* peers_{nullptr};
    transport::Signaling* signaling_{nullptr};
    transport::PushSignals* pushSignals_{nullptr};
    QString machineId_;
    QString workspaceId_;
    // Who signed this Mac in, from the user session that enrolled it (ADR 0109).
    QString accountName_;
    QString accountUsername_;
    QString daemonToken_;
    QString lastError_;
    // The stored enrollment could not be read (the credential store was busy or refused), so
    // this Mac is not known to be signed out: the sync timer reads it again.
    bool enrollmentUnread_{false};
    QPointer<BrowserSignIn> browserSignIn_;
    QString signInError_;
    // The relay a stored enrollment belongs to, when it is not this build's relay.
    QString otherRelay_;
    QByteArray pathIdSalt_;
    QDateTime daemonTokenExpiresAt_;
    QList<ReadyCallback> credentialWaiters_;
    bool credentialRequestInFlight_{false};
    // Raised when a credential request is given up, so that its late answer is ignored.
    quint64 credentialAttempt_{0};
    bool heartbeatInFlight_{false};
    enum class HeartbeatStage { Credential, Snapshot, Sending };
    struct HeartbeatRun {
        // Whatever answers an earlier attempt is ignored.
        quint64 attempt{0};
        HeartbeatStage stage{HeartbeatStage::Credential};
        QTimer deadline;
        int deadlineMilliseconds{0}; // set by tests
        QElapsedTimer startedAt;
        quint64 answers{0}; // transportAnswers_ when it began
        // This attempt's own request, never a command's.
        QPointer<QNetworkReply> reply;
        // It names no conversation, so accepting it says nothing about them.
        bool presenceOnly{false};
        // The heartbeat thread is reading worktrees, for this attempt or an earlier one.
        bool reading{false};
        int overdue{0};
        int quickRetries{0};
        // For the log: failed attempts in a row.
        int failures{0};
        QElapsedTimer failingSince;
        QElapsedTimer failureLogged;
    };
    HeartbeatRun heartbeatRun_;
    // What the relay last accepted in full.
    struct PublishedSnapshot {
        AccountFence account;
        QList<QJsonArray> batches;
    };
    std::optional<PublishedSnapshot> publishedSnapshot_;
    NetworkWatch networkWatch_;
    std::unique_ptr<schedule::WakeWatch> wakeWatch_;
    QTimer pathTimer_;
    const char* pathCause_{""};
    bool tlsUnavailable_{false};
    bool commandPollInFlight_{false};
    bool commandPollAgain_{false};
    // Consecutive failed polls or credential requests, and when the timer may poll again.
    int commandPollFailures_{0};
    QDeadlineTimer commandPollRetryAt_{0};
    QSet<QString> eventUploadsInFlight_;
    // session:generation pairs whose cloud cursor this process has registered with the journal.
    QSet<QString> registeredCloudCursors_;
    // session:generation -> cursor the forward-only retention release last acknowledged.
    QHash<QString, qint64> forwardOnlyReleased_;
    // session:generation -> events per upload after the relay refused a batch as too large.
    QHash<QString, int> eventUploadLimits_;
    struct EventUploadBackoff {
        int failures{0};
        bool refused{false};
        bool gap{false};
        QDeadlineTimer retryAt;
    };
    // session:generation -> the cursor the relay accepted through, as last read or acknowledged
    // here. uploadEvents() skips a session with nothing newer without reading the journal.
    QHash<QString, qint64> knownUploadedCursors_;
    // session:generation keys an upload pass had not reached when it gave the event loop back,
    // whether its continuation is queued and whether the running pass is that continuation.
    QSet<QString> uploadPassRemaining_;
    bool uploadContinuationQueued_{false};
    bool uploadPassContinuing_{false};
    // session:generation -> consecutive failed uploads and when the next one may be sent.
    QHash<QString, EventUploadBackoff> eventUploadBackoff_;
    // Sessions the last heartbeat was refused for; their events and keys stay local.
    QSet<QString> refusedSessions_;
    // Session keys the relay accepted -> when to send each again. Sending every key with every
    // heartbeat had the relay check a few hundred envelopes every fifteen seconds; a key is sent
    // again only after the resend interval, in case the relay lost it.
    QHash<QString, QDeadlineTimer> deliveredSessionKeys_;
    QSet<QString> refusalsThisHeartbeat_;
    // From the latest heartbeat answer: it listed `sessions.adapters/1`.
    bool relayTakesEveryAdapter_{false};
    // Refused as `session_adapter_unsupported`; left out of later heartbeats.
    QSet<QString> unsupportedSessions_;
    // session:generation:transfer:digest -> large-event cloud decision (immutable once written).
    QHash<QString, std::optional<QJsonObject>> largeEventCloudDecisions_;
    // The snapshot the relay last applied in full, sent as its digest while it stays the same.
    UnchangedHeartbeat unchangedHeartbeat_;
    OwnedElsewhereSessions ownedElsewhere_;
    // session -> (what was sealed, sealed metadata); resealed only when either changes.
    QHash<QString, std::pair<QByteArray, QJsonObject>> sealedMetadata_;
    bool sessionMetadataRefused_{false};
    struct SenderKeyEntry {
        QJsonObject keys;
        QDateTime expiresAt;
        AccountFence account;
    };
    // "device/version" -> keys scoped to the enrollment that authorized them.
    QHash<QString, SenderKeyEntry> senderKeys_;
    quint64 senderKeysRevision_{0};
    // Devices whose refusal was logged, so a phone that keeps polling logs it once.
    QSet<QString> loggedUntrustedDevices_;
    // Command id -> when this daemon claimed it, for the result log line.
    QHash<QString, qint64> commandStartedAt_;
    RemoteWorktreeQuota worktreeQuota_;
    int machineKeyVersion_{1};
    quint64 accountEpoch_{0};
    quint64 enrollmentRevision_{0};
    bool legacyPinAdoptionPending_{false};
    // Raised by revokeAtlasAccess, for the machine and for each revoked device.
    quint64 atlasMachineEpoch_{0};
    QHash<QString, quint64> atlasDeviceEpochs_;
    QThreadPool workspaceFilesPool_;
    QList<HeldCommand> heldCommands_;
    // Heartbeats hash every worktree; on their own thread they never queue a phone's read.
    QThreadPool heartbeatPool_;
    // Owned by the heartbeat: copied into its thread and handed back with the result.
    WorktreeRevisionCache revisionCache_;
    // Worktrees whose files a device read since the last heartbeat; the next one hands them to
    // the cache, which keeps their revisions fresher.
    QSet<QString> worktreesRead_;
    std::atomic_int workspaceFilesPending_{0};
    // session -> (workspace revision, ms since epoch) this daemon recently published for it.
    QHash<QString, QList<std::pair<QString, qint64>>> publishedRevisions_;
    // The Relay listed runner.relay/1 in its last heartbeat answer.
    bool runnerRelayAvailable_{false};
    // Whether the last heartbeat answer asked for forward-only events; restored from the
    // credential store (for this upload scope) on first use so a restart does not upload the
    // backlog before the first answer arrives.
    std::optional<bool> eventsForwardOnly_;
    // Until when the relay's last `events_forward_only` refusal keeps this daemon forward-only.
    QDeadlineTimer relayRefusesUploadsUntil_{0};
    RelayMessageTake runnerMessages_;
    std::function<void()> relayOpened_;
    // Last, so it goes first: it calls back into this client.
    std::unique_ptr<runner::RunnerService> runners_;
};

} // namespace faifocode::daemon
