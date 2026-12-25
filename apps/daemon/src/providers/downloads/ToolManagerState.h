#pragma once

// Private to ToolManager*.cpp.
#include "providers/downloads/ToolFetch.h"
#include "providers/downloads/ToolManager.h"

#include <QLockFile>
#include <QTimer>

namespace faifocode::daemon::downloads {

struct ToolManager::Job final {
    Layout layout;
    std::unique_ptr<QLockFile> lock;
    std::unique_ptr<ToolFetch> fetch;
    QStringList archives;
    QString work;
    QString destination; // relative to the store
    QString phase{QStringLiteral("downloading")};
    qint64 received{0};
    qint64 done{0}; // bytes of the parts already fetched
    qint64 total{0};
    int reportedPercent{-1};
    bool working{false};  // a worker thread runs
    bool unpacked{false}; // the copy is in place; only the switch is left
    std::shared_ptr<std::atomic_bool> cancelled{std::make_shared<std::atomic_bool>(false)};
};

struct ToolManager::Waiter final {
    QString agent;
    Acquired done;
    bool wait{true};
    std::unique_ptr<QTimer> deadline;
    bool answered{false};
};

} // namespace faifocode::daemon::downloads
