#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "runtime/ProviderHandoff.h"
#include "runtime/SessionHost.h"

#include <QJsonDocument>
#include <QPointer>

#include <utility>

namespace faifocode::daemon {
namespace {
// Time left to commands between two purge passes, and to further deletions before their
// provider cleanup starts.
constexpr int purgePauseMs = 15;
constexpr int deletionWorkDelayMs = 50;
constexpr int historyCutThreadPage = 64;

std::optional<QJsonArray> threadsOf(const StoredSession& session) {
    const auto document = QJsonDocument::fromJson(session.providerThreads.toUtf8());
    if (!document.isObject())
        return std::nullopt;
    const auto threads = document.object();
    for (auto provider = threads.begin(); provider != threads.end(); ++provider) {
        if (provider.key().isEmpty() || !provider.value().isObject())
            return std::nullopt;
        const auto entry = provider.value().toObject();
        // Unknown fields may carry ownership in a newer format. Preserve them
        // for recovery instead of proving absence from a partial interpretation.
        // `seen_cursor` is a read marker earlier daemons stored here; it names no thread.
        for (auto field = entry.begin(); field != entry.end(); ++field)
            if (field.key() != "thread_id" && field.key() != "retired_thread_ids" &&
                field.key() != "seen_cursor")
                return std::nullopt;
        if (entry.contains("seen_cursor") && !entry.value("seen_cursor").isDouble())
            return std::nullopt;
        if (entry.contains("thread_id") && !entry.value("thread_id").isString())
            return std::nullopt;
        if (entry.contains("retired_thread_ids")) {
            if (!entry.value("retired_thread_ids").isArray())
                return std::nullopt;
            for (const auto& id : entry.value("retired_thread_ids").toArray())
                if (!id.isString())
                    return std::nullopt;
        }
    }
    return provider_handoff::threadReferences(session.adapter, session.threadId, threads);
}
bool referenced(const QList<QPair<QString, QJsonArray>>& ownership, const QString& except,
                const QString& provider, const QString& threadId) {
    const QJsonObject target{{"provider", provider}, {"thread_id", threadId}};
    for (const auto& session : ownership)
        if (session.first != except && session.second.contains(target))
            return true;
    return false;
}
} // namespace

std::optional<SessionHost::ThreadOwnership> SessionHost::readThreadOwnership() const {
    const auto sessions = journal_->readSessions();
    if (!sessions)
        return std::nullopt;
    ThreadOwnership result;
    for (const auto& session : *sessions) {
        const auto threads = threadsOf(session);
        if (!threads)
            return std::nullopt;
        result.append({session.id, *threads});
    }
    return result;
}

std::optional<QJsonArray> SessionHost::providerCleanupTargets(const StoredSession& session,
                                                              const ThreadOwnership& retained) {
    QJsonArray targets;
    const auto owned = threadsOf(session);
    if (!owned)
        return std::nullopt;
    for (const auto& value : *owned) {
        const auto target = value.toObject();
        if (!referenced(retained, session.id, target.value("provider").toString(),
                        target.value("thread_id").toString()))
            targets.append(target);
    }
    return targets;
}

void SessionHost::scheduleHistoryPurge(const int delayMs) {
    if (historyPurgeScheduled_)
        return;
    historyPurgeScheduled_ = true;
    QTimer::singleShot(delayMs, this, [this] {
        historyPurgeScheduled_ = false;
        purgeDeletedHistory();
    });
}

void SessionHost::purgeDeletedHistory() {
    // One short pass at a time, with a pause between passes, keeps commands answered while a
    // large history drains.
    switch (journal_->purgeDeletedSessionHistory()) {
    case LocalJournal::HistoryPurge::Progress:
        retentionAfterPurge_ = true;
        scheduleHistoryPurge(purgePauseMs);
        return;
    case LocalJournal::HistoryPurge::Deferred:
        scheduleHistoryPurge(250);
        return;
    case LocalJournal::HistoryPurge::Failed:
        // The marker stays durable; the periodic deletion work retries.
        qWarning("Deleted session history cleanup deferred: %s",
                 qUtf8Printable(journal_->errorString()));
        if (journal_->hasPendingHistoryCut())
            purgeCutHistory();
        return;
    case LocalJournal::HistoryPurge::Idle:
        if (journal_->hasPendingHistoryCut()) {
            purgeCutHistory();
            return;
        }
        if (std::exchange(retentionAfterPurge_, false) && !journal_->pruneRetention())
            qWarning("Journal retention pass failed: %s", qUtf8Printable(journal_->errorString()));
        return;
    }
}

void SessionHost::purgeCutHistory() {
    std::optional<HistoryCut> drained;
    switch (journal_->purgeHistoryCut(&historyCutPosition_, &drained)) {
    case LocalJournal::HistoryPurge::Progress:
        retentionAfterPurge_ = true;
        if (drained) {
            if (!dropCutFiles(*drained) || !journal_->finishHistoryCut(*drained)) {
                // The row stays; the periodic deletion work retries.
                qWarning("Cut session file cleanup deferred for %s",
                         qUtf8Printable(drained->sessionId));
                continueAfterFailedCut();
                return;
            }
        }
        historyCutFailures_ = 0;
        scheduleHistoryPurge(purgePauseMs);
        return;
    case LocalJournal::HistoryPurge::Deferred:
        scheduleHistoryPurge(250);
        return;
    case LocalJournal::HistoryPurge::Failed:
        // The row stays; the periodic deletion work retries.
        qWarning("Cut session history cleanup deferred: %s",
                 qUtf8Printable(journal_->errorString()));
        continueAfterFailedCut();
        return;
    case LocalJournal::HistoryPurge::Idle:
        return;
    }
}

// The cuts behind a failed one go on; after a whole round of failures the periodic work waits.
void SessionHost::continueAfterFailedCut() {
    if (++historyCutFailures_ < journal_->pendingHistoryCutCount())
        scheduleHistoryPurge(purgePauseMs);
}

void SessionHost::scheduleDeletionWork() {
    if (std::exchange(deletionWorkScheduled_, true))
        return;
    QTimer::singleShot(deletionWorkDelayMs, this, [this] {
        deletionWorkScheduled_ = false;
        processDeletionWork();
    });
}

void SessionHost::scheduleActivityBackfill(const int delayMs) {
    if (activityBackfillScheduled_)
        return;
    activityBackfillScheduled_ = true;
    QTimer::singleShot(delayMs, this, [this] {
        activityBackfillScheduled_ = false;
        backfillActivity();
    });
}

void SessionHost::backfillActivity() {
    switch (journal_->backfillActivityGroups()) {
    case LocalJournal::ActivityBackfill::Progress:
        scheduleActivityBackfill(0);
        return;
    case LocalJournal::ActivityBackfill::Deferred:
        scheduleActivityBackfill(250);
        return;
    case LocalJournal::ActivityBackfill::Failed:
        // The marker stays durable; the periodic deletion work retries.
        qWarning("Activity index backfill deferred: %s", qUtf8Printable(journal_->errorString()));
        return;
    case LocalJournal::ActivityBackfill::Idle:
        return;
    }
}

void SessionHost::processDeletionWork() {
    historyCutFailures_ = 0;
    if (journal_->hasPendingHistoryPurge() || journal_->hasPendingHistoryCut())
        scheduleHistoryPurge(0);
    if (journal_->hasPendingActivityBackfill())
        scheduleActivityBackfill(0);
    std::optional<ThreadOwnership> retained;
    for (const auto& value : journal_->deletionWork(64, false, deletionWorkCursor_)) {
        if (providerCleanupInFlight_.size() >= 4)
            break;
        const auto work = value.toObject();
        deletionWorkCursor_ = work.value("work_id").toInteger();
        const auto deletion = work.value("deletion").toObject();
        const auto id = deletion.value("sessionId").toString();
        const auto generation = deletion.value("sessionGeneration").toInteger();
        for (const auto& value : work.value("provider_targets").toArray()) {
            if (providerCleanupInFlight_.size() >= 4)
                break;
            const auto target = value.toObject();
            const auto provider = target.value("provider").toString();
            const auto thread = target.value("thread_id").toString();
            if (providerCleanupInFlight_.contains(provider + ':' + thread))
                continue;
            // A retained conversation wins over a queued cleanup, including after restart.
            if (!retained)
                retained = readThreadOwnership();
            if (!retained) {
                qWarning("Provider cleanup deferred: retained session ownership is unreadable or "
                         "unsupported.");
                return;
            }
            if (referenced(*retained, {}, provider, thread)) {
                journal_->completeProviderCleanup(id, generation, provider, thread);
                continue;
            }
            cleanUpThread(provider, thread, &providerCleanupInFlight_,
                          [this, id, generation, provider, thread] {
                              journal_->completeProviderCleanup(id, generation, provider, thread);
                          });
        }
    }
    // The threads of conversations a team refresh cut off from their history.
    // One page per pass; one row more tells whether another page follows.
    QList<HistoryCutThread> threads =
        journal_->historyCutThreads(historyCutThreadCursor_, historyCutThreadPage + 1);
    if (threads.isEmpty() && historyCutThreadCursor_ > 0)
        threads = journal_->historyCutThreads(0, historyCutThreadPage + 1);
    const bool more = threads.size() > historyCutThreadPage;
    if (more)
        threads.removeLast();
    for (const HistoryCutThread& target : std::as_const(threads)) {
        if (historyCutThreadsInFlight_.size() >= 4)
            return;
        historyCutThreadCursor_ = target.row;
        if (historyCutThreadsInFlight_.contains(target.provider + ':' + target.threadId))
            continue;
        if (!retained)
            retained = readThreadOwnership();
        if (!retained)
            return;
        if (referenced(*retained, {}, target.provider, target.threadId)) {
            journal_->completeHistoryCutThread(target.provider, target.threadId);
            continue;
        }
        cleanUpThread(target.provider, target.threadId, &historyCutThreadsInFlight_,
                      [this, target] {
                          journal_->completeHistoryCutThread(target.provider, target.threadId);
                      });
    }
    // The next page follows soon; after the last one the periodic work starts over.
    if (more)
        scheduleDeletionWork();
    else
        historyCutThreadCursor_ = 0;
}

void SessionHost::cleanUpThread(const QString& provider, const QString& threadId,
                                QSet<QString>* inFlight, std::function<void()> done) {
    // Only Codex and Claude delete provider threads.
    ProviderAdapter* const adapter =
        provider == "codex" || provider == "claude" ? availableProvider(provider) : nullptr;
    if (adapter == nullptr)
        return; // Keep unsupported/unavailable cleanup durable.
    const QString key = provider + ':' + threadId;
    inFlight->insert(key);
    // A provider that never answers gives its slot back; the target stays for a later pass.
    const auto expired = std::make_shared<bool>(false);
    auto* deadline = new QTimer(this);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, this, [inFlight, key, expired, deadline] {
        *expired = true;
        inFlight->remove(key);
        deadline->deleteLater();
    });
    deadline->start(providerCleanupTimeoutMs_);
    const QPointer<SessionHost> guard(this);
    auto completed = [guard, provider, threadId, key, inFlight, expired,
                      timer = QPointer<QTimer>(deadline),
                      done = std::move(done)](const QJsonObject&, const QString& error) {
        if (!guard)
            return;
        // A late answer must not free the slot of a newer attempt.
        if (!*expired) {
            inFlight->remove(key);
            delete timer.data();
        }
        // Codex says "no rollout found for thread id" for a thread it no longer has.
        const bool missing =
            error.contains(threadId) && (error.contains("not found", Qt::CaseInsensitive) ||
                                         error.contains("no rollout found", Qt::CaseInsensitive));
        if (error.isEmpty() || missing) {
            done();
            guard->scheduleDeletionWork();
        } else {
            qWarning("Provider thread cleanup deferred (%s): %s", qUtf8Printable(provider),
                     qUtf8Printable(error));
        }
    };
    const QJsonObject args{{"threadId", threadId}};
    adapter->call("thread/delete", args, std::move(completed));
}
} // namespace faifocode::daemon
