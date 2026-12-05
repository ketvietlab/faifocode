#include "app/MainWindow.h"
#include "editor/EditorWidget.h"

#include <QFileInfo>
#include <QSettings>
#include <QTabWidget>
#include <QTimer>

namespace ketplus {
namespace {

// A pause in typing this long saves the changed files when Auto Save is on.
constexpr int autoSaveDelayMilliseconds = 1000;

const QString sessionWorkspaceKey = QStringLiteral("session/workspace");
const QString sessionFilesKey = QStringLiteral("session/files");
const QString sessionCaretsKey = QStringLiteral("session/carets");
const QString sessionActiveKey = QStringLiteral("session/active");

} // namespace

void MainWindow::saveSession() const {
    QStringList files;
    QVariantList carets;
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        if (editor == nullptr || editor->document().isUntitled())
            continue;
        files.append(editor->document().filePath());
        // A sleeping tab holds no text, so it reopens at the top.
        carets.append(editor->isHibernated() ? 0 : qint64(editor->caretPosition()));
    }
    const auto* active = currentEditor();
    QSettings settings;
    settings.setValue(sessionWorkspaceKey, workspaceRoot_);
    settings.setValue(sessionFilesKey, files);
    settings.setValue(sessionCaretsKey, carets);
    settings.setValue(sessionActiveKey, active != nullptr && !active->document().isUntitled()
                                            ? active->document().filePath()
                                            : QString());
}

bool MainWindow::restoreSession() {
    const QSettings settings;
    const QString workspace = settings.value(sessionWorkspaceKey).toString();
    const QStringList files = settings.value(sessionFilesKey).toStringList();
    const QVariantList carets = settings.value(sessionCaretsKey).toList();
    const QString active = settings.value(sessionActiveKey).toString();

    bool restored = false;
    if (!workspace.isEmpty() && QFileInfo(workspace).isDir()) {
        openFolder(workspace);
        restored = true;
    }
    EditorWidget* restoredActive = nullptr;
    for (qsizetype index = 0; index < files.size(); ++index) {
        const QString& path = files.at(index);
        // Files deleted or moved since the window closed are left out.
        if (!QFileInfo(path).isFile())
            continue;
        openFile(path);
        auto* editor = currentEditor();
        // A file that failed to open leaves another tab current.
        if (editor == nullptr || editor->document().isUntitled() ||
            QFileInfo(editor->document().filePath()) != QFileInfo(path))
            continue;
        restored = true;
        if (index < carets.size())
            editor->setCaretPosition(qMax<qint64>(0, carets.at(index).toLongLong()));
        if (!active.isEmpty() && QFileInfo(path) == QFileInfo(active))
            restoredActive = editor;
    }
    if (restoredActive != nullptr)
        tabs_->setCurrentWidget(restoredActive);
    return restored;
}

void MainWindow::scheduleAutoSave() {
    if (!viewOptions_.autoSave)
        return;
    if (autoSaveTimer_ == nullptr) {
        autoSaveTimer_ = new QTimer(this);
        autoSaveTimer_->setSingleShot(true);
        autoSaveTimer_->setInterval(autoSaveDelayMilliseconds);
        connect(autoSaveTimer_, &QTimer::timeout, this, &MainWindow::autoSaveDocuments);
    }
    autoSaveTimer_->start();
}

void MainWindow::autoSaveDocuments() {
    if (!viewOptions_.autoSave)
        return;
    for (int index = 0; index < tabs_->count(); ++index) {
        auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        // An untitled tab would ask where to save, so it waits for an explicit save.
        if (editor == nullptr || editor->isHibernated() || editor->document().isUntitled() ||
            !editor->document().isModified())
            continue;
        saveEditor(editor, false, true);
    }
}

} // namespace ketplus
