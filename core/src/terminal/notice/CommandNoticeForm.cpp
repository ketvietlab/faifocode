#include "terminal/notice/CommandNoticeForm.h"

#include "terminal/notice/CommandNotice.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"

#include <QSignalBlocker>
#include <QVBoxLayout>

namespace faifocode {

CommandNoticeForm::CommandNoticeForm(QWidget* parent)
    : QWidget(parent), mode_(new faifo::Select(this)), seconds_(new faifo::Select(this)) {
    using Mode = CommandNoticeSettings::Mode;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);

    mode_->setObjectName(QStringLiteral("commandNoticeMode"));
    mode_->setAccessibleName(tr("When a command finishes in the background"));
    mode_->addItem(tr("Badge and notification"), static_cast<int>(Mode::Notify));
    mode_->addItem(tr("Badge only"), static_cast<int>(Mode::Badge));
    mode_->addItem(tr("Nothing"), static_cast<int>(Mode::Off));
    layout->addWidget(new faifo::FieldRow(
        tr("When a command finishes in the background"), mode_,
        tr("The badge is on the tab, and on the pane of a split tab. The bell shows a badge too."),
        this));

    seconds_->setObjectName(QStringLiteral("commandNoticeSeconds"));
    seconds_->setAccessibleName(tr("Only if it ran for at least"));
    for (const int seconds : {5, 10, 30})
        seconds_->addItem(tr("%1 seconds").arg(seconds), seconds);
    seconds_->addItem(tr("1 minute"), 60);
    for (const int minutes : {5, 10})
        seconds_->addItem(tr("%1 minutes").arg(minutes), minutes * 60);
    layout->addWidget(new faifo::FieldRow(tr("Only if it ran for at least"), seconds_, {}, this));

    showSettings();
    connect(&CommandNoticeStore::shared(), &CommandNoticeStore::changed, this,
            &CommandNoticeForm::showSettings);
    connect(mode_, &QComboBox::currentIndexChanged, this, &CommandNoticeForm::save);
    connect(seconds_, &QComboBox::currentIndexChanged, this, &CommandNoticeForm::save);
}

void CommandNoticeForm::resetToDefaults() {
    CommandNoticeStore::shared().setSettings(CommandNoticeSettings{});
}

void CommandNoticeForm::showSettings() {
    const CommandNoticeSettings& settings = CommandNoticeStore::shared().settings();
    const QSignalBlocker modeBlocker(mode_);
    const QSignalBlocker secondsBlocker(seconds_);
    mode_->setCurrentIndex(mode_->findData(static_cast<int>(settings.mode)));
    int index = seconds_->findData(settings.seconds);
    if (index < 0) {
        // A value set outside this form.
        seconds_->addItem(settings.seconds == 1 ? tr("1 second")
                                                : tr("%1 seconds").arg(settings.seconds),
                          settings.seconds);
        index = seconds_->count() - 1;
    }
    seconds_->setCurrentIndex(index);
    seconds_->setEnabled(settings.mode != CommandNoticeSettings::Mode::Off);
}

void CommandNoticeForm::save() {
    CommandNoticeSettings settings;
    settings.mode = static_cast<CommandNoticeSettings::Mode>(mode_->currentData().toInt());
    settings.seconds = seconds_->currentData().toInt();
    CommandNoticeStore::shared().setSettings(settings);
}

void showCommandNoticeSettings(QWidget* anchor) {
    auto* dialog = new faifo::Dialog(CommandNoticeForm::tr("Command Notifications"), anchor);
    dialog->setObjectName(QStringLiteral("commandNoticeSettings"));
    dialog->setBody(new CommandNoticeForm(dialog));
    auto* done = dialog->addButton(CommandNoticeForm::tr("Done"), faifo::ButtonVariant::Primary);
    QObject::connect(done, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
}

} // namespace faifocode
