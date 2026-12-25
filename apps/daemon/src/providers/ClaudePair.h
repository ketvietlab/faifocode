#pragma once

#include "providers/downloads/ToolManager.h"

#include <QPointer>
#include <QProcessEnvironment>

#include <functional>
#include <memory>

namespace faifocode::daemon {

// Which Claude Agent SDK and Claude Code pair the sidecar runs with: a downloaded one where
// downloads are enabled and a usable copy exists, else the pair inside the package while it
// still carries one (docs/decisions/2026-12-25-agent-tool-downloads.md).
class ClaudePair final {
  public:
    void setDownloads(downloads::ToolManager* manager) { manager_ = manager; }
    // Downloads are on for Claude on this machine.
    [[nodiscard]] bool enabled() const;
    [[nodiscard]] downloads::ToolStatus status() const;

    // Before the sidecar starts. `bundled` says the package has its own pair to fall back on;
    // without one this waits for a download. `done` gets an error only when nothing can run.
    void prepare(bool bundled, std::function<void(const QString& error)> done);
    // Before a turn on a running sidecar: its files are still those of the list.
    void checkBeforeTurn(std::function<void(const QString& error)> done);
    // The sidecar should restart once idle: another copy is the one to run now.
    [[nodiscard]] bool stale() const;
    // The directory of the downloaded pair in use, empty when the bundled one is.
    [[nodiscard]] QString directory() const { return use_.directory; }
    // The downloaded copy a sidecar started now would use, empty for the bundled pair.
    [[nodiscard]] QString selectedDirectory() const {
        return manager_ ? manager_->selectedDirectory(QStringLiteral("claude")) : QString();
    }
    // What the sidecar is started with.
    [[nodiscard]] QProcessEnvironment environment(QProcessEnvironment base) const;
    // Gives up the lease once nothing runs from the copy.
    // Also drops a prepare() still waiting: its `done` is never called.
    void release() {
        ++*request_;
        use_ = {};
    }

  private:
    QPointer<downloads::ToolManager> manager_;
    downloads::CopyUse use_;
    // Counts the requests; shared so that a late answer can tell the pair is gone.
    std::shared_ptr<quint64> request_{std::make_shared<quint64>(0)};
};

} // namespace faifocode::daemon
