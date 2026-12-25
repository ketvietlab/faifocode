#pragma once

#include "providers/downloads/ToolFailure.h"
#include "providers/downloads/ToolList.h"
#include "providers/downloads/ToolStore.h"

#include <QJsonObject>
#include <QObject>

#include <atomic>
#include <functional>
#include <memory>

class QTimer;

namespace faifocode::daemon::downloads {

// A verified copy to start an agent from. While it lives the copy is not removed.
struct CopyUse final {
    Outcome outcome;
    QString directory;  // absolute
    QString executable; // absolute
    QString version;
    QString packageVersion;
    std::shared_ptr<void> lease;
};

struct ToolStatus final {
    QString agent;
    // not_enabled, not_installed, downloading, installing, waiting_for_network,
    // waiting_for_update, failed, ready
    QString state;
    bool enabled{false};
    bool consented{false};
    QString version;   // the copy turns run on, empty when there is none
    QString directory; // that copy's folder in the store; not sent to clients
    QString listedVersion;
    QString previousVersion; // offered by rollback, empty when none is supported
    // A newer listed version is downloading behind the copy in use.
    bool updating{false};
    qint64 receivedBytes{0};
    qint64 totalBytes{0};
    QString failure; // failureCode, empty when nothing failed
    QString message;
    QString host; // where the files come from
    QString vendor;
    QString termsUrl;
    [[nodiscard]] QJsonObject toJson() const;
    // Differs when the state or the copy to run differs, not while a download only progresses.
    [[nodiscard]] QString mark() const { return state + u'|' + directory; }
};

// Installs, switches and hands out the downloaded agent tools
// (docs/decisions/2026-12-25-agent-tool-downloads.md). Lives on the engine's main thread; files
// are checked and unpacked on worker threads.
class ToolManager final : public QObject {
    Q_OBJECT

  public:
    struct Options final {
        QString root;
        ToolList list;
        Host host{Host::current()};
        // FAIFOCODE_AGENT_DOWNLOADS, read only when developmentBuild.
        QString enableOverride;
        bool developmentBuild{false};
        // What an agent needs on this machine before a download is offered; empty: nothing.
        std::function<QString(const QString& agent)> missingRequirement;
        // True while Windows replaces the package: nothing is downloaded, run or switched.
        std::function<bool()> held;
        std::function<qint64(const QString& path)> freeSpace;
        std::function<bool(const QString& path)> noExec;
        qint64 spaceMargin{200LL * 1024 * 1024};
        int turnWaitMs{10 * 60 * 1000};
        int networkRetryMs{5 * 60 * 1000};
        int pollMs{1000};
        int transferTimeoutMs{60 * 1000};
    };
    using Acquired = std::function<void(const CopyUse&)>;

    explicit ToolManager(Options options, QObject* parent = nullptr);
    ~ToolManager() override;

    [[nodiscard]] QStringList agents() const;
    [[nodiscard]] bool enabled(const QString& agent) const;
    [[nodiscard]] ToolStatus status(const QString& agent) const;
    [[nodiscard]] qint64 bytesUsed() const { return store_.bytesUsed(); }
    [[nodiscard]] ToolStore& store() { return store_; }

    // Downloads what a newer list names for agents this machine already agreed to.
    void start();
    // The explicit first download (consent) and every retry asked for.
    Outcome install(const QString& agent);
    Outcome rollback(const QString& agent);
    Outcome remove(const QString& agent, bool previousOnly);
    // For a turn: a verified copy. Waits for a download of a consented agent, never starts a
    // first one. `done` runs later, on this thread.
    // `wait` false answers at once when there is no verified copy (the package still has one to
    // fall back on); a download needed for it starts all the same.
    void acquire(const QString& agent, Acquired done, bool wait = true);
    // The check before a turn on a copy already running. A copy that fails it is taken out of
    // use and installed again.
    void check(const QString& agent, const CopyUse& use, std::function<void(const Outcome&)> done);
    // The directory turns should run from now, empty when there is no usable copy. Not verified.
    [[nodiscard]] QString selectedDirectory(const QString& agent) const;

  signals:
    // Status of `agent` changed, progress included.
    void changed(const QString& agent);

  private:
    struct Job;
    struct Waiter;
    struct Selected final {
        Copy copy;
        Layout layout; // empty parts: no usable copy
    };

    [[nodiscard]] Layout target(const QString& agent) const;
    [[nodiscard]] Layout layoutFor(const QString& agent, const Copy& copy) const;
    [[nodiscard]] Selected select(const QString& agent, const AgentState& state) const;
    [[nodiscard]] bool wanted(const QString& agent, const AgentState& state) const;
    void begin(const QString& agent);
    void advance(const QString& agent);
    void fetchPart(const QString& agent);
    void installFetched(const QString& agent);
    void commit(const QString& agent);
    void end(const QString& agent, const Outcome& outcome);
    void checkHold();
    void takeOutOfUse(const QString& agent, const Copy& copy);
    void verifyAsync(const QString& directory, const Layout& layout,
                     std::function<void(const Outcome&)> done);
    void serveWaiter(const std::shared_ptr<Waiter>& waiter);
    void resolveWaiters(const QString& agent, const Outcome& outcome);

    Options options_;
    ToolStore store_;
    QHash<QString, std::shared_ptr<Job>> jobs_;
    QList<std::shared_ptr<Waiter>> waiters_;
    QHash<QString, Outcome> failures_;
    QHash<QString, QTimer*> retries_;
    QTimer* holdTimer_{nullptr};
    std::shared_ptr<std::atomic_bool> closing_;
};

} // namespace faifocode::daemon::downloads
