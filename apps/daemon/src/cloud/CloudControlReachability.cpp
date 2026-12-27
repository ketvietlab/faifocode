#include "cloud/CloudControlClient.h"
#include "schedule/WakeWatch.h"
#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSet>
#include <QSslSocket>

#include <algorithm>
#include <utility>

// Keeping the relay reachable: when the machine wakes or changes network, when a heartbeat gets
// no answer, and when this process has no TLS at all.

namespace faifocode::daemon {
namespace {

// The relay shows a machine offline 45 s after its last heartbeat, and one goes out every 15 s.
// One that gets stuck is given up 25 s after the last good one at the latest, which leaves its
// replacement 20 s.
constexpr int firstDeadlineMilliseconds = 10'000;
// On a link too slow for that, each further attempt gets longer, up to the request timeout.
constexpr int lastDeadlineMilliseconds = 30'000;
// After a wake or a network change the connections are suspect, so they get less.
constexpr int suspectDeadlineMilliseconds = 4'000;
// The system reports one change of network as several.
constexpr int pathSettleMilliseconds = 300;
constexpr int quickRetries = 3;
constexpr qint64 failureLogMilliseconds = 5 * 60 * 1'000;

const QString unanswered = QStringLiteral("The relay did not answer in time.");

// Only names written here reach the log. A relay's answer is not trusted to hold a failure code
// where one belongs: a token or a device id can look just like one.
QString loggable(const QString& failure) {
    static const QSet<QString> known{
        // This end's own.
        QStringLiteral("account_changed"),
        QStringLiteral("credential_store_unavailable"),
        QStringLiteral("heartbeat_failed"),
        QStringLiteral("journal_unavailable"),
        QStringLiteral("no_answer"),
        QStringLiteral("no_credential"),
        QStringLiteral("sealing_failed"),
        QStringLiteral("transport_failed"),
        QStringLiteral("worktrees_slow"),
        // The relay's answers to a heartbeat.
        QStringLiteral("internal_error"),
        QStringLiteral("invalid_body"),
        QStringLiteral("invalid_daemon_access"),
        QStringLiteral("invalid_heartbeat"),
        QStringLiteral("invalid_request"),
        QStringLiteral("invalid_session_metadata"),
        QStringLiteral("invalid_session_snapshot"),
        QStringLiteral("invalid_worktree_metadata"),
        QStringLiteral("rate_limited"),
        QStringLiteral("relay_unavailable"),
        QStringLiteral("request_too_large"),
        QStringLiteral("snapshot_required"),
        QStringLiteral("unsupported_media_type"),
    };
    return known.contains(failure) ? failure : QStringLiteral("unnamed_failure");
}

} // namespace

void CloudControlClient::initializeReachability() {
    heartbeatRun_.deadline.setSingleShot(true);
    connect(&heartbeatRun_.deadline, &QTimer::timeout, this, &CloudControlClient::heartbeatOverdue);
    pathTimer_.setSingleShot(true);
    pathTimer_.setInterval(pathSettleMilliseconds);
    connect(&pathTimer_, &QTimer::timeout, this, &CloudControlClient::checkRelayPath);
    connect(&networkWatch_, &NetworkWatch::changed, this,
            [this] { notePathChange("the network changed"); });
    wakeWatch_ =
        std::make_unique<schedule::WakeWatch>(this, [this] { notePathChange("the machine woke"); });
}

bool CloudControlClient::secureTransportMissing() {
    if (baseUrl_.scheme() != QStringLiteral("https") || QSslSocket::supportsSsl())
        return false;
    tlsUnavailable_ = true;
    lastError_ = tlsUnavailableMessage();
    qCritical("TLS is unavailable in this process, so the relay cannot be reached until "
              "FaifoEngine restarts: no connection is attempted. Local work continues.");
    return true;
}

QString CloudControlClient::tlsUnavailableMessage() {
    return QStringLiteral("FaifoEngine cannot make secure connections until it restarts.");
}

void CloudControlClient::notePathChange(const char* cause) {
    pathCause_ = cause;
    if (!pathTimer_.isActive())
        pathTimer_.start();
}

void CloudControlClient::checkRelayPath() {
    if (machineId_.isEmpty() || tlsUnavailable_)
        return;
    qInfo("checking the relay connection now: %s", pathCause_);
    commandPollFailures_ = 0;
    commandPollRetryAt_ = QDeadlineTimer(0);
    wakeups_.checkNow();
    // One that is still reading worktrees has sent nothing yet and goes on.
    if (heartbeatInFlight_ && heartbeatRun_.stage != HeartbeatStage::Snapshot)
        abandonHeartbeat();
    heartbeatRun_.quickRetries = quickRetries;
    heartbeat();
    if (heartbeatInFlight_)
        heartbeatRun_.deadline.start(suspectDeadlineMilliseconds);
    pollCommands();
}

void CloudControlClient::dropConnections() {
    ++transportResets_;
    transport_->clearConnectionCache();
}

void CloudControlClient::armHeartbeatDeadline() {
    const int longer = std::min(heartbeatRun_.overdue, 2);
    heartbeatRun_.deadline.start(
        heartbeatRun_.deadlineMilliseconds > 0
            ? heartbeatRun_.deadlineMilliseconds
            : std::min(firstDeadlineMilliseconds << longer, lastDeadlineMilliseconds));
}

quint64 CloudControlClient::beginHeartbeat() {
    heartbeatInFlight_ = true;
    heartbeatRun_.stage = HeartbeatStage::Credential;
    heartbeatRun_.presenceOnly = false;
    heartbeatRun_.answers = transportAnswers_;
    heartbeatRun_.startedAt.start();
    armHeartbeatDeadline();
    return ++heartbeatRun_.attempt;
}

void CloudControlClient::heartbeatAccepted() {
    heartbeatInFlight_ = false;
    heartbeatRun_.deadline.stop();
    heartbeatRun_.overdue = 0;
    heartbeatRun_.quickRetries = 0;
    if (const int failures = std::exchange(heartbeatRun_.failures, 0); failures > 0)
        qInfo("relay heartbeat accepted again after %d failed, %lld ms after the first of them",
              failures, heartbeatRun_.failingSince.elapsed());
}

void CloudControlClient::heartbeatFailed(const QString& failure) {
    heartbeatInFlight_ = false;
    heartbeatRun_.deadline.stop();
    noteHeartbeatFailure(failure);
    if (heartbeatRun_.quickRetries > 0) {
        // Right after a wake the network is often not up yet: do not wait for the next tick.
        const int spent = quickRetries - heartbeatRun_.quickRetries--;
        stateSyncTimer_.start(1'000 << std::max(spent, 0));
    }
}

void CloudControlClient::noteHeartbeatFailure(const QString& failure) {
    if (heartbeatRun_.failures++ == 0)
        heartbeatRun_.failingSince.start();
    else if (!heartbeatRun_.failureLogged.hasExpired(failureLogMilliseconds))
        return;
    heartbeatRun_.failureLogged.start();
    qWarning("relay heartbeat failed: %s after %lld ms, %d in a row",
             qUtf8Printable(loggable(failure)), heartbeatRun_.startedAt.elapsed(),
             heartbeatRun_.failures);
}

// Ends the attempt without waiting for it: whatever still answers it is ignored.
void CloudControlClient::abandonHeartbeat() {
    ++heartbeatRun_.attempt;
    heartbeatInFlight_ = false;
    heartbeatRun_.deadline.stop();
    if (heartbeatRun_.stage == HeartbeatStage::Credential)
        abandonCredentialRequest();
    if (heartbeatRun_.reply)
        heartbeatRun_.reply->abort();
}

void CloudControlClient::heartbeatOverdue() {
    if (!heartbeatInFlight_)
        return;
    // A worktree that takes long to read says nothing about the relay. The next attempt reports
    // that this machine is present, and the snapshot follows when it is ready.
    const bool reading = heartbeatRun_.stage == HeartbeatStage::Snapshot;
    // Nothing at all answered meanwhile: every open connection is suspect.
    const bool silent = heartbeatRun_.answers == transportAnswers_;
    noteHeartbeatFailure(reading ? QStringLiteral("worktrees_slow") : QStringLiteral("no_answer"));
    abandonHeartbeat();
    if (!reading) {
        ++heartbeatRun_.overdue;
        heartbeatRun_.quickRetries = quickRetries;
        lastError_ = unanswered;
        if (silent)
            dropConnections();
    }
    heartbeat();
}

void CloudControlClient::abandonCredentialRequest() {
    if (!credentialRequestInFlight_)
        return;
    ++credentialAttempt_;
    finishCredentialWaiters(false, unanswered);
}

// While a snapshot is still being read: the conversations the relay already has, without those
// deleted since, and the worktrees as they are now, because a list without one a command published
// meanwhile would mark it as gone. It usually goes as its digest only. Before the first one there
// is none, and the heartbeat names no conversation: the relay keeps those a heartbeat leaves out as
// they are.
void CloudControlClient::sendPresence() {
    if (!publishedSnapshot_ || !accountCurrent(publishedSnapshot_->account)) {
        heartbeatRun_.presenceOnly = true;
        sendHeartbeatBatches({QJsonArray{}}, 0, accountFence());
        return;
    }
    const std::optional<QSet<QString>> live = journal_->sessionIds();
    if (!live) {
        heartbeatFailed(QStringLiteral("journal_unavailable"));
        return;
    }
    QList<QJsonArray> batches;
    for (const QJsonArray& batch : std::as_const(publishedSnapshot_->batches)) {
        QJsonArray kept;
        for (const QJsonValue& session : batch)
            if (live->contains(session.toObject().value(QStringLiteral("id")).toString()))
                kept.append(session);
        batches.append(kept);
    }
    refusalsThisHeartbeat_ = refusedSessions_;
    sendHeartbeatBatches(batches, 0, publishedSnapshot_->account);
}

} // namespace faifocode::daemon
