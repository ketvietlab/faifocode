#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>

namespace faifocode {

// ADR 0019: the Desktop's in-app updater. One instance serves the whole process, because the
// application bundle (not a window) is what gets replaced. The Sparkle implementation shows
// Sparkle's own release-notes, progress and install windows; this interface exposes only what
// Settings → Updates, the menu and the sidebar reminder need.
//
// On Windows FaifoCode never updates itself: the Microsoft Store downloads and installs the MSIX
// package, at a time StoreAppUpdater picks, and the ZIP is replaced by hand (ADR 2026-12-08).
// externalUpdates() says which one Settings has to explain.
//
// Updating relaunches only the Desktop. Agent turns run in the per-user daemon, which keeps
// serving them; the new Desktop replaces that daemon once it is idle (ADR 0003).
class AppUpdater : public QObject {
    Q_OBJECT

  public:
    // Who installs new versions of a FaifoCode that has no in-app updater.
    enum class ExternalUpdates {
        None,           // nobody in particular: a build without a feed (developer, QA, Linux)
        MicrosoftStore, // the MSIX package: the Store installs them
        PortableArchive // the Windows ZIP: the user replaces the folder
    };

    // The process-wide updater, created on first use. A build without a configured feed (or a
    // platform without Sparkle) gets an updater whose isConfigured() is false.
    static AppUpdater& instance();
    // Called during QA startup, before the first use of the process-wide updater.
    static void enableQaSettingsIsolation();
    // An updater that leaves updates to `source`. It never contacts a server itself; for the
    // Microsoft Store, checkForUpdates() opens the Store's updates page.
    static AppUpdater* createExternal(ExternalUpdates source, QObject* parent);
    // Replaces the process-wide updater; the caller keeps ownership. Tests only.
    static void setInstanceForTesting(AppUpdater* updater);

    explicit AppUpdater(QObject* parent = nullptr);

    // Starts scheduled checks. Called once the first window is visible.
    virtual void start() {}
    [[nodiscard]] virtual bool isConfigured() const = 0;
    [[nodiscard]] virtual ExternalUpdates externalUpdates() const { return ExternalUpdates::None; }
    // False while a check, download or install session is already in progress.
    [[nodiscard]] virtual bool canCheckForUpdates() const = 0;
    // A user-initiated check: shows progress and the result, including "up to date".
    virtual void checkForUpdates() = 0;
    [[nodiscard]] virtual bool automaticallyChecksForUpdates() const = 0;
    virtual void setAutomaticallyChecksForUpdates(bool enabled) = 0;
    [[nodiscard]] virtual bool automaticallyDownloadsUpdates() const = 0;
    virtual void setAutomaticallyDownloadsUpdates(bool enabled) = 0;
    // Invalid until the first completed check.
    [[nodiscard]] virtual QDateTime lastUpdateCheck() const = 0;

    // An updater with no window of its own (the Microsoft Store's, ADR 2026-12-08): Settings →
    // Updates shows its progress and these states.
    [[nodiscard]] virtual bool installsInApp() const { return false; }
    // "Restart now": installs the downloaded version. Sparkle asks in its own window.
    virtual void restartToUpdate() { checkForUpdates(); }
    [[nodiscard]] virtual bool installing() const { return false; }
    // While installing: Windows has neither finished nor failed in time; empty otherwise.
    [[nodiscard]] virtual QString overdueText() const { return {}; }
    // Why a requested install waits; empty otherwise.
    [[nodiscard]] virtual QString waitingReason() const { return {}; }
    // The last failure the user should see, and whether the Store's page helps with it.
    [[nodiscard]] virtual QString errorText() const { return {}; }
    [[nodiscard]] virtual bool offersStorePage() const { return false; }
    // What happened to an install that did not fail, such as one the user declined.
    [[nodiscard]] virtual QString noticeText() const { return {}; }
    virtual void openStore() {}

    // A version a scheduled check found while FaifoCode was not in focus. The sidebar shows a
    // reminder until the user opens it with checkForUpdates() or the session ends.
    [[nodiscard]] QString pendingVersion() const { return pendingVersion_; }
    // The pending version is downloaded, so restarting installs it.
    [[nodiscard]] bool pendingVersionDownloaded() const { return pendingDownloaded_; }

  signals:
    void stateChanged();
    void pendingVersionChanged(const QString& version);

  protected:
    void setPendingVersion(const QString& version, bool downloaded = false);

  private:
    QString pendingVersion_;
    bool pendingDownloaded_{false};
};

} // namespace faifocode
