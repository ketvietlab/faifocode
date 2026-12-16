#include "app/MachineFileSystem.h"
#include "app/MainWindow.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"
#include "ui/MessageDialog.h"

#include <QDir>
#include <QFileInfo>

namespace faifocode {

// ADR 0144 phase 3: Save As in a machine window names a path on the machine, which This Mac's
// save panel cannot browse.
QString MainWindow::askMachineSavePath(const QString& suggested) {
    faifo::Dialog dialog(tr("Save on %1").arg(machine_.name), this);
    dialog.setObjectName(QStringLiteral("machineSaveDialog"));
    auto* field = new faifo::TextField;
    field->setObjectName(QStringLiteral("machineSavePath"));
    field->setAccessibleName(tr("Path"));
    const QString folder = fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_;
    field->setText(!suggested.isEmpty() ? suggested
                   : folder.isEmpty()   ? QString{}
                                        : folder + QLatin1Char('/'));
    auto* row = new faifo::FieldRow(tr("Path"), field,
                                    tr("The absolute path to save the file at on %1, inside "
                                       "one of its repositories.")
                                        .arg(machine_.name));
    row->setStacked(true);
    dialog.setBody(row);
    auto* cancel = dialog.addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    auto* save = dialog.addButton(tr("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("machineSaveConfirm"));
    connect(cancel, &QAbstractButton::clicked, &dialog, &faifo::Dialog::reject);
    QString chosen;
    const auto submit = [this, &dialog, &chosen, field, row] {
        const QString path = field->text().trimmed();
        if (!QDir::isAbsolutePath(path) || path.endsWith(QLatin1Char('/'))) {
            row->setError(
                tr("Use an absolute path to a file, such as /home/you/project/notes.md."));
            return;
        }
        const auto status = machineFiles_->stat(QDir::cleanPath(path));
        if (!status.ok) {
            row->setError(status.error);
            return;
        }
        if (status.directory) {
            row->setError(tr("A folder has this name."));
            return;
        }
        if (status.exists &&
            message_dialog::question(&dialog, tr("Replace file"),
                                     tr("“%1” already exists on %2. Replace it?")
                                         .arg(QFileInfo(path).fileName(), machine_.name),
                                     QMessageBox::Cancel | QMessageBox::Yes,
                                     QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        chosen = QDir::cleanPath(path);
        dialog.accept();
    };
    connect(save, &QAbstractButton::clicked, &dialog, submit);
    connect(field, &QLineEdit::returnPressed, &dialog, submit);
    field->setFocus(Qt::OtherFocusReason);
    field->setCursorPosition(field->text().size());
    return dialog.exec() == QDialog::Accepted ? chosen : QString{};
}

} // namespace faifocode
