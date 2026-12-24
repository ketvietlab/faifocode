// The Store update of an engine nobody has a window on (ADR 2026-12-08). With the engine running,
// Windows cannot replace the package, so once a new version is downloaded and nothing runs or is
// about to, the engine holds new work, installs, and is started again by a helper.
#pragma once

#include "Relauncher.h"
#include "StoreUpdates.h"
#include "UpdatePreferences.h"

#include <QDateTime>
#include <QObject>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace faifocode::daemon {

class LocalIpcServer;
class SessionHost;

// What this needs of the engine. Tests give their own.
struct StoreUpdateEngine final {
    // A window or another client of this computer's owner is connected.
    std::function<bool()> ownerPresent;
    // Nothing runs, waits or is due soon, and no phone or paired device asked for anything
    // lately.
    std::function<bool(const QDateTime& now)> quiet;
    std::function<bool()> hold;
    std::function<void()> release;
    std::function<void()> finish;
};

[[nodiscard]] StoreUpdateEngine storeUpdateEngine(LocalIpcServer* ipc, SessionHost* host);

class StoreUpdateIdle final : public QObject {
  public:
    StoreUpdateIdle(StoreUpdateEngine engine, std::unique_ptr<store::StoreUpdates> updates,
                    std::unique_ptr<store::Relauncher> relauncher,
                    std::unique_ptr<store::UpdatePreferences> preferences,
                    QObject* parent = nullptr);

    void start() { timer_.start(); }
    // One look at the engine and the Store, made every minute after start().
    void step(const QDateTime& now);

  private:
    void check(const QDateTime& now);
    void install(const QDateTime& now);
    void abandon();

    StoreUpdateEngine engine_;
    std::unique_ptr<store::StoreUpdates> updates_;
    std::unique_ptr<store::Relauncher> relauncher_;
    std::unique_ptr<store::UpdatePreferences> preferences_;
    QTimer timer_;
    std::optional<QDateTime> quietSince_;
    std::optional<QDateTime> checkedAt_;
    bool downloaded_{false};
    bool busy_{false};
};

// Started, and null outside the Store package.
[[nodiscard]] std::unique_ptr<StoreUpdateIdle> createStoreUpdateIdle(LocalIpcServer* ipc,
                                                                     SessionHost* host);

} // namespace faifocode::daemon
