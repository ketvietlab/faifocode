// The in-app updater of the Microsoft Store package (ADR 2026-12-08). The Store downloads and
// installs; this decides when. An install starts only while nothing runs in FaifoEngine, after
// the documents are dealt with and after the helper that reopens FaifoCode says it is watching.
#pragma once

#include "update/AppUpdater.h"

#include "Relauncher.h"
#include "StoreUpdates.h"
#include "UpdatePreferences.h"

#include <QTimer>

#include <functional>
#include <memory>

namespace faifocode {

// What the updater needs of the running application. Tests give their own.
struct StoreUpdateHost final {
    // daemon.stop_for_update: `done(true, {})` when nothing runs (and, without `probe`, the
    // engine now takes no new work), else the reason.
    std::function<void(bool probe, std::function<void(bool, const QString&)> done)> holdEngine;
    // daemon.finish_update: the engine quits.
    std::function<void(std::function<void()> done)> finishEngine;
    std::function<void()> releaseEngine;
    // While suspended no client of this application starts an engine.
    std::function<void(bool suspended)> suspendEngineStart;
    // Asks about unsaved documents and closes nothing; false when the user cancelled.
    std::function<bool()> saveDocuments;
    // Locks the windows against edits while the install runs.
    std::function<void(bool installing)> setInstalling;
    // The native window Windows may show its own dialog over.
    std::function<quintptr()> window;
    std::function<int()> otherInstances;
    std::function<void(bool reopen)> reopenAfterUpdate;
    std::function<void()> openStore;
    // Ends the application without asking about documents again.
    std::function<void()> quit;
};

class StoreAppUpdater final : public AppUpdater {
    Q_OBJECT

  public:
    StoreAppUpdater(std::unique_ptr<store::StoreUpdates> updates,
                    std::unique_ptr<store::Relauncher> relauncher,
                    std::unique_ptr<store::UpdatePreferences> preferences,
                    QObject* parent = nullptr);

    void setHost(StoreUpdateHost host) { host_ = std::move(host); }
    // How long a blocked install waits before asking again; tests shorten it.
    void setRetryInterval(int milliseconds) { retry_.setInterval(milliseconds); }

    void start() override;
    [[nodiscard]] bool isConfigured() const override { return true; }
    [[nodiscard]] ExternalUpdates externalUpdates() const override {
        return ExternalUpdates::MicrosoftStore;
    }
    [[nodiscard]] bool installsInApp() const override { return true; }
    [[nodiscard]] bool canCheckForUpdates() const override { return !busy_; }
    void checkForUpdates() override;
    void restartToUpdate() override;
    [[nodiscard]] bool installing() const override { return installing_; }
    [[nodiscard]] QString overdueText() const override { return overdueText_; }
    [[nodiscard]] QString waitingReason() const override { return waitingReason_; }
    [[nodiscard]] QString errorText() const override { return errorText_; }
    [[nodiscard]] bool offersStorePage() const override { return offersStorePage_; }
    [[nodiscard]] QString noticeText() const override { return noticeText_; }
    void openStore() override;
    [[nodiscard]] bool automaticallyChecksForUpdates() const override;
    void setAutomaticallyChecksForUpdates(bool enabled) override;
    [[nodiscard]] bool automaticallyDownloadsUpdates() const override;
    void setAutomaticallyDownloadsUpdates(bool enabled) override;
    [[nodiscard]] QDateTime lastUpdateCheck() const override;

  private:
    void check(bool asked);
    void download(quintptr window);
    void checkWhenDue();
    void waitFor(const QString& reason);
    void askAgain();
    void holdAndInstall();
    void install();
    void abandonInstall(const QString& message, bool offerStore);
    void finishStep(const QString& error = {});

    std::unique_ptr<store::StoreUpdates> updates_;
    std::unique_ptr<store::Relauncher> relauncher_;
    std::unique_ptr<store::UpdatePreferences> preferences_;
    StoreUpdateHost host_;
    QTimer daily_;
    QTimer retry_;
    QString downloadedVersion_;
    QString waitingReason_;
    QString overdueText_;
    QString errorText_;
    QString noticeText_;
    bool offersStorePage_{false};
    bool busy_{false};
    bool installing_{false};
};

} // namespace faifocode
