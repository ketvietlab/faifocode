#pragma once
#include "cloud/CloudControlClient.h"
#include "storage/LocalJournal.h"
#include <QDateTime>
#include <QJsonArray>
#include <QSemaphore>
#include <functional>
namespace faifocode::daemon {
class CloudPrivacyTestAccess {
  public:
    static transport::Signaling& signaling(CloudControlClient& client) {
        return *client.signaling_;
    }
    static void scope(CloudControlClient& client, const QString& machine,
                      const QString& workspace) {
        client.machineId_ = machine;
        client.workspaceId_ = workspace;
    }
    static transport::RemotePeers& peers(CloudControlClient& client) { return *client.peers_; }
    static transport::PushSignals& pushSignals(CloudControlClient& client) {
        return *client.pushSignals_;
    }
    static transport::EventPage peerEvents(CloudControlClient& client, const QString& id,
                                           qint64 gen, qint64 cursor) {
        return client.peerEvents(id, gen, cursor);
    }
    static void deviceTransport(CloudControlClient& client, QNetworkAccessManager& transport) {
        client.transport_ = &transport;
        client.baseUrl_ = QUrl("https://synthetic.invalid/native/faifocode");
    }
    static void pollDevice(CloudControlClient& client) {
        client.deviceSignInTimer_.stop();
        client.pollDeviceSignIn(client.accountEpoch_);
    }
    static int deviceInterval(const CloudControlClient& client) {
        return client.devicePollInterval_;
    }
    static bool devicePollInFlight(const CloudControlClient& client) {
        return client.devicePollInFlight_;
    }
    static void expireDevice(CloudControlClient& client) {
        client.deviceSignInExpires_ = QDateTime::currentDateTimeUtc().addSecs(-1);
    }
    static void configure(CloudControlClient& client, QNetworkAccessManager& transport,
                          const QUrl& origin = QUrl("https://synthetic.invalid")) {
        client.transport_ = &transport;
        client.baseUrl_ = origin;
        client.machineId_ = "machine-synthetic";
        client.workspaceId_ = "workspace-synthetic";
        client.daemonToken_ = "synthetic-test-token";
        client.daemonTokenExpiresAt_ = QDateTime::currentDateTimeUtc().addSecs(3600);
    }
    static void request(CloudControlClient& client, const QString& path,
                        CloudControlClient::ReplyCallback callback) {
        client.request("POST", path, QJsonObject{}, {}, {}, std::move(callback));
    }
    static void requestTimeout(CloudControlClient& client, int milliseconds) {
        client.requestTimeoutMilliseconds_ = milliseconds;
    }
    static void upload(CloudControlClient& client, const QString& session = "session-synthetic",
                       qint64 generation = 1) {
        client.uploadSessionEvents(session, generation, 0);
    }
    // Starts an upload for every session behind, as each journaled event does.
    static void uploadAll(CloudControlClient& client) { client.uploadEvents(); }
    static void signOut(CloudControlClient& client, CloudControlClient::LocalCallback callback) {
        client.signOut(std::move(callback));
    }
    // Ends every wait after a failed upload, as if its time had passed.
    static void expireUploadBackoff(CloudControlClient& client) {
        for (auto& backoff : client.eventUploadBackoff_)
            backoff.retryAt = QDeadlineTimer(0);
    }
    // Whether the last failed upload of a session waits on a cursor gap; -1 when it does not wait.
    static int uploadWaitsOnGap(const CloudControlClient& client,
                                const QString& key = "session-synthetic:1") {
        const auto found = client.eventUploadBackoff_.constFind(key);
        return found == client.eventUploadBackoff_.cend() ? -1 : int(found->gap);
    }
    // Registers every session's upload cursor, as the first upload pass does.
    static bool registerCursors(CloudControlClient& client) {
        return client.registerCloudCursors();
    }
    static void setKnownUploadedCursor(CloudControlClient& client, qint64 cursor,
                                       const QString& key = "session-synthetic:1") {
        client.knownUploadedCursors_.insert(key, cursor);
    }
    static qint64 knownUploadedCursor(const CloudControlClient& client,
                                      const QString& key = "session-synthetic:1") {
        return client.knownUploadedCursors_.value(key, -1);
    }
    static void publishHeartbeat(CloudControlClient& client) { client.heartbeat(); }
    static void startIdleTimers(CloudControlClient& client) {
        client.syncTimer_.start();
        client.commandTimer_.start();
    }
    // Sends one heartbeat batch per entry, as the heartbeat timer does after its snapshot.
    static void heartbeat(CloudControlClient& client, const QList<QJsonArray>& batches) {
        client.heartbeatInFlight_ = true;
        client.refusalsThisHeartbeat_.clear();
        client.sendHeartbeatBatches(batches, 0, client.accountFence());
    }
    static bool heartbeatIdle(const CloudControlClient& client) {
        return !client.heartbeatInFlight_;
    }
    static void heartbeatDeadline(CloudControlClient& client, int milliseconds) {
        client.heartbeatRun_.deadlineMilliseconds = milliseconds;
    }
    static int heartbeatDeadlineLeft(const CloudControlClient& client) {
        return client.heartbeatRun_.deadline.remainingTime();
    }
    // Keeps worktrees from being read until `gate` is released, as a slow git does.
    static void holdWorktreeReads(CloudControlClient& client, QSemaphore& gate) {
        client.heartbeatPool_.start([&gate] { gate.acquire(); });
    }
    static void expireCredential(CloudControlClient& client) { client.daemonToken_.clear(); }
    static void logUntrustedDevice(CloudControlClient& client, const QString& device,
                                   const QString& reason) {
        client.logUntrustedDevice(device, 1, reason);
    }
    static void notePathChange(CloudControlClient& client, const char* cause) {
        client.notePathChange(cause);
    }
    static bool watchesNetwork(const CloudControlClient& client) {
        return client.networkWatch_.subscribed();
    }
    // The sessions the last heartbeat left refused: their events and keys stay local.
    static QSet<QString> refusedSessions(const CloudControlClient& client) {
        return client.refusedSessions_;
    }
    static QList<QJsonArray> sealMetadata(CloudControlClient& client,
                                          const QList<QJsonArray>& batches,
                                          const QHash<QString, QJsonObject>& metadata) {
        return client.withSessionMetadata(batches, metadata);
    }
    static bool idle(const CloudControlClient& client) {
        return client.eventUploadsInFlight_.isEmpty();
    }
    static CloudCrypto& crypto(CloudControlClient& client) { return client.crypto_; }
    static RelayWakeups& wakeups(CloudControlClient& client) { return client.wakeups_; }
    static CloudControlClient::AtlasAccessFence atlasFence(const CloudControlClient& client,
                                                           const QString& device) {
        return client.atlasAccessFence(device);
    }
    static bool atlasAccessCurrent(const CloudControlClient& client, const QString& device,
                                   const CloudControlClient::AtlasAccessFence& fence) {
        return client.atlasAccessCurrent(device, fence);
    }
    static QByteArray aad(CloudControlClient& client, const QJsonObject& event,
                          const QJsonObject& content) {
        return client.eventAssociatedData(event, content);
    }
    static void restore(CloudControlClient& client, const QJsonObject& command,
                        const QJsonObject& payload) {
        client.executeRestoreWindow(command, payload);
    }
    static QByteArray restoreAad(CloudControlClient& client, const QJsonObject& command,
                                 qint64 cursor, bool terminal, const QString& digest,
                                 const QJsonObject& content) {
        return client.restoreResponseAssociatedData(command, cursor, terminal, digest, content);
    }
    static QByteArray commandAad(CloudControlClient& client, const QJsonObject& command) {
        return client.commandAssociatedData(command);
    }
    static QString error(const CloudControlClient& client) { return client.lastError_; }
    static void validCredential(CloudControlClient& client) {
        client.daemonTokenExpiresAt_ = QDateTime::currentDateTimeUtc().addSecs(3600);
    }
    static void acknowledge(CloudControlClient& client, const QJsonObject& command,
                            const QJsonObject& result) {
        client.acknowledgeCommand(command, result);
    }
    static void execute(CloudControlClient& client, const QJsonObject& command) {
        client.executeCommand(command);
    }
    static void workspaceFiles(CloudControlClient& client, const QJsonObject& command,
                               const QJsonObject& payload) {
        client.executeWorkspaceFiles(command, payload);
    }
    static void worktreeCommand(CloudControlClient& client, const QJsonObject& command,
                                const QJsonObject& payload, const QByteArray& senderKey) {
        client.executeWorktreeCommand(command, payload, senderKey);
    }
    // What a finished "git worktree add" goes on to do.
    static void createdConversation(CloudControlClient& client, const QJsonObject& command,
                                    const QJsonObject& payload, const QString& worktreePath) {
        client.startCreatedConversation(command, payload, worktreePath, {});
    }
    static void teamCommand(CloudControlClient& client, const QJsonObject& command,
                            const QJsonObject& payload, const QByteArray& senderKey) {
        client.executeTeamCommand(command, payload, senderKey);
    }
    static QByteArray resultAad(CloudControlClient& client, const QJsonObject& command, int attempt,
                                const QString& status, const QString& code,
                                const QJsonObject& content) {
        return client.commandResultAssociatedData(command, attempt, status, code, content);
    }
    static QJsonArray worktreeSnapshots(const CloudControlClient& client) {
        return client.worktreeSnapshots();
    }
    static void pruneSessionCredentials(CloudControlClient& client) {
        client.pruneSessionCredentials();
    }
    static WorktreeCatalogKey& worktreeCatalogKey(CloudControlClient& client) {
        return client.worktreeCatalogKey_;
    }
    static void publishPrepared(CloudControlClient& client, const QJsonObject& command,
                                const QJsonObject& result) {
        client.publishPreparedSession(command, result, {});
    }
    static void answerWorktrees(CloudControlClient& client, const QJsonObject& command,
                                const QJsonObject& listed) {
        client.answerWorktrees(command, listed);
    }
    static bool teamSyncPending(const CloudControlClient& client) {
        return client.teamSyncTimer_.isActive();
    }
    static bool stateSyncPending(const CloudControlClient& client) {
        return client.stateSyncTimer_.isActive();
    }
    static RemoteWorktreeQuota& worktreeQuota(CloudControlClient& client) {
        return client.worktreeQuota_;
    }
    static void workspace(CloudControlClient& client, const QString& workspace) {
        client.workspaceId_ = workspace;
    }
    static void pathSalt(CloudControlClient& client, const QByteArray& salt) {
        client.pathIdSalt_ = salt;
    }
    static void machineKeyVersion(CloudControlClient& client, int version) {
        client.machineKeyVersion_ = version;
    }
    static QJsonObject status(const CloudControlClient& client) { return client.status(); }
    // Reads the capabilities of a heartbeat answer, as an accepted heartbeat does.
    static void heartbeatAnswer(CloudControlClient& client, const QJsonObject& answer) {
        client.negotiatePeerTransport(answer);
    }
    static bool eventsForwardOnly(CloudControlClient& client) { return client.eventsForwardOnly(); }
    // A journaled event announced by the host: releases retention for its own session only.
    static void noteEvent(CloudControlClient& client, qint64 cursor,
                          const QString& session = "session-synthetic", qint64 generation = 1) {
        client.noteForwardOnlyEvent(session, generation, cursor);
    }
    static void forgetForwardOnly(CloudControlClient& client) { client.eventsForwardOnly_.reset(); }
    // Ends the hold after a refusal by a relay that stores no events, as if its time had passed.
    static void expireRelayRefusal(CloudControlClient& client) {
        client.relayRefusesUploadsUntil_ = QDeadlineTimer(0);
    }
    // How long a session's upload waits after its last failure; 0 when it does not wait.
    static qint64 uploadWait(const CloudControlClient& client,
                             const QString& session = "session-synthetic", qint64 generation = 1) {
        const auto backoff = client.eventUploadBackoff_.constFind(
            QStringLiteral("%1:%2").arg(session).arg(generation));
        return backoff == client.eventUploadBackoff_.cend() ? 0 : backoff->retryAt.remainingTime();
    }
    static qint64 uploadedCursor(CloudControlClient& client,
                                 const QString& session = "session-synthetic",
                                 qint64 generation = 1) {
        return client.uploadedCursor(session, generation);
    }
    static void senderKeys(CloudControlClient& client, const QString& sender, int version,
                           std::function<void(const QJsonObject&, const QString&)> callback) {
        client.withSenderKeys(sender, version, std::move(callback));
    }
    static void expireSenderKeys(CloudControlClient& client) {
        for (auto& entry : client.senderKeys_)
            entry.expiresAt = QDateTime::currentDateTimeUtc().addSecs(-1);
    }
    // Pins a device on this Mac, as approving its pairing does.
    static void pinDevice(CloudControlClient& client, const QString& id, int version,
                          const QJsonObject& keys) {
        if (!client.pins_.pin({{"id", id}, {"keyVersion", version}, {"keys", keys}}))
            qFatal("Synthetic device pin failed");
    }
    static DevicePins& pins(CloudControlClient& client) { return client.pins_; }
    static QString machineId(const CloudControlClient& client) { return client.machineId_; }
    static void transport(CloudControlClient& client, QNetworkAccessManager& transport) {
        client.transport_ = &transport;
    }
    static void sync(CloudControlClient& client) { client.sync(); }
    static void distributeKeys(CloudControlClient& client) { client.distributeKeys(); }
    static qsizetype deliveredSessionKeys(const CloudControlClient& client) {
        return client.deliveredSessionKeys_.size();
    }
    static void expireDeliveredSessionKeys(CloudControlClient& client) {
        for (auto& resendAt : client.deliveredSessionKeys_)
            resendAt = QDeadlineTimer(0);
    }
    static void forgetDeliveredSessionKeys(CloudControlClient& client) {
        client.deliveredSessionKeys_.clear();
    }
    static void pairingWatchInterval(CloudControlClient& client, int milliseconds) {
        client.pairingWatchMilliseconds_ = milliseconds;
    }
    static bool watchingPairing(const CloudControlClient& client, const QString& ticketId) {
        return client.pairingWatches_.contains(ticketId);
    }
    static void revokePairing(CloudControlClient& client, const QString& ticketId,
                              CloudControlClient::LocalCallback done) {
        client.revokePairing({{"ticket_id", ticketId}}, std::move(done));
    }
    static void createPairing(CloudControlClient& client, CloudControlClient::LocalCallback done) {
        client.createPairing(std::move(done));
    }
    static void pairingStatus(CloudControlClient& client, const QString& ticketId,
                              CloudControlClient::LocalCallback done) {
        client.pairingStatus({{"ticket_id", ticketId}}, std::move(done));
    }
    static void approvePairing(CloudControlClient& client, const QString& ticketId,
                               const QString& confirmedDigest,
                               CloudControlClient::LocalCallback done) {
        client.approvePairing({{"ticket_id", ticketId}, {"claim_digest", confirmedDigest}},
                              std::move(done));
    }
    // Enrolls with the relay as a completed sign-in does.
    static void enroll(CloudControlClient& client, CloudControlClient::LocalCallback done,
                       const QJsonObject& subject = {}) {
        QString error;
        const QJsonObject keys = client.crypto_.publicKeys(&error);
        client.enrollMachine(client.accountEpoch_, "synthetic-user-token", subject,
                             "host_synthetic", keys, std::move(done));
    }
    // Asks for a fresh daemon credential, as an expired token does.
    static void credential(CloudControlClient& client, CloudControlClient::ReadyCallback done) {
        client.daemonToken_.clear();
        client.ensureDaemonCredential(std::move(done));
    }
    static QString token(const CloudControlClient& client) { return client.daemonToken_; }
    static void pollCommands(CloudControlClient& client) { client.pollCommands(); }
    static void wakeCommandPoll(CloudControlClient& client) { client.wakeCommandPoll(); }
    static bool commandPollInFlight(const CloudControlClient& client) {
        return client.commandPollInFlight_;
    }
    static bool commandPollWaiting(const CloudControlClient& client) {
        return !client.commandPollRetryAt_.hasExpired();
    }
    static int commandPollFailures(const CloudControlClient& client) {
        return client.commandPollFailures_;
    }
    static void expireCommandPollBackoff(CloudControlClient& client) {
        client.commandPollRetryAt_ = QDeadlineTimer(0);
    }
    static qsizetype cachedSenderKeys(const CloudControlClient& client) {
        return client.senderKeys_.size();
    }
    static QJsonObject metadata(const StoredSession& session,
                                const QHash<QString, QJsonObject>& agentMetadata = {},
                                const QHash<QString, QString>& tagColors = {}) {
        QHash<QString, QJsonObject> sealed;
        CloudControlClient::sessionSnapshots({session}, "workspace-synthetic", "machine-synthetic",
                                             "salt", {}, &sealed, agentMetadata, tagColors);
        return sealed.value(session.id);
    }
    // Worktrees whose files a device read since the last heartbeat.
    static QSet<QString> worktreesRead(const CloudControlClient& client) {
        return client.worktreesRead_;
    }
    static void noteWorktreeRead(CloudControlClient& client, const QString& worktree) {
        client.worktreesRead_.insert(worktree);
    }
    // A copy of what the last snapshot left behind; empty while one is being read.
    static WorktreeRevisionCache revisionCache(const CloudControlClient& client) {
        return client.revisionCache_;
    }
    static QJsonArray snapshots(const QList<StoredSession>& sessions) {
        return CloudControlClient::sessionSnapshots(sessions, "workspace-synthetic",
                                                    "machine-synthetic", "salt", {}, nullptr);
    }
};
} // namespace faifocode::daemon
