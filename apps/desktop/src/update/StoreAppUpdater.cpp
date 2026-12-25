#include "update/StoreAppUpdater.h"

#include <utility>

namespace faifocode {
namespace {

constexpr int dueCheckIntervalMs = 60 * 60 * 1000;
constexpr qint64 secondsBetweenChecks = 24 * 60 * 60;
constexpr int firstCheckDelayMs = 10'000;
constexpr int retryIntervalMs = 30'000;

} // namespace

StoreAppUpdater::StoreAppUpdater(std::unique_ptr<store::StoreUpdates> updates,
                                 std::unique_ptr<store::Relauncher> relauncher,
                                 std::unique_ptr<store::UpdatePreferences> preferences,
                                 QObject* parent)
    : AppUpdater(parent), updates_(std::move(updates)), relauncher_(std::move(relauncher)),
      preferences_(std::move(preferences)) {
    daily_.setInterval(dueCheckIntervalMs);
    connect(&daily_, &QTimer::timeout, this, &StoreAppUpdater::checkWhenDue);
    retry_.setSingleShot(true);
    retry_.setInterval(retryIntervalMs);
    connect(&retry_, &QTimer::timeout, this, &StoreAppUpdater::askAgain);
}

void StoreAppUpdater::start() {
    if (host_.reopenAfterUpdate)
        host_.reopenAfterUpdate(true);
    daily_.start();
    // A downloaded update is not remembered across runs, so every run asks the Store once.
    QTimer::singleShot(firstCheckDelayMs, this, [this] {
        if (automaticallyChecksForUpdates() && !busy_)
            check(false);
    });
}

void StoreAppUpdater::checkWhenDue() {
    const QDateTime last = lastUpdateCheck();
    if (automaticallyChecksForUpdates() && !busy_ &&
        (!last.isValid() || last.secsTo(QDateTime::currentDateTimeUtc()) >= secondsBetweenChecks))
        check(false);
}

void StoreAppUpdater::checkForUpdates() {
    if (busy_)
        return;
    if (!pendingVersion().isEmpty() && !pendingVersionDownloaded())
        download(host_.window ? host_.window() : 0);
    else
        check(true);
}

void StoreAppUpdater::check(const bool asked) {
    busy_ = true;
    errorText_.clear();
    noticeText_.clear();
    offersStorePage_ = false;
    emit stateChanged();
    updates_->check([this, asked](const store::CheckResult& result) {
        if (!result.answered) {
            finishStep(asked ? tr("FaifoCode could not check the Microsoft Store. Check your "
                                  "connection and try again.")
                             : QString{});
            return;
        }
        preferences_->setLastCheck(QDateTime::currentDateTimeUtc());
        if (!result.available) {
            downloadedVersion_.clear();
            waitingReason_.clear();
            retry_.stop();
            setPendingVersion({});
            finishStep();
            return;
        }
        // The Store does not always name the version it offers.
        const QString version = result.version.isEmpty() ? tr("update") : result.version;
        setPendingVersion(version, version == downloadedVersion_);
        finishStep();
        if (!pendingVersionDownloaded() && automaticallyDownloadsUpdates() &&
            updates_->canInstallSilently())
            download(0);
    });
}

void StoreAppUpdater::download(const quintptr window) {
    busy_ = true;
    errorText_.clear();
    noticeText_.clear();
    offersStorePage_ = false;
    emit stateChanged();
    const QString version = pendingVersion();
    updates_->download(window, [this, version, window](const store::Result result) {
        if (result == store::Result::Done) {
            downloadedVersion_ = version;
            setPendingVersion(version, true);
        }
        // A background download that failed is tried again with the next check.
        const bool report = result == store::Result::Failed && window != 0;
        offersStorePage_ = report;
        finishStep(report ? tr("The update could not be downloaded.") : QString{});
    });
}

void StoreAppUpdater::finishStep(const QString& error) {
    busy_ = false;
    errorText_ = error;
    emit stateChanged();
}

void StoreAppUpdater::restartToUpdate() {
    if (busy_ || !pendingVersionDownloaded() || !host_.holdEngine)
        return;
    errorText_.clear();
    noticeText_.clear();
    offersStorePage_ = false;
    if (host_.otherInstances() > 0) {
        waitFor(tr("Close the other FaifoCode windows first."));
        return;
    }
    busy_ = true;
    emit stateChanged();
    // Ask first, so documents are only asked about when the install can go ahead.
    host_.holdEngine(true, [this](const bool free, const QString& reason) {
        if (!free) {
            busy_ = false;
            waitFor(reason);
            return;
        }
        if (!host_.saveDocuments()) {
            finishStep();
            return;
        }
        holdAndInstall();
    });
}

void StoreAppUpdater::holdAndInstall() {
    host_.holdEngine(false, [this](const bool held, const QString& reason) {
        if (!held) {
            // An answer lost on the way may have left the engine holding; releasing one that
            // does not hold for this window changes nothing.
            host_.releaseEngine();
            busy_ = false;
            waitFor(reason);
            return;
        }
        install();
    });
}

void StoreAppUpdater::waitFor(const QString& reason) {
    waitingReason_ = reason;
    retry_.start();
    emit stateChanged();
}

void StoreAppUpdater::askAgain() {
    if (waitingReason_.isEmpty() || installing_)
        return;
    // A check or download in progress: ask again after it, or nobody ever would.
    if (busy_) {
        retry_.start();
        return;
    }
    if (host_.otherInstances() > 0) {
        waitFor(tr("Close the other FaifoCode windows first."));
        return;
    }
    host_.holdEngine(true, [this](const bool free, const QString& reason) {
        if (waitingReason_.isEmpty() || installing_)
            return;
        if (busy_) {
            retry_.start();
            return;
        }
        if (!free) {
            waitFor(reason);
            return;
        }
        // Free now: say so and leave the restart to the user.
        waitingReason_.clear();
        emit stateChanged();
    });
}

void StoreAppUpdater::install() {
    waitingReason_.clear();
    retry_.stop();
    installing_ = true;
    host_.setInstalling(true);
    emit stateChanged();
    relauncher_->start(store::RelaunchTarget::Application, [this](const bool ready) {
        if (!ready) {
            abandonInstall(tr("FaifoCode could not prepare to reopen itself, so nothing was "
                              "installed."),
                           true);
            return;
        }
        // The helper opens FaifoCode; Windows must not open it a second time.
        host_.reopenAfterUpdate(false);
        host_.suspendEngineStart(true);
        // The windows stay locked and the engine held: only the user can end this safely.
        const store::Unanswered unanswered{
            store::windowPatience, [this] {
                overdueText_ = tr("Windows has not answered about the update. You can close "
                                  "FaifoCode; it opens again within a few minutes.");
                emit stateChanged();
            }};
        updates_->install(host_.window(), unanswered, [this](const store::Result result) {
            overdueText_.clear();
            if (result == store::Result::Done) {
                host_.finishEngine([this] { host_.quit(); });
                return;
            }
            if (result == store::Result::Cancelled) {
                noticeText_ = tr("The update was cancelled, so nothing was installed. Choose "
                                 "Restart now when you are ready.");
                abandonInstall({}, false);
                return;
            }
            abandonInstall(tr("The update was not installed. Close FaifoCode, then install it "
                              "from the Microsoft Store."),
                           true);
        });
    });
}

void StoreAppUpdater::abandonInstall(const QString& message, const bool offerStore) {
    relauncher_->cancel();
    host_.releaseEngine();
    host_.suspendEngineStart(false);
    host_.reopenAfterUpdate(true);
    installing_ = false;
    host_.setInstalling(false);
    offersStorePage_ = offerStore;
    finishStep(message);
}

void StoreAppUpdater::openStore() {
    if (host_.openStore)
        host_.openStore();
}

bool StoreAppUpdater::automaticallyChecksForUpdates() const {
    return preferences_->automaticChecks();
}

void StoreAppUpdater::setAutomaticallyChecksForUpdates(const bool enabled) {
    preferences_->setAutomaticChecks(enabled);
    emit stateChanged();
}

bool StoreAppUpdater::automaticallyDownloadsUpdates() const {
    return preferences_->automaticDownloads();
}

void StoreAppUpdater::setAutomaticallyDownloadsUpdates(const bool enabled) {
    preferences_->setAutomaticDownloads(enabled);
    emit stateChanged();
}

QDateTime StoreAppUpdater::lastUpdateCheck() const { return preferences_->lastCheck(); }

} // namespace faifocode
