// The Terminal page of Settings.
#include "app/SettingsDialog.h"
#include "app/SettingsWorkspace.h"
#include "terminal/PasteSettingsForm.h"
#include "terminal/notice/CommandNoticeForm.h"
#include "terminal/notice/DesktopNotifier.h"
#include "ui/ChromeGeometry.h"

#include <QAbstractButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace faifocode {

QWidget* SettingsWorkspace::createTerminal() {
    auto* terminal = new QWidget(pages_);
    terminal->setObjectName(QStringLiteral("settingsWorkspaceTerminal"));
    // An application without a notifier has no command notices (DesktopNotifier).
    const bool notices = DesktopNotifier::shared() != nullptr;
    auto* layout = sectionLayout(
        terminal, tr("Terminal"),
        notices ? tr("Check a paste before it reaches the shell, and hear when a command ends.")
                : tr("Check a paste before it reaches the shell."));
    chrome_geometry::addSpacing(layout, 25);
    auto* paste = new PasteSettingsForm(terminal);
    layout->addWidget(paste);
    auto* reset = dialog_->findChild<QAbstractButton*>(QStringLiteral("settingsResetButton"));
    if (reset != nullptr)
        connect(reset, &QAbstractButton::clicked, paste, &PasteSettingsForm::resetToDefaults);
    if (notices) {
        chrome_geometry::addSpacing(layout, 16);
        auto* form = new CommandNoticeForm(terminal);
        layout->addWidget(form);
        if (reset != nullptr)
            connect(reset, &QAbstractButton::clicked, form, &CommandNoticeForm::resetToDefaults);
    }
    layout->addStretch(1);
    return terminal;
}

} // namespace faifocode
