// Starts the helper that opens FaifoCode again after an install (RelaunchScript.h).
#pragma once

#include <QtGlobal>

#include <functional>
#include <memory>

namespace faifocode::store {

enum class RelaunchTarget { Application, Engine };

class Relauncher {
  public:
    virtual ~Relauncher() = default;
    // `done(true)` once the helper watches this process. `done(false)` when it could not be
    // started or did not say so in time, and then nothing may be installed. Never blocks.
    virtual void start(RelaunchTarget target, std::function<void(bool ready)> done) = 0;
    // Ends a helper that is no longer wanted.
    virtual void cancel() = 0;
};

// Runs the launch with the process creation flags the caller's job needs; false when it failed.
// FaifoEngine passes launchOutsideDaemonProcessTree. `launch` returns a process handle that
// becomes the spawner's to close, or 0.
using ProcessSpawner =
    std::function<bool(const std::function<qintptr(quint32 creationFlags)>& launch)>;

// Null off Windows.
[[nodiscard]] std::unique_ptr<Relauncher> createRelauncher(ProcessSpawner spawner = {});

} // namespace faifocode::store
