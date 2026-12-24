#include "app/SettingsUpdatesPage.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoToggle.h"
#include "FaifoUpdateCard.h"

#include "update/AppUpdater.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QLabel>
#include <QLocale>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace faifocode {
namespace {

QLabel* textLabel(const QString& text, const QString& objectName, QWidget* parent) {
    auto* value = new QLabel(text, parent);
    value->setObjectName(objectName);
    value->setWordWrap(true);
    return value;
}

} // namespace

SettingsUpdatesPage::SettingsUpdatesPage(AppUpdater& updater, QWidget* parent)
    : QWidget(parent), updater_(updater) {
    setObjectName(QStringLiteral("settingsWorkspaceUpdates"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 8, 24);
    layout->setSpacing(0);
    layout->addWidget(
        textLabel(tr("Updates"), QStringLiteral("settingsWorkspaceSectionTitle"), this));
    layout->addSpacing(14);
    intro_ = textLabel({}, QStringLiteral("updatesStatus"), this);
    layout->addWidget(intro_);
    layout->addSpacing(14);

    card_ = new faifo::UpdateCard({}, this);
    card_->setObjectName(QStringLiteral("updatesCard"));
    badge_ = new faifo::Badge({}, faifo::BadgeTone::Neutral);
    card_->addBadge(badge_);
    restart_ = new faifo::Button(tr("Restart now"), faifo::ButtonVariant::Primary);
    restart_->setObjectName(QStringLiteral("updatesRestart"));
    card_->addAction(restart_);
    later_ = new faifo::Button(tr("Later"), faifo::ButtonVariant::Ghost);
    later_->setObjectName(QStringLiteral("updatesLater"));
    card_->addAction(later_);
    store_ = new faifo::Button(tr("Open Microsoft Store updates"), faifo::ButtonVariant::Secondary);
    store_->setObjectName(QStringLiteral("updatesOpenStore"));
    card_->addAction(store_);
    // No release notes here: Sparkle's window shows them.
    layout->addWidget(card_);
    layout->addSpacing(14);

    automaticChecks_ = new faifo::Checkbox(tr("Check for updates automatically"), this);
    automaticChecks_->setObjectName(QStringLiteral("updatesAutomaticChecks"));
    layout->addWidget(automaticChecks_);
    layout->addSpacing(8);
    automaticDownloads_ = new faifo::Checkbox(tr("Download updates automatically"), this);
    automaticDownloads_->setObjectName(QStringLiteral("updatesAutomaticDownloads"));
    layout->addWidget(automaticDownloads_);
    layout->addSpacing(14);
    auto* check = new faifo::Button(tr("Check for updates"), faifo::ButtonVariant::Secondary, this);
    check->setIcon(faifo::Icons::icon(u"refresh"));
    check->setObjectName(QStringLiteral("updatesCheckNow"));
    check_ = check;
    layout->addWidget(check_, 0, Qt::AlignLeft);
    layout->addStretch(1);

    // Sparkle's prompt for a downloaded update installs it and relaunches; turns keep running
    // in the daemon, which the new Desktop replaces once it is idle (ADR 0003).
    connect(restart_, &QAbstractButton::clicked, this, [this] { updater_.restartToUpdate(); });
    connect(store_, &QAbstractButton::clicked, this, [this] { updater_.openStore(); });
    connect(later_, &QAbstractButton::clicked, this, [this] {
        laterVersion_ = updater_.pendingVersion();
        refresh();
    });
    connect(check_, &QAbstractButton::clicked, this, [this] { updater_.checkForUpdates(); });
    // Where nothing in FaifoCode updates it there is nothing to choose: a Store package that
    // cannot ask the Store offers the Store's updates page, and the ZIP has nothing to press.
    const auto source =
        updater_.installsInApp() ? AppUpdater::ExternalUpdates::None : updater_.externalUpdates();
    if (source != AppUpdater::ExternalUpdates::None) {
        automaticChecks_->hide();
        automaticDownloads_->hide();
    }
    if (source == AppUpdater::ExternalUpdates::MicrosoftStore) {
        check->setText(tr("Open Microsoft Store updates"));
        check->setIcon(faifo::Icons::icon(u"arrow-up-right"));
    }
    check->setVisible(source != AppUpdater::ExternalUpdates::PortableArchive);
    // Downloading in the background needs the scheduled checks: turning checks off turns
    // downloads off, and turning downloads on turns checks on.
    connect(automaticChecks_, &QAbstractButton::toggled, this, [this](const bool enabled) {
        if (!enabled)
            updater_.setAutomaticallyDownloadsUpdates(false);
        updater_.setAutomaticallyChecksForUpdates(enabled);
        refresh();
    });
    connect(automaticDownloads_, &QAbstractButton::toggled, this, [this](const bool enabled) {
        if (enabled)
            updater_.setAutomaticallyChecksForUpdates(true);
        updater_.setAutomaticallyDownloadsUpdates(enabled);
        refresh();
    });
    connect(&updater_, &AppUpdater::stateChanged, this, &SettingsUpdatesPage::refresh);
    connect(&updater_, &AppUpdater::pendingVersionChanged, this, &SettingsUpdatesPage::refresh);
    refresh();
}

void SettingsUpdatesPage::refresh() {
    const bool configured = updater_.isConfigured();
    const bool checks = configured && updater_.automaticallyChecksForUpdates();
    const bool inApp = updater_.installsInApp();
    const auto source = inApp ? AppUpdater::ExternalUpdates::None : updater_.externalUpdates();
    const bool fromStore = source == AppUpdater::ExternalUpdates::MicrosoftStore;
    if (inApp)
        intro_->setText((checks ? tr("You have FaifoCode %1 from the Microsoft Store. FaifoCode "
                                     "checks for updates every day and installs them when you "
                                     "choose Restart now.")
                                : tr("You have FaifoCode %1 from the Microsoft Store. FaifoCode "
                                     "checks for updates when you ask and installs them when you "
                                     "choose Restart now."))
                            .arg(QCoreApplication::applicationVersion()));
    else if (fromStore)
        intro_->setText(tr("You have FaifoCode %1 from the Microsoft Store. The Store downloads "
                           "and installs new versions; FaifoCode does not update itself.")
                            .arg(QCoreApplication::applicationVersion()));
    else if (source == AppUpdater::ExternalUpdates::PortableArchive)
        intro_->setText(tr("You have FaifoCode %1, which was not installed from the Microsoft "
                           "Store and does not update itself. Update it manually: quit FaifoCode, "
                           "then replace its folder with a newer version.")
                            .arg(QCoreApplication::applicationVersion()));
    else if (!configured)
        intro_->setText(tr("Updates are not configured for this build. Install new versions "
                           "manually; FaifoCode does not contact an update server."));
    else if (checks)
        intro_->setText(tr("FaifoCode checks for updates every day and installs them when you "
                           "restart."));
    else
        intro_->setText(tr("FaifoCode checks for updates when you ask and installs them when you "
                           "restart."));

    const QString pending = updater_.pendingVersion();
    const bool downloaded = !pending.isEmpty() && updater_.pendingVersionDownloaded();
    const bool postponed = laterVersion_ == pending;
    card_->setVisible(configured);
    card_->setReady(downloaded);
    if (downloaded) {
        card_->setTitle(tr("FaifoCode %1").arg(pending));
        badge_->setText(tr("Ready"));
        badge_->setTone(faifo::BadgeTone::Success);
        // Sparkle installs a postponed update at the next launch; the Store updater does not
        // remember it, so it promises nothing and keeps the button.
        card_->setDetail(!postponed ? tr("Downloaded and verified. Restart to finish installing; "
                                         "running turns finish first.")
                         : inApp    ? tr("Downloaded and verified. Not installing now; choose "
                                         "Restart now when you are ready.")
                                    : tr("Downloaded and verified. It installs the next time "
                                         "FaifoCode restarts."));
    } else if (!pending.isEmpty()) {
        card_->setTitle(tr("FaifoCode %1").arg(pending));
        badge_->setText(tr("Available"));
        badge_->setTone(faifo::BadgeTone::Accent);
        card_->setDetail(inApp ? tr("Check for updates to download it.")
                               : tr("Check for updates to review and install it."));
    } else {
        card_->setTitle(tr("FaifoCode %1").arg(QCoreApplication::applicationVersion()));
        const QDateTime checked = updater_.lastUpdateCheck();
        badge_->setText(checked.isValid() ? tr("Up to date") : tr("Installed"));
        badge_->setTone(faifo::BadgeTone::Neutral);
        card_->setDetail(checked.isValid()
                             ? tr("Checked %1.")
                                   .arg(QLocale(QLocale::English)
                                            .toString(checked.toLocalTime(), QLocale::ShortFormat))
                             : tr("FaifoCode has not checked for updates yet."));
    }
    // An install in progress, one that waits and one that failed say so over the above.
    const QString waiting = updater_.waitingReason();
    const QString failure = updater_.errorText();
    const QString notice = updater_.noticeText();
    const QString overdue = updater_.overdueText();
    if (updater_.installing()) {
        badge_->setText(tr("Installing"));
        badge_->setTone(overdue.isEmpty() ? faifo::BadgeTone::Accent : faifo::BadgeTone::Warning);
        card_->setDetail(overdue.isEmpty()
                             ? tr("Installing the update. FaifoCode reopens when it is done.")
                             : overdue);
    } else if (!failure.isEmpty()) {
        badge_->setText(tr("Failed"));
        badge_->setTone(faifo::BadgeTone::Danger);
        card_->setDetail(failure);
    } else if (!waiting.isEmpty()) {
        badge_->setText(tr("Waiting"));
        badge_->setTone(faifo::BadgeTone::Warning);
        card_->setDetail(tr("Not installed yet. %1").arg(waiting));
    } else if (!notice.isEmpty()) {
        badge_->setText(tr("Cancelled"));
        badge_->setTone(faifo::BadgeTone::Warning);
        card_->setDetail(notice);
    }
    // UpdateCard shows its action row once it has an action; hide the row with its buttons.
    const bool restartOffered = downloaded && (inApp || !postponed) && !updater_.installing();
    const bool storeOffered = updater_.offersStorePage();
    restart_->setVisible(restartOffered);
    later_->setVisible(restartOffered && !postponed);
    store_->setVisible(storeOffered);
    restart_->parentWidget()->setVisible(restartOffered || storeOffered);
    restart_->setEnabled(updater_.canCheckForUpdates());

    check_->setEnabled(fromStore || (configured && updater_.canCheckForUpdates()));
    {
        const QSignalBlocker block(automaticDownloads_);
        const QSignalBlocker blockChecks(automaticChecks_);
        automaticChecks_->setChecked(checks);
        automaticDownloads_->setChecked(checks && updater_.automaticallyDownloadsUpdates());
    }
    automaticChecks_->setEnabled(configured);
    automaticDownloads_->setEnabled(configured);
}

} // namespace faifocode
