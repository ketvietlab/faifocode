#pragma once

#include <QString>

namespace faifocode::daemon::downloads {

// Why a download, install or start check did not succeed. The codes are part of the daemon
// protocol (docs/decisions/2026-12-25-agent-tool-downloads.md).
enum class Failure {
    None,
    NotEnabled, // downloads of this agent are off here
    NoConsent,  // nobody agreed to the first download on this machine
    Node,       // Claude's sidecar needs Node 22 or later
    Held,       // FaifoEngine is held for an update
    Network,
    Gone,      // the server no longer has the listed file
    Mismatch,  // size, digest or signature differ from the list
    DiskSpace, // not enough free space
    Archive,   // the archive cannot be unpacked safely
    Version,   // the program reports another version
    Blocked,   // present and unchanged, but the system does not let it run
    NoExec,    // the folder is mounted noexec
    Disappeared,
    Unsupported, // nothing to roll back to
    Io,
};

[[nodiscard]] QString failureCode(Failure failure);
[[nodiscard]] Failure failureFromCode(const QString& code);

struct Outcome final {
    Failure failure{Failure::None};
    QString message;
    [[nodiscard]] bool ok() const { return failure == Failure::None; }
};

} // namespace faifocode::daemon::downloads
