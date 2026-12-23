#include "terminal/PasteSettingsForm.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoToggle.h"

#include <QSignalBlocker>
#include <QVBoxLayout>

namespace faifocode {

PasteSettingsForm::PasteSettingsForm(QWidget* parent)
    : QWidget(parent), ask_(new faifo::Checkbox(tr("Ask before a risky paste"), this)),
      lineLimit_(new faifo::Select(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    ask_->setObjectName(QStringLiteral("askBeforeRiskyPaste"));
    ask_->setCheckable(true);
    layout->addWidget(ask_, 0, Qt::AlignLeft);

    lineLimit_->setObjectName(QStringLiteral("pasteLineLimit"));
    lineLimit_->setAccessibleName(tr("Ask above"));
    for (const int lines : {10, 25, 50, 100, 250, 500, 1000})
        lineLimit_->addItem(tr("%1 lines").arg(lines), lines);
    layout->addWidget(new faifo::FieldRow(
        tr("Ask above"), lineLimit_,
        tr("A paste also asks when its line breaks would run commands or it contains control "
           "characters. Control characters are always removed."),
        this));

    setSettings(PasteGuardSettings::load());
    connect(ask_, &QAbstractButton::toggled, this, [this](const bool ask) {
        lineLimit_->setEnabled(ask);
        save();
    });
    connect(lineLimit_, &QComboBox::currentIndexChanged, this, &PasteSettingsForm::save);
}

void PasteSettingsForm::resetToDefaults() {
    setSettings(PasteGuardSettings{});
    save();
}

void PasteSettingsForm::showEvent(QShowEvent* event) {
    // Another window may have changed them.
    setSettings(PasteGuardSettings::load());
    QWidget::showEvent(event);
}

void PasteSettingsForm::setSettings(const PasteGuardSettings& settings) {
    const QSignalBlocker askBlocker(ask_);
    const QSignalBlocker limitBlocker(lineLimit_);
    ask_->setChecked(settings.ask);
    lineLimit_->setEnabled(settings.ask);
    int index = lineLimit_->findData(settings.lineLimit);
    if (index < 0) {
        // A value set outside this form.
        lineLimit_->addItem(settings.lineLimit == 1 ? tr("1 line")
                                                    : tr("%1 lines").arg(settings.lineLimit),
                            settings.lineLimit);
        index = lineLimit_->count() - 1;
    }
    lineLimit_->setCurrentIndex(index);
}

void PasteSettingsForm::save() {
    PasteGuardSettings settings;
    settings.ask = ask_->isChecked();
    settings.lineLimit = lineLimit_->currentData().toInt();
    settings.save();
}

void showPasteSettings(QWidget* anchor) {
    auto* dialog = new faifo::Dialog(PasteSettingsForm::tr("Paste Settings"), anchor);
    dialog->setObjectName(QStringLiteral("pasteSettings"));
    dialog->setBody(new PasteSettingsForm(dialog));
    auto* done = dialog->addButton(PasteSettingsForm::tr("Done"), faifo::ButtonVariant::Primary);
    QObject::connect(done, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
}

} // namespace faifocode
