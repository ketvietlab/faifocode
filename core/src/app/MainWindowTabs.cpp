#include "app/MainWindow.h"
#include "editor/EditorWidget.h"
#include "workspace/ExplorerPanel.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QMenu>
#include <QTabBar>
#include <QTabWidget>

namespace faifocode {
namespace {

// The path of a file below the workspace root, with `/` separators; empty outside it.
QString relativeTabPath(const QString& path, const QString& root) {
    if (root.isEmpty())
        return {};
    const QString relative = QDir(root).relativeFilePath(path);
    if (relative.isEmpty() || relative.startsWith(QStringLiteral("..")) ||
        QDir::isAbsolutePath(relative))
        return {};
    return QDir::fromNativeSeparators(relative);
}

} // namespace

void MainWindow::showTabContextMenu(const QPoint& position) {
    const int index = tabs_->tabBar()->tabAt(position);
    if (index < 0) {
        return;
    }

    auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
    QMenu menu(this);
    auto* previewAction = addMarkdownPreviewContextAction(menu, editor);
    QAction* splitRightAction = nullptr;
    QAction* splitDownAction = nullptr;
    if (editor != nullptr) {
        menu.addSeparator();
        splitRightAction = menu.addAction(QStringLiteral("Open in Split Right"));
        splitDownAction = menu.addAction(QStringLiteral("Open in Split Down"));
    }
    menu.addSeparator();
    auto* closeAction = menu.addAction(QStringLiteral("Close"));
    auto* closeOthersAction = menu.addAction(QStringLiteral("Close Other Tabs"));
    auto* closeRightAction = menu.addAction(QStringLiteral("Close Tabs to the Right"));
    auto* closeSavedAction = menu.addAction(QStringLiteral("Close Saved Tabs"));
    auto* closeAllAction = menu.addAction(QStringLiteral("Close All Tabs"));
    closeOthersAction->setEnabled(tabs_->count() > 1);
    closeRightAction->setEnabled(index < tabs_->count() - 1);

    // A file on disk can be copied as a path or shown in the Explorer.
    QAction* copyPathAction = nullptr;
    QAction* copyRelativePathAction = nullptr;
    QAction* revealAction = nullptr;
    const QString path = editor != nullptr && !editor->document().isUntitled()
                             ? editor->document().filePath()
                             : QString();
    if (!path.isEmpty()) {
        menu.addSeparator();
        copyPathAction = menu.addAction(QStringLiteral("Copy Path"));
        copyRelativePathAction = menu.addAction(QStringLiteral("Copy Relative Path"));
        copyRelativePathAction->setEnabled(!relativeTabPath(path, workspaceRoot_).isEmpty());
        revealAction = menu.addAction(QStringLiteral("Reveal in Explorer"));
        revealAction->setEnabled(!workspaceRoot_.isEmpty());
    }

    QAction* selected = menu.exec(tabs_->tabBar()->mapToGlobal(position));
    if (selected != nullptr && selected == previewAction) {
        tabs_->setCurrentIndex(index);
        setMarkdownPreviewVisible(previewAction->isChecked());
    } else if (selected != nullptr && selected == splitRightAction) {
        openSplit(editor, Qt::Horizontal);
    } else if (selected != nullptr && selected == splitDownAction) {
        openSplit(editor, Qt::Vertical);
    } else if (selected == closeAction) {
        closeTab(index);
    } else if (selected == closeOthersAction) {
        closeOtherTabs(index);
    } else if (selected == closeRightAction) {
        closeTabsToTheRight(index);
    } else if (selected == closeSavedAction) {
        closeSavedTabs();
    } else if (selected == closeAllAction) {
        closeAllTabs();
    } else if (selected != nullptr && selected == copyPathAction) {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
    } else if (selected != nullptr && selected == copyRelativePathAction) {
        QApplication::clipboard()->setText(relativeTabPath(path, workspaceRoot_));
    } else if (selected != nullptr && selected == revealAction) {
        focusExplorer();
        if (explorer_ != nullptr)
            explorer_->revealPath(path);
    }
}

void MainWindow::closeTabsToTheRight(const int index) {
    for (int candidate = tabs_->count() - 1; candidate > index; --candidate) {
        if (!closeTab(candidate, false))
            return;
    }
}

void MainWindow::closeSavedTabs() {
    for (int index = tabs_->count() - 1; index >= 0; --index) {
        auto* editor = qobject_cast<EditorWidget*>(tabs_->widget(index));
        // Tabs that are not documents, such as a diff, have nothing to save and close too.
        if (editor != nullptr && editor->document().isModified())
            continue;
        if (!closeTab(index, false))
            return;
    }
    if (tabs_->count() == 0)
        createNewDocument();
}

} // namespace faifocode
