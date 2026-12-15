#pragma once
// `faifoctl probe http|ws ...`: the entry the command line calls.
#include <QStringList>

class QCoreApplication;

namespace faifocode::probe {

constexpr int kExitOk = 0;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
// A WebSocket probe that was skipped because there is no token; nothing was measured.
constexpr int kExitSkipped = 3;

// Runs the probe described by `arguments` (the words after `probe`) on the event loop of `app`.
int runProbeCommand(QCoreApplication& app, const QStringList& arguments);

} // namespace faifocode::probe
