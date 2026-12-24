#include "editor/DiskChangePrompt.h"

#include "editor/EditorWidget.h"

#include "ui/MessageDialog.h"
#include <QList>
#include <QPointer>
#include <QPushButton>
#include <QTabWidget>

#include <utility>

namespace faifocode::disk_change {

bool restoreBeforeSave(QWidget* parent, EditorWidget* editor) {
    if (!editor->isHibernated()) {
        return true;
    }
    if (const auto result = editor->restoreFromDisk(); !result.ok) {
        message_dialog::critical(parent, QStringLiteral("Unable to save file"),
                                 QStringLiteral("%1 has not been read back since its tab was "
                                                "unloaded, so there is nothing to save.\n\n%2")
                                     .arg(editor->document().displayName(), result.error));
        return false;
    }
    return true;
}

bool confirmSave(QWidget* parent, EditorWidget* editor) {
    const Document& document = editor->document();
    if (document.isUntitled() || !document.changedOnDisk()) {
        return true;
    }

    const bool exists = document.existsOnDisk();
    const QString message =
        (exists
             ? QStringLiteral("%1 was changed on disk after you opened it.\n\nSaving replaces "
                              "those changes with yours.")
             : QStringLiteral("%1 was deleted or moved on disk.\n\nSaving creates the file again."))
            .arg(document.displayName());
    QList<message_dialog::Choice> choices = {
        {QMessageBox::Save, exists ? QStringLiteral("Overwrite") : QStringLiteral("Save")}};
    if (exists)
        choices.append({QMessageBox::Discard, QStringLiteral("Reload and Discard My Edits"), true});
    choices.append({QMessageBox::Cancel, QStringLiteral("Cancel")});
    const auto answer =
        message_dialog::choose(parent, QStringLiteral("File changed on disk"), message, choices);
    if (answer == QMessageBox::Save) {
        editor->document().overwriteOnNextSave();
        return true;
    }
    if (exists && answer == QMessageBox::Discard) {
        if (const auto result = editor->reloadFromDisk(); !result.ok) {
            message_dialog::critical(parent, QStringLiteral("Unable to reload file"), result.error);
        }
    }
    return false;
}

void refreshCleanTabs(QTabWidget* tabs) {
    // Asking another machine about a file runs an event loop, in which a tab or the whole window
    // may close.
    QList<QPointer<EditorWidget>> editors;
    for (int index = 0; index < tabs->count(); ++index) {
        if (auto* editor = qobject_cast<EditorWidget*>(tabs->widget(index)))
            editors.append(editor);
    }
    for (const auto& editor : std::as_const(editors)) {
        if (!editor || editor->isHibernated() || editor->document().isModified() ||
            !editor->document().changedOnDisk()) {
            continue;
        }
        // Closed, or unloaded, while the machine answered. A deleted file keeps its last text;
        // saving it asks first.
        if (editor && !editor->isHibernated())
            (void)editor->refreshFromDisk();
    }
}

} // namespace faifocode::disk_change
