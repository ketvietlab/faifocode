#include "app/MainWindow.h"
#include "editor/EditorWidget.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QUuid>

namespace faifocode {
namespace {

// A pause in typing this long saves the changed files when Auto Save is on.
constexpr int autoSaveDelayMilliseconds = 1000;

const QString sessionWorkspaceKey = QStringLiteral("session/workspace");
// One map per tab, in tab order: its file, caret and, for unsaved changes, its backup.
const QString sessionTabsKey = QStringLiteral("session/tabs");
const QString sessionActiveKey = QStringLiteral("session/active");
const QString tabPathKey = QStringLiteral("path");
const QString tabCaretKey = QStringLiteral("caret");
const QString tabBackupKey = QStringLiteral("backup");

QString backupDirectory() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("backups"));
}

} // namespace

std::optional<MainWindow::Backups> MainWindow::writeBackups() const {
    const QDir directory(backupDirectory());
    // The last session's backups were read when it was restored; these replace them. Only
    // the files that session lists go: another window, or a capture run with its own
    // settings, keeps what it wrote.
    removeSessionBackups();
    Backups backups;
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        if (editor == nullptr || !editor->document().isModified())
            continue;
        const QString name =
            QStringLiteral("%1.txt").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QSaveFile file(directory.filePath(name));
        if (!QDir().mkpath(directory.path()) || !file.open(QIODevice::WriteOnly) ||
            file.write(editor->text()) < 0 || !file.commit()) {
            for (const QString& written : std::as_const(backups))
                QFile::remove(directory.filePath(written));
            return std::nullopt;
        }
        backups.insert(editor, name);
    }
    return backups;
}

void MainWindow::removeSessionBackups() const {
    const QDir directory(backupDirectory());
    for (const QVariant& tab : QSettings().value(sessionTabsKey).toList()) {
        const QString name = tab.toMap().value(tabBackupKey).toString();
        // Only a bare file name this window wrote, never a path that leaves the folder.
        if (!name.isEmpty() && QFileInfo(name).fileName() == name)
            QFile::remove(directory.filePath(name));
    }
}

void MainWindow::saveSession(const Backups& backups) const {
    QVariantList tabs;
    int activeIndex = -1;
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        if (editor == nullptr)
            continue;
        const QString backup = backups.value(editor);
        // An untitled tab without changes has nothing to bring back.
        if (editor->document().isUntitled() && backup.isEmpty())
            continue;
        if (editor == currentEditor())
            activeIndex = static_cast<int>(tabs.size());
        QVariantMap tab;
        tab.insert(tabPathKey,
                   editor->document().isUntitled() ? QString() : editor->document().filePath());
        // A sleeping tab holds no text, so it reopens at the top.
        tab.insert(tabCaretKey, editor->isHibernated() ? 0 : qint64(editor->caretPosition()));
        if (!backup.isEmpty())
            tab.insert(tabBackupKey, backup);
        tabs.append(tab);
    }
    if (backups.isEmpty())
        removeSessionBackups();
    QSettings settings;
    settings.setValue(sessionWorkspaceKey, workspaceRoot_);
    settings.setValue(sessionTabsKey, tabs);
    settings.setValue(sessionActiveKey, activeIndex);
}

bool MainWindow::restoreSession(const bool unsavedOnly) {
    const QSettings settings;
    const QString workspace = settings.value(sessionWorkspaceKey).toString();
    const QVariantList tabs = settings.value(sessionTabsKey).toList();
    const int active = settings.value(sessionActiveKey, -1).toInt();
    const QDir backups(backupDirectory());

    bool restored = false;
    if (!unsavedOnly && !workspace.isEmpty() && QFileInfo(workspace).isDir()) {
        openFolder(workspace);
        restored = true;
    }
    EditorWidget* restoredActive = nullptr;
    for (qsizetype index = 0; index < tabs.size(); ++index) {
        const QVariantMap tab = tabs.at(index).toMap();
        const QString path = tab.value(tabPathKey).toString();
        const QString backupName = tab.value(tabBackupKey).toString();
        if (unsavedOnly && backupName.isEmpty())
            continue;
        std::optional<QByteArray> backup;
        if (!backupName.isEmpty() && QFileInfo(backupName).fileName() == backupName) {
            QFile file(backups.filePath(backupName));
            if (file.open(QIODevice::ReadOnly))
                backup = file.readAll();
        }

        EditorWidget* editor = nullptr;
        if (!path.isEmpty() && QFileInfo(path).isFile()) {
            openFile(path);
            editor = currentEditor();
            // A file that failed to open leaves another tab current.
            if (editor == nullptr || editor->document().isUntitled() ||
                QFileInfo(editor->document().filePath()) != QFileInfo(path))
                continue;
        } else if (backup) {
            // An untitled tab, or a file deleted since: its text comes back in a new tab.
            createNewDocument();
            editor = currentEditor();
        } else {
            // Files deleted or moved since the window closed are left out.
            continue;
        }
        if (editor == nullptr)
            continue;
        if (backup && *backup != editor->text())
            editor->replaceAllText(*backup);
        restored = true;
        editor->setCaretPosition(qMax<qint64>(0, tab.value(tabCaretKey).toLongLong()));
        if (index == active)
            restoredActive = editor;
    }
    // Files named on the command line stay in front of the unsaved tabs brought back.
    if (restoredActive != nullptr && !unsavedOnly)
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

} // namespace faifocode
