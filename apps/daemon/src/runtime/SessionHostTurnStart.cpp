#include "runtime/ApprovalBroker.h"
#include "runtime/SessionHost.h"

#include <QFile>
#include <QPointer>

#include <limits>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace faifocode::daemon {

namespace {

// Keep the original directory open so its identity cannot be recycled while setup is pending.
class PinnedCheckout {
  public:
#ifdef Q_OS_WIN
    explicit PinnedCheckout(const QString& path)
        : handle_(CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)) {}
    ~PinnedCheckout() {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    bool matches(const QString& path) const {
        const PinnedCheckout current(path);
        BY_HANDLE_FILE_INFORMATION original{}, candidate{};
        return GetFileInformationByHandle(handle_, &original) &&
               GetFileInformationByHandle(current.handle_, &candidate) &&
               (original.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
               (candidate.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
               original.dwVolumeSerialNumber == candidate.dwVolumeSerialNumber &&
               original.nFileIndexHigh == candidate.nFileIndexHigh &&
               original.nFileIndexLow == candidate.nFileIndexLow;
    }

  private:
    HANDLE handle_;
#else
    explicit PinnedCheckout(const QString& path)
        : fd_(::open(QFile::encodeName(path).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {}
    ~PinnedCheckout() {
        if (fd_ >= 0)
            ::close(fd_);
    }
    bool matches(const QString& path) const {
        struct stat original{}, candidate{};
        return ::fstat(fd_, &original) == 0 &&
               ::stat(QFile::encodeName(path).constData(), &candidate) == 0 &&
               S_ISDIR(candidate.st_mode) && original.st_dev == candidate.st_dev &&
               original.st_ino == candidate.st_ino;
    }

  private:
    int fd_;
#endif
    Q_DISABLE_COPY_MOVE(PinnedCheckout)
};

} // namespace

SessionHost::RetryScope SessionHost::pinRetryTurnScope(const Session& session,
                                                       const QString& directory) {
    const auto checkout = std::make_shared<PinnedCheckout>(directory);
    const auto& stored = session.stored;
    if (!checkout->matches(directory) ||
        stored.currentTurnSequence == std::numeric_limits<qint64>::max())
        return {};
    const auto turn = stored.currentTurnSequence + 1; // journalTurnStart advances on admission.
    return std::make_shared<RetryTurnScope>(RetryTurnScope{
        directory, turn,
        [host = QPointer<SessionHost>(this), id = stored.id, generation = stored.generation, turn,
         directory, checkout, context = stored.contextRevision, adapter = stored.adapter,
         policy = stored.executionPolicy] {
            const auto stale =
                QStringLiteral("Message not sent: the original execution scope changed.");
            if (!host)
                return stale;
            const auto current = host->sessions_.constFind(id);
            if (current == host->sessions_.cend() || !current->startingTurn ||
                current->stored.generation != generation ||
                current->stored.currentTurnSequence != turn)
                return stale;
            if (current->stopRequested)
                return QStringLiteral("Message not sent: Retry was stopped.");
            if (current->stored.contextRevision != context || current->stored.adapter != adapter ||
                current->stored.executionPolicy != policy ||
                current->stored.worktreePath != directory ||
                host->executionDirectory(*current) != directory || !checkout->matches(directory))
                return stale;
            return QString{};
        }});
}

bool SessionHost::checkRetryScopeAfterSetup(Session& session, const RetryScope& retry) {
    if (!retry)
        return true;
    // A late response must not fail a newer turn or settle the same turn twice.
    if (!session.startingTurn || session.stored.currentTurnSequence != retry->turn)
        return false;
    const auto error = retry->check();
    if (error.isEmpty())
        return true;
    failTurnStart(session, error);
    return false;
}

bool SessionHost::journalTurnStart(Session& session, const QJsonObject& prompt,
                                   const QJsonObject& configuration, const QString& directory,
                                   const QString& executionSource, QString* error,
                                   const QJsonObject& decisionLaunch) {
    const QString id = session.stored.id;
    const qint64 generation = session.stored.generation;
    const QPointer<SessionHost> alive(this);
    if (!session.deferredJournal.isEmpty()) {
        if (error)
            *error = QStringLiteral("The local journal has events awaiting recovery.");
        return false;
    }
    if (!flushDelta(session, error) || alive.isNull())
        return false;
    auto current = sessions_.find(id);
    if (current == sessions_.end() || current->stored.generation != generation)
        return false;
    const auto events = journal_->appendTurnStart(current->stored, prompt, configuration, error,
                                                  executionSource, decisionLaunch);
    if (events.isEmpty())
        return false;
    current->lastJournalError.clear();
    current->submittedContextRevision = current->stored.contextRevision;
    current->submittedSourceCursor = events.first().toObject().value("cursor").toInteger();
    current->submittedExecutionDirectory = directory;
    current->stored.lastCursor = events.last().toObject().value("cursor").toVariant().toLongLong();
    ++current->stored.currentTurnSequence;
    current->postTurnCompactionCursor = 0;
    current->idleCompactionDue = {};
    current->turnContextTokens = -1;
    current->nativeCompactedThisTurn = false;
    current->stored.lastTurnStartedAt = events.first().toObject().value("sent_at").toString();
    // The database and in-memory acceptance state are complete before the first
    // signal. Defer question expiry / agent callbacks until all receipt events
    // have been published, so their new journal events follow the accepted pair.
    for (const auto& event : events) {
        emit eventReady(event.toObject());
        if (alive.isNull())
            return true;
        current = sessions_.find(id);
        if (current == sessions_.end() || current->stored.generation != generation)
            return true;
    }
    publishWorkReportScope(*current, events.first().toObject().value("cursor").toInteger());
    if (alive.isNull())
        return true;
    approvals_->expireAssistantQuestions(id, generation);
    if (alive.isNull())
        return true;
    for (const auto& event : events) {
        current = sessions_.find(id);
        if (current == sessions_.end() || current->stored.generation != generation)
            return true;
        const auto object = event.toObject();
        if (agents_)
            agents_->noteEvent(id, generation, object.value("event_type").toString(),
                               object.value("payload").toObject());
        if (alive.isNull())
            return true;
    }
    return true;
}

} // namespace faifocode::daemon
