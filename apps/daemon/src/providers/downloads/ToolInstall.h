#pragma once

#include "providers/downloads/ToolFailure.h"
#include "providers/downloads/ToolStore.h"

#include <QProcessEnvironment>
#include <QStringList>

#include <atomic>
#include <functional>

namespace faifocode::daemon::downloads {

struct InstallRequest final {
    Layout layout;
    // The downloaded file of each part, in the order of layout.parts.
    QStringList archives;
    QString workDirectory; // empty; unpacked into, then moved into place
    QString destination;   // the copy's final directory
    QProcessEnvironment environment;
    // Whether `path` is on a filesystem mounted noexec; empty: ask the system.
    std::function<bool(const QString& path)> noExec;
};

// ADR install steps 5 to 10 without the switch: check, unpack, check again, run --version, record
// and move into place. A file that differs from the list is deleted and nothing of it runs.
// Blocking; call it off the main thread.
[[nodiscard]] Outcome installCopy(const InstallRequest& request, const std::atomic_bool* cancelled);

// Runs `program --version` and requires `version` as the first word of its output.
[[nodiscard]] Outcome runVersion(const QString& program, const QString& version,
                                 const QProcessEnvironment& environment,
                                 const std::function<bool(const QString&)>& noExec = {});

} // namespace faifocode::daemon::downloads
