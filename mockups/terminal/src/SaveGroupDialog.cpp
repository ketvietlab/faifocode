// SPDX-License-Identifier: MPL-2.0
#include "SaveGroupDialog.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"
#include "FaifoToast.h"
#include "FaifoToggle.h"
#include "MockGroups.h"

#include <QLabel>
#include <QVBoxLayout>

namespace {

QString counted(const int count, const QString& one) {
    return QStringLiteral("%1 %2%3").arg(count).arg(one,
                                                    count == 1 ? QString() : QStringLiteral("s"));
}

} // namespace

faifo::Dialog* askForGroupName(QWidget* window, const int windows, const int tabs) {
    auto* dialog = new faifo::Dialog(QStringLiteral("Save Windows as Group"), window);
    dialog->setObjectName(QStringLiteral("saveGroupDialog"));
    auto* body = new QWidget(dialog);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(qRound(faifo::Appearance::instance().scaled(12)));

    auto* about = new QLabel(
        QStringLiteral("Saves the place of the open windows (%1, %2) and their panes, folders, "
                       "profiles and titles. Output and running commands are not saved.")
            .arg(counted(windows, QStringLiteral("window")), counted(tabs, QStringLiteral("tab"))));
    about->setWordWrap(true);
    layout->addWidget(about);
    auto* name = new faifo::TextField;
    name->setObjectName(QStringLiteral("groupName"));
    name->setAccessibleName(QStringLiteral("Group name"));
    name->setMaxLength(80);
    auto* row = new faifo::FieldRow(QStringLiteral("Group name"), name);
    row->setStacked(true);
    layout->addWidget(row);
    auto* taken = new faifo::Banner(faifo::BannerTone::Warning);
    taken->setMessage(QStringLiteral("Replacing it discards the windows saved in it now."));
    taken->hide();
    layout->addWidget(taken);
    auto* atStartup = new faifo::Checkbox(QStringLiteral("Open this group when FaifoTerm starts"));
    layout->addWidget(atStartup);
    dialog->setBody(body);

    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* save = dialog->addButton(QStringLiteral("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("saveGroup"));
    save->setEnabled(false);

    const auto ask = [taken, save](const bool replace) {
        taken->setVisible(replace);
        save->setText(replace ? QStringLiteral("Replace") : QStringLiteral("Save"));
        save->setVariant(replace ? faifo::ButtonVariant::Danger : faifo::ButtonVariant::Primary);
    };
    QObject::connect(name, &QLineEdit::textChanged, dialog, [save, ask](const QString& text) {
        ask(false);
        save->setEnabled(!text.simplified().isEmpty());
    });
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(save, &QAbstractButton::clicked, dialog, [=] {
        const QString text = name->text().simplified();
        if (taken->isHidden() && !MockGroups::instance().idForName(text).isEmpty()) {
            taken->setTitle(QStringLiteral("There is already a group named “%1”.").arg(text));
            ask(true);
            return;
        }
        dialog->accept();
        MockGroups::instance().save(text, windows, tabs, atStartup->isChecked());
        faifo::Toast::showMessage(window, QStringLiteral("Saved “%1”").arg(text));
    });
    // Return saves, but never confirms a replacement: that takes the button.
    QObject::connect(name, &QLineEdit::returnPressed, dialog, [taken, save] {
        if (taken->isHidden())
            save->click();
    });
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->open();
    return dialog;
}
