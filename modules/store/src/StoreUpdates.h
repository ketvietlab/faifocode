// The Microsoft Store's updates of the package this program runs from (ADR 2026-12-08). The Store
// downloads, signs and installs; FaifoCode asks whether there is a new version and picks when it
// is installed. Every call answers later, on the thread that made it, and never blocks.
#pragma once

#include <QString>

#include <functional>
#include <memory>

namespace faifocode::store {

struct CheckResult final {
    // False: the Store could not be asked or did not answer in time.
    bool answered{false};
    bool available{false};
    // The new product version, empty when the Store does not name a newer one than this.
    QString version;
};

enum class Result { Done, Cancelled, Failed };

class StoreUpdates {
  public:
    virtual ~StoreUpdates() = default;
    // Windows may download and install without asking the user now (not on a metered network,
    // and with the Store's automatic updates on).
    [[nodiscard]] virtual bool canInstallSilently() const = 0;
    virtual void check(std::function<void(const CheckResult&)> done) = 0;
    // `window` is a native window Windows may ask the user with; 0 never asks. Both act on what
    // the last check found.
    virtual void download(quintptr window, std::function<void(Result)> done) = 0;
    virtual void install(quintptr window, std::function<void(Result)> done) = 0;
};

// Whether this program's files belong to the Store package it runs in. False for the ZIP, for
// developer builds and off Windows.
[[nodiscard]] bool runsFromStorePackage();
// Null unless runsFromStorePackage().
[[nodiscard]] std::unique_ptr<StoreUpdates> createStoreUpdates();
// The product version of a package version "major+1.minor.patch.0" (MsixVersion.cmake), when it
// is newer than `current`; empty otherwise.
[[nodiscard]] QString newerProductVersion(int major, int minor, int patch, const QString& current);

// Lets Windows open the application again when an install closes it, before Windows 11 24H2,
// and never after a crash, a hang or a restart of the computer. Off Windows it does nothing.
void setReopenAfterUpdate(bool enabled);
// Other processes running this same program. 0 off Windows.
[[nodiscard]] int otherProcessesOfThisProgram();
// Opens the Microsoft Store's page of downloads and updates.
void openStoreUpdatesPage();

} // namespace faifocode::store
