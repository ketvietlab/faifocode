#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoEmptyState.h"
#include "FaifoIcons.h"
#include "FaifoTextField.h"
#include "FaifoToast.h"
#include "git/GitChangesPanel.h"
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>
namespace faifocode {
void GitChangesPanel::showEmpty(const QString& message) {
    empty_->setIconCode({});
    empty_->setTitle({});
    empty_->setMessage(message);
    pages_->setCurrentWidget(empty_);
}
void GitChangesPanel::showGitMissing() {
    // The app reads PATH when it starts, so a new Git is found only after a restart.
#if defined(Q_OS_WIN)
    const QString install = tr("Install Git for Windows from git-scm.com, then restart the app.");
#elif defined(Q_OS_MACOS)
    const QString install =
        tr("Install the Command Line Tools with xcode-select --install, then restart the app.");
#else
    const QString install = tr("Install Git with your package manager, then restart the app.");
#endif
    empty_->setIconCode(faifo::Icons::codeForLucide(u"git-branch"));
    empty_->setTitle(tr("Git not found"));
    empty_->setMessage(tr("Source Control needs Git, and none was found on this computer.") +
                       QLatin1Char(' ') + install);
    pages_->setCurrentWidget(empty_);
}
void GitChangesPanel::createCommitControls(QVBoxLayout* layout) {
    auto* controls = new QWidget(this);
    commitControls_ = controls;
    auto* column = new QVBoxLayout(controls);
    column->setContentsMargins(12, 0, 12, 12);
    commitMessage_ = new faifo::TextField(controls);
    commitMessage_->setObjectName(QStringLiteral("gitCommitMessage"));
    commitMessage_->setAccessibleName(tr("Commit message"));
    commitMessage_->setPlaceholderText(tr("Message for staged changes"));
    commitButton_ = new faifo::Button(tr("Commit Staged"), faifo::ButtonVariant::Primary, controls);
    commitButton_->setObjectName(QStringLiteral("gitCommitButton"));
    column->addWidget(commitMessage_);
    column->addWidget(commitButton_);
    mutationNotice_ =
        new faifo::Banner(faifo::BannerTone::Danger, tr("Git action failed"), {}, controls);
    mutationNotice_->hide();
    column->addWidget(mutationNotice_);
    outdatedNotice_ =
        new faifo::Banner(faifo::BannerTone::Warning, tr("Files may be out of date"),
                          tr("Git status could not be read. Refresh to try again."), controls);
    outdatedNotice_->setObjectName(QStringLiteral("gitStatusOutdated"));
    // The kit fixes a banner at the height its text needs at the preferred width, which cuts the
    // text off in a narrower panel.
    outdatedNotice_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    // A layout asks for a text's height at no less than its minimum width. A wide font takes that
    // past the narrowest panel, so the text would get the height of fewer lines than it has.
    controls->setMinimumWidth(1);
    outdatedNotice_->setMinimumWidth(1);
    for (auto* text : outdatedNotice_->findChildren<QLabel*>())
        text->setMinimumWidth(1);
    outdatedNotice_->hide();
    column->addWidget(outdatedNotice_);
    layout->addWidget(controls);
    connect(commitMessage_, &QLineEdit::textChanged, this, &GitChangesPanel::updateCommitEnabled);
    connect(commitButton_, &QAbstractButton::clicked, this,
            [this] { emit commitRequested(commitMessage_->text()); });
    connect(commitMessage_, &QLineEdit::returnPressed, commitButton_, &QAbstractButton::click);
    updateCommitEnabled();
}
void GitChangesPanel::updateCommitEnabled() {
    if (!commitMessage_)
        return;
    commitButton_->setEnabled(!mutationRunning_ && hasStagedChanges_ &&
                              !commitMessage_->text().trimmed().isEmpty());
    commitMessage_->setEnabled(!mutationRunning_);
}
void GitChangesPanel::setMutationRunning(bool running) {
    mutationRunning_ = running;
    if (running && mutationNotice_)
        mutationNotice_->hide();
    updateCommitEnabled();
}
void GitChangesPanel::mutationFinished(const QString& operation, bool ok, const QString& error) {
    mutationNotice_->setMessage(error);
    mutationNotice_->setVisible(!ok);
    if (ok && operation == QStringLiteral("commit")) {
        commitMessage_->clear();
        faifo::Toast::showMessage(this, tr("Staged changes committed"));
    }
}
void GitChangesPanel::setStatusOutdated(bool outdated) { outdatedNotice_->setVisible(outdated); }
} // namespace faifocode
