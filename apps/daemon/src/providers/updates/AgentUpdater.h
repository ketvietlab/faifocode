#pragma once

#include <QObject>
#include <QProcessEnvironment>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

class QTimer;

namespace faifocode::daemon::agent_updates {

// Dev builds only (docs/decisions/2026-12-15-dev-build-agent-updates.md): keeps the provider
// CLIs and the Claude sidecar at their newest release.
//
// A pass checks each CLI in turn, then the sidecar. A CLI installed by npm is reinstalled at the
// newest version npm reports, one installed by Homebrew is upgraded, and one that updates itself
// (Cursor's `agent update`) is asked to. The sidecar is copied out of the bundle, which stays
// signed and unchanged, and the newer SDK is installed into the copy. Nothing is installed while
// a turn runs: the pass skips that step and the next pass comes sooner. A pass ends by removing
// the sidecar copies nobody needs any more, whether or not a turn runs.
class AgentUpdater final : public QObject {
    Q_OBJECT

  public:
    struct Command final {
        QString program;
        QStringList arguments;
        QString workingDirectory;
        QProcessEnvironment environment;
    };
    struct Result final {
        bool started{false};
        int exitCode{-1};
        QString output;
    };
    using Done = std::function<void(const Result&)>;
    using Runner = std::function<void(const Command&, Done)>;

    struct Cli final {
        QString provider;
        // The npm package, also matched in an npm global install's path.
        QString package;
        std::function<QString()> executable;
        // When set, the CLI updates itself with these arguments.
        QStringList selfUpdateArguments{};
        // Used instead of `executable` when finding the CLI takes running it; an empty path
        // skips the CLI.
        std::function<void(std::function<void(const QString&)>)> resolve{};
    };

    struct Options final {
        QList<Cli> clis;
        // The bundled sidecar's index.mjs, and where updated copies go; either empty skips it.
        std::function<QString()> bundledSidecar;
        QString sidecarRoot;
        // True while a turn runs.
        std::function<bool()> busy;
        // After an updated sidecar became current.
        std::function<void()> sidecarUpdated;
        // The sidecar the daemon runs now (its index.mjs), empty when none runs. Its copy is
        // never removed.
        std::function<QString()> runningSidecar;
        // Restarts the running sidecar onto the current copy when nothing in it would be cut
        // short; true when it did.
        std::function<bool()> restartSidecar;
        // `npm` and `brew` when they are not next to the CLI.
        std::function<QString(const QString&)> findTool;
        // Runs a command; the default starts a process, ended after commandTimeoutMs.
        Runner runner;
        int firstDelayMs{2 * 60 * 1000};
        int intervalMs{6 * 60 * 60 * 1000};
        int busyRetryMs{10 * 60 * 1000};
    };

    static constexpr int commandTimeoutMs = 10 * 60 * 1000;
    static constexpr auto sidecarPackage = "@anthropic-ai/claude-agent-sdk";

    explicit AgentUpdater(Options options, QObject* parent = nullptr);
    ~AgentUpdater() override;

    // Schedules the first pass.
    void start();
    // Starts a pass now unless one runs.
    void runPass();
    [[nodiscard]] bool passRunning() const noexcept { return running_; }

  signals:
    void passFinished();

  private:
    using Next = std::function<void()>;
    using Step = std::function<void(Next)>;

    void runNextStep();
    void finishPass();
    void updateCli(const Cli& cli, const Next& next);
    void updateExecutable(const Cli& cli, const QString& executable, const Next& next);
    void updateNpmCli(const Cli& cli, const QString& prefix, const Next& next);
    void updateSidecar(const Next& next);
    void installSidecar(const QString& npm, const QProcessEnvironment& environment,
                        const QString& bundledDirectory, const QString& source,
                        const QString& version, const Next& next);
    // Removes unneededSidecarCopies() on another thread, then calls `next`.
    void pruneSidecars(const Next& next);
    // Moves a sidecar still running from an older copy onto the current one, once no turn runs.
    void moveSidecarToCurrent(const QString& bundled);
    // False, and the pass marked deferred, while a turn runs.
    [[nodiscard]] bool mayInstall(const QString& what);
    [[nodiscard]] QString tool(const QString& name) const;
    void run(const Command& command, Done done);
    static void runProcess(const Command& command, const Done& done);

    Options options_;
    QTimer* timer_{nullptr};
    QList<Step> steps_;
    bool running_{false};
    bool deferred_{false};
    // Set when the updater goes, so that quitting waits for one copy's removal at most.
    std::shared_ptr<std::atomic_bool> stopPruning_{std::make_shared<std::atomic_bool>(false)};
};

} // namespace faifocode::daemon::agent_updates
