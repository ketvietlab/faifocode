#include "SidebarRepository.h"
#include "atlas/AtlasLiveRuntime.h"
#include "cloud/CloudControlBatching.h"
#include "cloud/CloudControlClient.h"
#include "cloud/CloudControlSupport.h"
#include "cloud/CloudEventProjection.h"
#include "cloud/ControlEndpoint.h"
#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include <QUrlQuery>

#include "FaifoCodeProductVersion.h"
#include "protocol/DaemonProtocol.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QThreadPool>

#include <algorithm>
#include <utility>

// Publishing to the relay: heartbeats with session snapshots, journal event uploads and
// distributing session keys to paired devices.

namespace faifocode::daemon {
using cloud_control::object;
using cloud_control::responseCode;

void CloudControlClient::sync() {
    if (machineId_.isEmpty() && enrollmentUnread_) {
        // A read refused at startup is not a sign-out: read the enrollment again.
        restoreEnrollment();
        if (machineId_.isEmpty())
            return;
        lastError_.clear();
        pollCommands();
        wakeups_.start();
    }
    if (machineId_.isEmpty())
        return;
    heartbeat();
}

void CloudControlClient::heartbeat() {
    if (heartbeatInFlight_ || tlsUnavailable_)
        return;
    const quint64 attempt = beginHeartbeat();
    ensureDaemonCredential([this, attempt](const bool ready, const QString& error) {
        if (attempt != heartbeatRun_.attempt)
            return;
        if (!ready) {
            lastError_ = error;
            heartbeatFailed(QStringLiteral("no_credential"));
            return;
        }
        if (heartbeatRun_.reading) {
            sendPresence();
            return;
        }
        QString saltError;
        const QByteArray salt = ensurePathIdSalt(&saltError);
        if (salt.isEmpty()) {
            lastError_ = saltError;
            heartbeatFailed(QStringLiteral("credential_store_unavailable"));
            return;
        }
        const QList<StoredSession> stored = journal_->sessions();
        // Sessions another machine owns stay out of this heartbeat (OwnedElsewhereSessions).
        QSet<QString> journalSessions;
        for (const StoredSession& session : stored)
            journalSessions.insert(session.id);
        ownedElsewhere_.retain(journalSessions);
        QSet<QString> heldBack = ownedElsewhere_.heldBack(QDateTime::currentMSecsSinceEpoch());
        // Not offered again until the relay is rejoined or its capability changes.
        heldBack.unite(unsupportedSessions_);
        const bool everyAdapter = relayTakesEveryAdapter_;
        const QHash<QString, QString> repositories = resolveWorktreeRepositories(*journal_);
        QHash<QString, QJsonObject> agentMetadata;
        // Only the sealed metadata carries this lifecycle hint. Explicit false clears a
        // previous true on the next heartbeat; no message body or recipient is exported.
        const QSet<QString> awaiting = journal_->sessionsAwaitingAgentReply();
        for (const StoredSession& session : stored)
            agentMetadata[session.id].insert(QStringLiteral("awaitingAgentReply"),
                                             awaiting.contains(session.id));
        // ADR 2026-12-28: what a refresh deleted, for devices that keep a copy. Only the
        // sealed metadata carries it.
        const QHash<QString, qint64> floors = journal_->historyFloors();
        for (auto it = floors.cbegin(); it != floors.cend(); ++it)
            agentMetadata[it.key()].insert(QStringLiteral("history_floor"),
                                           QJsonObject{{QStringLiteral("cursor"), it.value()}});
        const QHash<QString, QString> numbers = journal_->conversationNumbers();
        for (auto it = numbers.cbegin(); it != numbers.cend(); ++it)
            agentMetadata[it.key()].insert(QStringLiteral("number"), it.value());
        // #429: the phone shows each conversation's tags in the catalog's colours.
        QHash<QString, QString> tagColors;
        for (const auto& value : journal_->tagCatalog()) {
            const QJsonObject tag = value.toObject();
            tagColors.insert(tag.value(QStringLiteral("label")).toString().toLower(),
                             tag.value(QStringLiteral("color")).toString());
        }
        const QHash<QString, QJsonObject> senders =
            host_ ? host_->agentTurnSenders() : QHash<QString, QJsonObject>{};
        for (auto it = senders.cbegin(); it != senders.cend(); ++it)
            agentMetadata[it.key()].insert(QStringLiteral("agentTurn"), it.value());
        // A turn that ended with a background job still live waits on it, as the desktop row
        // shows; a zero clears the phone's previous count.
        const QHash<QString, int> liveJobs = host_ ? host_->liveJobCounts() : QHash<QString, int>{};
        for (const StoredSession& session : stored)
            agentMetadata[session.id].insert(QStringLiteral("liveJobs"),
                                             liveJobs.value(session.id));
        // ADR 0143 §6: the conversation that started an agent child, so the phone nests it as
        // the desktop does. Only the id: no task, context or path.
        const QHash<QString, QString> owners =
            host_ ? host_->agentSpawnOwners() : QHash<QString, QString>{};
        for (auto it = owners.cbegin(); it != owners.cend(); ++it)
            agentMetadata[it.key()].insert(QStringLiteral("spawnedBy"),
                                           QJsonObject{{QStringLiteral("sessionId"), it.value()}});
        // ADR 0116 §3: a member's team, its revision and the member's role; a conversation
        // on no team has no `team` field.
        const QHash<QString, QJsonObject> teams =
            host_ ? host_->teamMetadata() : QHash<QString, QJsonObject>{};
        QHash<QString, QString> teamPlacements;
        for (const auto& document : journal_->teamDocuments())
            teamPlacements.insert(document.value(QStringLiteral("id")).toString(),
                                  sidebarRepositoryKey(teamSidebarRepository(document)));
        for (auto it = teams.cbegin(); it != teams.cend(); ++it) {
            auto team = it.value();
            const auto placement =
                teamPlacements.constFind(team.value(QStringLiteral("id")).toString());
            if (placement != teamPlacements.cend()) {
                team.insert(QStringLiteral("sidebarPlacementKnown"), true);
                team.insert(QStringLiteral("sidebarRepositoryId"),
                            cloud_control::sidebarRepositoryId(*placement, salt));
                team.insert(QStringLiteral("sidebarRepositoryLabel"),
                            QFileInfo(*placement).fileName());
            }
            agentMetadata[it.key()].insert(QStringLiteral("team"), team);
        }
        const auto requestAccount = accountFence();
        const QString workspaceId = workspaceId_;
        const QString machineId = machineId_;
        const QPointer<CloudControlClient> guard(this);
        // Only one snapshot is read at a time (HeartbeatRun::reading), so the cache is handed to
        // its thread and back without sharing.
        heartbeatRun_.reading = true;
        heartbeatRun_.stage = HeartbeatStage::Snapshot;
        WorktreeRevisionCache revisionCache = std::move(revisionCache_);
        revisionCache_ = {};
        // Cannot be lost with an attempt that is given up: its thread still returns the cache.
        revisionCache.noteReads(std::exchange(worktreesRead_, {}),
                                QDateTime::currentMSecsSinceEpoch());
        heartbeatPool_.start([guard, attempt, stored, repositories, agentMetadata, tagColors,
                              requestAccount, workspaceId, machineId, salt, heldBack, everyAdapter,
                              revisionCache = std::move(revisionCache)]() mutable {
            QHash<QString, QJsonObject> metadata;
            revisionCache.retain(stored);
            const QList<QJsonArray> batches =
                heartbeatSessionBatches(OwnedElsewhereSessions::without(
                    CloudControlClient::sessionSnapshots(
                        stored, workspaceId, machineId, salt, repositories, &metadata,
                        agentMetadata, tagColors, &revisionCache,
                        QDateTime::currentMSecsSinceEpoch(), everyAdapter),
                    heldBack));
            QMetaObject::invokeMethod(
                guard,
                [guard, attempt, batches, metadata, requestAccount, heldBack,
                 revisionCache = std::move(revisionCache)]() mutable {
                    if (!guard)
                        return;
                    guard->heartbeatRun_.reading = false;
                    guard->revisionCache_ = std::move(revisionCache);
                    const bool late = attempt != guard->heartbeatRun_.attempt;
                    if (!guard->accountCurrent(requestAccount)) {
                        if (!late)
                            guard->heartbeatFailed(QStringLiteral("account_changed"));
                        return;
                    }
                    if (late) {
                        // Its attempt was given up and others only said that this machine is
                        // present. This snapshot is newer than what those sent.
                        if (guard->daemonToken_.isEmpty() ||
                            (guard->heartbeatInFlight_ &&
                             guard->heartbeatRun_.stage == HeartbeatStage::Credential)) {
                            guard->stateSyncTimer_.start(0); // read again, now from the cache
                            return;
                        }
                        guard->abandonHeartbeat();
                        guard->beginHeartbeat();
                    }
                    // Sessions left out are still refused: their events and keys stay here.
                    guard->refusalsThisHeartbeat_ = heldBack;
                    const auto sealed = guard->withSessionMetadata(batches, metadata);
                    if (sealed.isEmpty() && !batches.isEmpty()) {
                        guard->heartbeatFailed(QStringLiteral("sealing_failed"));
                        return;
                    }
                    guard->notePublishedRevisions(batches);
                    guard->sendHeartbeatBatches(sealed, 0, requestAccount);
                },
                Qt::QueuedConnection);
        });
    });
}

void CloudControlClient::sendHeartbeatBatches(const QList<QJsonArray>& batches,
                                              const qsizetype index,
                                              const AccountFence& requestAccount,
                                              const std::optional<QJsonArray>& catalog) {
    const auto& machineId = requestAccount.machine;
    heartbeatRun_.stage = HeartbeatStage::Sending;
    if (!accountCurrent(requestAccount)) {
        heartbeatFailed(QStringLiteral("account_changed"));
        return;
    }
    if (index >= batches.size()) {
        heartbeatAccepted();
        lastError_.clear();
        // Which conversations the relay refuses is not known yet, so events and keys wait.
        if (heartbeatRun_.presenceOnly)
            return;
        if (catalog)
            publishedSnapshot_ = PublishedSnapshot{requestAccount, batches};
        refusedSessions_ = refusalsThisHeartbeat_;
        // The relay answers again: uploads that only failed to reach it need not wait.
        eventUploadBackoff_.removeIf([](const QHash<QString, EventUploadBackoff>::iterator entry) {
            return !entry->refused;
        });
        uploadEvents();
        distributeKeys();
        return;
    }
    if (!catalog) {
        // One catalog, sealed once, serves every batch of this heartbeat.
        const auto published = publishedWorktrees();
        if (!published) {
            heartbeatFailed(QStringLiteral("credential_store_unavailable"));
            return;
        }
        sendHeartbeatBatches(heartbeatBatchesWithinLimit(batches, *published), index,
                             requestAccount, published);
        return;
    }
    const QJsonArray& worktrees = *catalog;
    QJsonObject body{
        {QStringLiteral("machineId"), machineId},
        {QStringLiteral("controlProtocolVersion"), 2},
        // ADR 0116 §1: this daemon serves team commands and writes the `team` metadata.
        {QStringLiteral("capabilities"), cloud_control::daemonCapabilities()},
        {QStringLiteral("localProtocolVersion"), 0},
        {QStringLiteral("daemonVersion"), QStringLiteral(FAIFOCODE_PRODUCT_VERSION)},
        {QStringLiteral("observedAt"),
         QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    QJsonArray deletions;
    for (const auto& value : journal_->deletionWork(64, true)) {
        const auto work = value.toObject();
        if (!work.value("cloud_acked").toBool())
            deletions.append(work.value("deletion"));
    }
    // One unchanged request stands for every batch, so only the first can be one.
    const std::optional<QString> unchanged =
        index == 0 && deletions.isEmpty()
            ? unchangedHeartbeat_.digest(machineId, batches, worktrees)
            : std::nullopt;
    if (unchanged) {
        body.insert(QStringLiteral("unchanged"), *unchanged);
    } else {
        body.insert(QStringLiteral("sessions"), batches.at(index));
        body.insert(QStringLiteral("worktrees"), worktrees);
        if (!deletions.isEmpty())
            body.insert("deletions", deletions);
        if (batches.size() > 1) {
            body.insert(QStringLiteral("batchIndex"), qint64(index));
            body.insert(QStringLiteral("batchCount"), qint64(batches.size()));
        }
    }
    auto answered = [this, attempt = heartbeatRun_.attempt, batches, index, requestAccount,
                     catalog = worktrees, unchanged](const int status, const QJsonValue& value,
                                                     const QString& transportError,
                                                     const QJsonArray& sent) {
        if (attempt != heartbeatRun_.attempt)
            return;
        // An unchanged heartbeat names no worktrees of its own.
        const QJsonArray& worktrees = unchanged ? catalog : sent;
        if (!accountCurrent(requestAccount)) {
            heartbeatFailed(QStringLiteral("account_changed"));
            return;
        }
        if (status != 202 || !transportError.isEmpty())
            unchangedHeartbeat_.forget();
        // The relay no longer holds that snapshot, or predates unchanged heartbeats:
        // send the snapshot itself now rather than leave the machine a heartbeat behind.
        if (unchanged && transportError.isEmpty() && (status == 409 || status == 422)) {
            // With the worktrees as they are now: a command may just have published a new one, and
            // a list without it would mark it as gone.
            sendHeartbeatBatches(batches, index, requestAccount);
            return;
        }
        if (status != 202 || !transportError.isEmpty()) {
            heartbeatFailed(transportError.isEmpty()
                                ? responseCode(value, QStringLiteral("heartbeat_failed"))
                                : QStringLiteral("transport_failed"));
            lastError_ = transportError.isEmpty()
                             ? responseCode(value, QStringLiteral("heartbeat_failed"))
                             : transportError;
            if (status == 401) {
                daemonToken_.clear();
            }
            // The relay may be another one, or rolled back, when it next answers.
            relayTakesEveryAdapter_ = false;
            unsupportedSessions_.clear();
            // A relay that cannot read the sealed metadata refuses the whole heartbeat;
            // later heartbeats go without it, and without any name, rather than leave the
            // machine offline.
            if (lastError_ == QStringLiteral("invalid_session_metadata"))
                sessionMetadataRefused_ = true;
            return;
        }
        if (unchanged)
            unchangedHeartbeat_.confirm(*unchanged, value);
        else if (index + 1 == batches.size())
            unchangedHeartbeat_.remember(requestAccount.machine, batches, worktrees, value);
        if (!unchanged)
            ownedElsewhere_.note(batches.at(index), value, QDateTime::currentMSecsSinceEpoch());
        negotiatePeerTransport(value);
        refusalsThisHeartbeat_.unite(heartbeatRefusedSessions(value));
        unsupportedSessions_.unite(
            heartbeatRefusedSessions(value, QStringLiteral("session_adapter_unsupported")));
        for (const auto& entry : value.toObject().value("acceptedDeletions").toArray()) {
            const auto deletion = entry.toObject();
            (void)journal_->acknowledgeCloudDeletion(
                deletion.value("sessionId").toString(),
                deletion.value("sessionGeneration").toInteger(),
                deletion.value("operationId").toString());
        }
        // Each accepted batch shows this machine present, so the next one gets its own time.
        armHeartbeatDeadline();
        sendHeartbeatBatches(batches, unchanged ? batches.size() : index + 1, requestAccount,
                             worktrees);
    };
    postHeartbeat(body, std::move(answered), heartbeatRun_.attempt);
}

QByteArray CloudControlClient::eventAssociatedData(const QJsonObject& event,
                                                   const QJsonObject& content) const {
    return CloudCrypto::canonical(
        {QStringLiteral("ketplus"), 2, QStringLiteral("event"), workspaceId_,
         event.value(QStringLiteral("session_id")),
         event.value(QStringLiteral("session_generation")), event.value(QStringLiteral("cursor")),
         event.value(QStringLiteral("turn_sequence")), event.value(QStringLiteral("event_type")),
         content.value(QStringLiteral("keyId")), content.value(QStringLiteral("keyEpoch")),
         content.value(QStringLiteral("senderDeviceId")),
         content.value(QStringLiteral("senderKeyVersion"))});
}

bool CloudControlClient::isLiveGeneration(const QString& sessionId, const qint64 generation) const {
    return generation > 0 && journal_->sessionHead(sessionId).generation == generation;
}

void CloudControlClient::uploadSessionEvents(const QString& sessionId, const qint64 generation,
                                             qint64 afterCursor) {
    // Also ends the chain of an upload that was in flight when forward-only began.
    if (eventsForwardOnly() || !isLiveGeneration(sessionId, generation))
        return;
    const QString scope = uploadScope();
    const qint64 durable = journal_->cloudUploadCursor(scope, sessionId, generation);
    if (durable < 0) {
        lastError_ = journal_->errorString();
        return;
    }
    // The known cursor also counts the head forward-only was withdrawn at; it is read from the
    // credential store only when this process has not cached it yet.
    {
        const QString key = QStringLiteral("%1:%2").arg(sessionId).arg(generation);
        const auto known = knownUploadedCursors_.constFind(key);
        const qint64 cached =
            known != knownUploadedCursors_.cend() ? *known : uploadedCursor(sessionId, generation);
        if (cached < 0)
            return;
        afterCursor = std::max({afterCursor, durable, cached});
    }
    const QString uploadKey = QStringLiteral("%1:%2").arg(sessionId).arg(generation);
    if (eventUploadsInFlight_.contains(uploadKey))
        return;
    if (const auto backoff = eventUploadBackoff_.constFind(uploadKey);
        backoff != eventUploadBackoff_.cend() && !backoff->retryAt.hasExpired())
        return;
    const int countLimit = eventUploadLimits_.value(uploadKey, maximumEventUploadCount);
    const QJsonArray local = journal_->eventsAfter(sessionId, generation, afterCursor, countLimit);
    if (local.isEmpty())
        return;
    QJsonArray cloud;
    qsizetype cloudBytes = 0;
    // A batch carries as many events as fit the relay's request limit; the rest wait for the
    // next request. Counting alone sent 100 large chunks at once, which the relay refused on
    // every retry.
    // Plaintext item metadata for relay compaction, outside the signed content; an envelope
    // cached before it existed gains it when sent.
    const auto withItemMetadata = [&sessionId, generation](QJsonObject cloudEvent,
                                                           const QJsonObject& event) {
        const QJsonObject metadata = cloudItemMetadata(
            sessionId, generation, event.value(QStringLiteral("event_type")).toString(),
            event.value(QStringLiteral("payload")).toObject());
        for (auto field = metadata.begin(); field != metadata.end(); ++field)
            cloudEvent.insert(field.key(), field.value());
        return cloudEvent;
    };
    const auto join = [&cloud, &cloudBytes, countLimit,
                       &withItemMetadata](const QJsonObject& cached, const QJsonObject& event) {
        const QJsonObject cloudEvent = withItemMetadata(cached, event);
        const qsizetype bytes = QJsonDocument(cloudEvent).toJson(QJsonDocument::Compact).size();
        if (!eventJoinsUpload(cloudBytes, int(cloud.size()), bytes, countLimit))
            return false;
        cloud.append(cloudEvent);
        cloudBytes += bytes + 1;
        return true;
    };
    QString cryptoError;
    for (const QJsonValue& value : local) {
        const QJsonObject event = value.toObject();
        const qint64 cursor = event.value(QStringLiteral("cursor")).toInteger();
        QJsonObject cloudEvent = journal_->cloudEvent(sessionId, generation, cursor);
        if (!cloudEvent.isEmpty() && cloudEvent.value(QStringLiteral("turnSequence")) !=
                                         event.value(QStringLiteral("turn_sequence"))) {
            if (!journal_->discardCloudEvent(sessionId, generation, cursor)) {
                lastError_ = journal_->errorString();
                return;
            }
            cloudEvent = {};
        }
        if (!cloudEvent.isEmpty()) {
            const QJsonObject content = cloudEvent.value(QStringLiteral("content")).toObject();
            const QString expectedKeyId = QStringLiteral("%1:%2:1").arg(sessionId).arg(generation);
            const bool metadataMatches =
                journal_->cloudEventProjectionPolicyVersion(sessionId, generation, cursor) ==
                    LocalJournal::currentCloudProjectionPolicyVersion &&
                cloudEvent.value(QStringLiteral("sessionId")).toString() == sessionId &&
                cloudEvent.value(QStringLiteral("sessionGeneration")).toInteger(-1) == generation &&
                cloudEvent.value(QStringLiteral("cursor")).toInteger(-1) == cursor &&
                cloudEvent.value(QStringLiteral("turnSequence")) ==
                    event.value(QStringLiteral("turn_sequence")) &&
                cloudEvent.value(QStringLiteral("eventType")) ==
                    event.value(QStringLiteral("event_type")) &&
                content.value(QStringLiteral("keyId")).toString() == expectedKeyId &&
                content.value(QStringLiteral("keyEpoch")).toInt(-1) == 1 &&
                content.value(QStringLiteral("senderDeviceId")).toString() == machineId_ &&
                content.value(QStringLiteral("senderKeyVersion")).toInt(-1) == machineKeyVersion_;
            QString validationError;
            const QJsonObject publicKeys = crypto_.publicKeys(&validationError);
            const QByteArray signingPublic = CloudCrypto::fromBase64Url(
                publicKeys.value(QStringLiteral("signingPublicKey")).toString());
            const QByteArray plaintext =
                metadataMatches && signingPublic.size() == 32
                    ? crypto_.decrypt(content, eventAssociatedData(event, content), signingPublic,
                                      sessionId, generation, &validationError)
                    : QByteArray{};
            const QByteArray expectedPlaintext =
                QJsonDocument(projectEventPayloadForCloud(
                                  event.value(QStringLiteral("event_type")).toString(),
                                  event.value(QStringLiteral("payload")).toObject()))
                    .toJson(QJsonDocument::Compact);
            if (!metadataMatches || plaintext.isEmpty() || plaintext != expectedPlaintext) {
                // Fail this upload closed, but make the condition recoverable.
                // The local journal remains authoritative, so the next retry
                // will recreate this envelope using the current projection policy
                // and current key scope.
                if (!journal_->discardCloudEvent(sessionId, generation, cursor)) {
                    lastError_ = journal_->errorString();
                    return;
                }
                lastError_ = QStringLiteral("cloud_event_cache_requires_reconciliation");
                return;
            }
            if (!join(cloudEvent, event))
                break;
            continue;
        }
        cloudEvent = sealEvent(event, sessionId, generation, &cryptoError);
        if (cloudEvent.isEmpty()) {
            lastError_ = cryptoError;
            return;
        }
        if (!journal_->storeCloudEvent(sessionId, generation, cursor, cloudEvent)) {
            lastError_ = journal_->errorString();
            return;
        }
        if (!join(cloudEvent, event))
            break;
    }
    qint64 highestSent = 0;
    for (const QJsonValue& sent : cloud)
        highestSent =
            qMax(highestSent, sent.toObject().value(QStringLiteral("cursor")).toInteger());
    if (!journal_->prepareCloudEventUpload(cloud)) {
        lastError_ = journal_->errorString();
        return;
    }
    const auto requestAccount = accountFence();
    eventUploadsInFlight_.insert(uploadKey);
    request(
        "POST", QStringLiteral("/v2/events:append"),
        QJsonObject{{QStringLiteral("machineId"), machineId_}, {QStringLiteral("events"), cloud}},
        daemonToken_, {},
        [this, sessionId, generation, afterCursor, uploadKey, highestSent, cloud, scope,
         requestAccount, sent = int(cloud.size())](const int status, const QJsonValue& value,
                                                   const QString& transportError) {
            eventUploadsInFlight_.remove(uploadKey);
            // This request owns the slot until its callback; stale account replies
            // release that slot but must not mutate progress, receipts or backoff.
            if (!accountCurrent(requestAccount) || scope != uploadScope())
                return;
            // Deleted while in flight: no retry, receipt or progress for its history.
            if (!isLiveGeneration(sessionId, generation)) {
                eventUploadLimits_.remove(uploadKey);
                eventUploadBackoff_.remove(uploadKey);
                return;
            }
            // The batch was too large for the relay, or for a proxy or tunnel in front of it that
            // answers in HTML: send half as many events rather than the same refused batch again.
            if (status == 413 && sent > 1) {
                eventUploadLimits_.insert(uploadKey, sent / 2);
                uploadSessionEvents(sessionId, generation, afterCursor);
                return;
            }
            // The relay stores no events while its forward-only switch is on, whatever this
            // daemon last heard: forward from now on instead of retrying, as a heartbeat answer
            // with forward-only would have it do (TRANSPORT.md on the relay side).
            if (status == 409 && transportError.isEmpty() &&
                responseCode(value, {}) == QStringLiteral("events_forward_only")) {
                eventUploadBackoff_.remove(uploadKey);
                relayRefusesUploadsUntil_.setRemainingTime(relayRefusalHoldMilliseconds);
                if (!eventsForwardOnly())
                    qInfo("the relay stores no events; forwarding them to clients instead");
                followEventsForwardOnly(true);
                return;
            }
            if (status != 202 || !transportError.isEmpty()) {
                lastError_ = status == 413
                                 ? responseCode(value, QStringLiteral("request_too_large"))
                             : transportError.isEmpty()
                                 ? responseCode(value, QStringLiteral("event_upload_failed"))
                                 : transportError;
                if (status == 401) {
                    // Uploads resume with the next credential, not after a wait.
                    daemonToken_.clear();
                    return;
                }
                EventUploadBackoff& backoff = eventUploadBackoff_[uploadKey];
                backoff.failures += 1;
                backoff.refused = eventUploadRefused(status);
                backoff.gap =
                    status == 409 && responseCode(value, {}) == QStringLiteral("event_cursor_gap");
                const qint64 delay =
                    eventUploadBackoffMilliseconds(backoff.failures, backoff.refused, backoff.gap);
                backoff.retryAt.setRemainingTime(delay);
                qWarning("event upload for session %s failed: %d %s; next attempt in %llds",
                         qUtf8Printable(sessionId), status, qUtf8Printable(lastError_),
                         delay / 1000);
                return;
            }
            eventUploadBackoff_.remove(uploadKey);
            qint64 accepted = 0;
            for (const QJsonValue& item :
                 object(value).value(QStringLiteral("acceptedThrough")).toArray()) {
                const QJsonObject cursor = item.toObject();
                if (cursor.value(QStringLiteral("sessionId")).toString() == sessionId &&
                    cursor.value(QStringLiteral("sessionGeneration")).toInteger() == generation) {
                    accepted = qMax(accepted, cursor.value(QStringLiteral("cursor")).toInteger());
                }
            }
            // The relay can only accept what this request carried. Never acknowledge or delete
            // local cloud events beyond the highest cursor actually sent.
            if (accepted > highestSent) {
                lastError_ = QStringLiteral("cloud_event_ack_beyond_upload");
                accepted = highestSent;
            }
            if (const int limit = eventUploadLimits_.value(uploadKey, maximumEventUploadCount);
                limit < maximumEventUploadCount) {
                if (limit * 2 >= maximumEventUploadCount)
                    eventUploadLimits_.remove(uploadKey);
                else
                    eventUploadLimits_.insert(uploadKey, limit * 2);
            }
            if (accepted > 0) {
                // The cursor this process knows, cached so a chunk does not read the credential
                // store. An upload in flight across forward-only must not move it back behind the
                // head it was advanced to.
                const auto known = knownUploadedCursors_.constFind(uploadKey);
                const qint64 previous = known != knownUploadedCursors_.cend()
                                            ? *known
                                            : uploadedCursor(sessionId, generation);
                knownUploadedCursors_.insert(uploadKey, qMax(previous, accepted));
                // The journal's scoped upload progress is the durable record of what the relay
                // accepted; the credential store is not written here. Each credential write
                // rewrites the whole macOS Keychain item, and every such SecItemUpdate leaves a
                // 112 KB region behind in Security.framework, so an accepted batch per event
                // grew the daemon by gigabytes over a day.
                if (!journal_->acknowledgeCloudEventUpload(scope, sessionId, generation, cloud,
                                                           accepted) ||
                    !journal_->acknowledgeCursor(QStringLiteral("cloud-control-v2"), sessionId,
                                                 generation, accepted) ||
                    !journal_->pruneAcknowledgedCloudEvents()) {
                    registeredCloudCursors_.remove(uploadKey);
                    knownUploadedCursors_.remove(uploadKey);
                    lastError_ = journal_->errorString();
                    return;
                }
                uploadSessionEvents(sessionId, generation, accepted);
            }
        });
}

void CloudControlClient::distributeKeys() {
    const auto fence = accountFence();
    if (!accountCurrent(fence) || daemonToken_.isEmpty())
        return;
    request(
        "GET", QStringLiteral("/v2/devices"), {}, daemonToken_, {},
        [this, fence](const int status, const QJsonValue& value, const QString& transportError) {
            if (!accountCurrent(fence))
                return;
            if (status != 200 || !value.isArray() || !transportError.isEmpty()) {
                if (!transportError.isEmpty())
                    lastError_ = transportError;
                return;
            }
            // Only devices pinned on this Mac receive session keys (#87).
            QJsonArray devices = trustedDevices(value.toArray(), fence);
            QString cryptoError;
            QStringList deliveries;
            const auto envelopes = sessionKeyEnvelopes(devices, true, maximumSessionKeyEnvelopes,
                                                       &devices, &cryptoError, &deliveries);
            if (!cryptoError.isEmpty()) {
                lastError_ = cryptoError;
                return;
            }
            signaling_->refreshDevices(devices);
            // The relay's own list: the pins are read again together with the key.
            distributeWorktreeKey(value.toArray());
            if (envelopes.isEmpty())
                return;
            request("POST", QStringLiteral("/v2/session-keys:append"),
                    QJsonObject{{QStringLiteral("envelopes"), envelopes}}, daemonToken_, {},
                    [this, fence, deliveries](const int appendStatus, const QJsonValue& appendValue,
                                              const QString& appendError) {
                        if (!accountCurrent(fence))
                            return;
                        if (appendStatus == 202 && appendError.isEmpty())
                            noteSessionKeysDelivered(deliveries);
                        if (appendStatus != 202 || !appendError.isEmpty()) {
                            lastError_ =
                                appendError.isEmpty()
                                    ? responseCode(appendValue,
                                                   QStringLiteral("session_key_upload_failed"))
                                    : appendError;
                        }
                    });
        });
}

} // namespace faifocode::daemon
