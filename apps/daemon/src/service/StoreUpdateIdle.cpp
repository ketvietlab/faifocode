#include "service/StoreUpdateIdle.h"

#include "ipc/LocalIpcServer.h"
#include "platform/ProcessTree.h"
#include "runtime/SessionHost.h"

#include <QCoreApplication>

#include <utility>

namespace faifocode::daemon {
namespace {

constexpr int stepIntervalMs = 60'000;
constexpr qint64 secondsBetweenChecks = 6 * 60 * 60;
constexpr qint64 quietSeconds = 5 * 60;

} // namespace

StoreUpdateEngine storeUpdateEngine(LocalIpcServer* ipc, SessionHost* host) {
    StoreUpdateEngine engine;
    engine.ownerPresent = [ipc] { return ipc->ownerConnectionCount() > 0; };
    engine.quiet = [ipc, host](const QDateTime& now) {
        if (!ipc->updateBlockers().isEmpty() || host->hasQueuedAgentMessages())
            return false;
        const qint64 remote = host->sinceRemoteRequestMs();
        if (remote >= 0 && remote < quietSeconds * 1000)
            return false;
        const auto next = host->nextScheduledRunAt();
        return !next || now.secsTo(*next) > quietSeconds;
    };
    engine.hold = [ipc] { return ipc->holdForUpdate(); };
    engine.release = [ipc] { ipc->releaseUpdateHold(); };
    engine.finish = [ipc] { ipc->finishUpdate(); };
    return engine;
}

std::unique_ptr<StoreUpdateIdle> createStoreUpdateIdle(LocalIpcServer* ipc, SessionHost* host,
                                                       const StoreUpdatesFactory& store) {
    // A QA run of the packaged engine must not replace the package it is testing.
    if (qEnvironmentVariableIsSet("FAIFOCODE_QA_SETTINGS_DIR"))
        return nullptr;
    auto updates = store();
    // The helper has to outlive this engine and whatever job it runs in.
    auto relauncher = store::createRelauncher([](const std::function<qintptr(quint32)>& launch) {
        QString error;
        const bool launched = launchOutsideDaemonProcessTree(launch, &error);
        if (!launched)
            qWarning("Store update helper: %s", qPrintable(error));
        return launched;
    });
    if (!updates || !relauncher)
        return nullptr;
    auto idle = std::make_unique<StoreUpdateIdle>(storeUpdateEngine(ipc, host), std::move(updates),
                                                  std::move(relauncher),
                                                  std::make_unique<store::UpdatePreferences>());
    idle->start();
    return idle;
}

StoreUpdateIdle::StoreUpdateIdle(StoreUpdateEngine engine,
                                 std::unique_ptr<store::StoreUpdates> updates,
                                 std::unique_ptr<store::Relauncher> relauncher,
                                 std::unique_ptr<store::UpdatePreferences> preferences,
                                 QObject* parent)
    : QObject(parent), engine_(std::move(engine)), updates_(std::move(updates)),
      relauncher_(std::move(relauncher)), preferences_(std::move(preferences)) {
    // An install that arrived after the engine had left is a success like any other.
    preferences_->forgetEngineAttemptOfOtherVersions(QCoreApplication::applicationVersion());
    timer_.setInterval(stepIntervalMs);
    connect(&timer_, &QTimer::timeout, this, [this] { step(QDateTime::currentDateTimeUtc()); });
}

void StoreUpdateIdle::step(const QDateTime& now) {
    if (busy_)
        return;
    // A window checks, downloads and installs on its own, where the user sees it.
    if (engine_.ownerPresent()) {
        quietSince_.reset();
        return;
    }
    if (!engine_.quiet(now))
        quietSince_.reset();
    else if (!quietSince_)
        quietSince_ = now;
    // Installing here asks nobody, so both choices have to be on.
    if (!preferences_->automaticChecks() || !preferences_->automaticDownloads())
        return;
    if (!checkedAt_ || checkedAt_->secsTo(now) >= secondsBetweenChecks) {
        check(now);
        return;
    }
    if (downloaded_ && quietSince_ && quietSince_->secsTo(now) >= quietSeconds &&
        !preferences_->engineAttemptedRecently(QCoreApplication::applicationVersion(), now))
        install(now);
}

void StoreUpdateIdle::check(const QDateTime& now) {
    checkedAt_ = now;
    busy_ = true;
    updates_->check([this](const store::CheckResult& result) {
        if (!result.answered || !result.available) {
            downloaded_ = downloaded_ && !result.answered;
            busy_ = false;
            return;
        }
        if (!updates_->canInstallSilently()) {
            busy_ = false;
            return;
        }
        updates_->download(0, [this](const store::Result downloaded) {
            downloaded_ = downloaded == store::Result::Done;
            busy_ = false;
        });
    });
}

void StoreUpdateIdle::install(const QDateTime& now) {
    if (!updates_->canInstallSilently() || !engine_.hold())
        return;
    // One attempt a day: an install that does not take would restart the engine for ever. It is
    // written before the install, so it also holds in the engine that comes after this one.
    preferences_->noteEngineAttempt(QCoreApplication::applicationVersion(), now);
    busy_ = true;
    relauncher_->start(store::RelaunchTarget::Engine, [this](const bool ready) {
        // A window that opened meanwhile must not be closed under the user.
        if (!ready || engine_.ownerPresent()) {
            abandon();
            return;
        }
        // With no window nobody would see an engine that stays held, and nobody knows whether
        // the Store is still installing: leave without taking work again.
        const auto unanswered = [this] {
            qWarning("Store update: Windows did not answer a cancelled install. FaifoEngine exits "
                     "still held and the relaunch helper starts it again.");
            leave();
        };
        updates_->install(0, {store::enginePatience, unanswered},
                          [this](const store::Result result) {
                              if (left_)
                                  return;
                              if (result == store::Result::Done)
                                  leave();
                              else
                                  abandon();
                          });
    });
}

void StoreUpdateIdle::leave() {
    left_ = true;
    engine_.finish();
}

void StoreUpdateIdle::abandon() {
    relauncher_->cancel();
    engine_.release();
    busy_ = false;
}

} // namespace faifocode::daemon
