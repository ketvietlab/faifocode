// The PowerShell program of the relaunch helper (ADR 2026-12-08): a process outside the package
// that waits for this one to exit and for the new version to be in, then opens FaifoCode again.
// It waits as long as this process lives: an install may take that long (StoreDeadline.h).
// Whoever abandons an install ends the helper; a process that only stops waiting for one exits
// and leaves the helper to open the version that is there.
#pragma once

#include <QString>

#include <optional>

namespace faifocode::store {

struct RelaunchRequest final {
    // The process to wait for, told apart from a later one with the same id by when it started
    // (a FILETIME).
    quint32 processId{0};
    quint64 processStarted{0};
    // A Local\ event the helper sets once it watches that process.
    QString readyEvent;
    QString packageName;
    QString packageFamily;
    QString applicationId;
    QString engineAlias;
    // True: start FaifoEngine. False: open the application.
    bool engine{false};
    // Windows 11 24H2 and later register the new version only once no process of the package
    // runs; earlier Windows closes them and replaces the version itself.
    bool deferred{false};
    QString packageVersion;
    QString packagePath;
    int settleSeconds{180};
};

// Empty when a value is not what it claims to be: none of them may end its quoted string or the
// command line that carries the script.
[[nodiscard]] std::optional<QString> relaunchScript(const RelaunchRequest& request);

} // namespace faifocode::store
