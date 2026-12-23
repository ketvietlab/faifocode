#include "terminal/TerminalView.h"

#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalMarkMenus.h"
#include "terminal/TerminalSession.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QMenu>

namespace faifocode {

void TerminalView::contextMenuEvent(QContextMenuEvent* event) {
    if (session_.mouseTrackingEnabled() && (event->modifiers() & Qt::ShiftModifier) == 0) {
        event->accept();
        return;
    }
    QMenu menu(this);
    QAction* copyAction =
        menu.addAction(QStringLiteral("Copy"), this, &TerminalView::copySelection);
    copyAction->setEnabled(hasSelection());
    QAction* pasteAction =
        menu.addAction(QStringLiteral("Paste"), this, &TerminalView::pasteClipboard);
    pasteAction->setEnabled(session_.isRunning() && !QApplication::clipboard()->text().isEmpty());
    menu.addAction(QStringLiteral("Select All"), this, &TerminalView::selectAll);
    addTerminalSelectionActions(&menu, *this);
    menu.addSeparator();
    menu.addAction(QStringLiteral("Find…"), this, &TerminalView::openSearch);
    menu.addAction(QStringLiteral("Clear Scrollback"), this, &TerminalView::clearScrollback);
    if (!session_.alternateScreen()) {
        menu.addSeparator();
        contextLine_ = topLine() + viewportPositionForPoint(event->pos()).row;
        if (const std::optional<TerminalCommand> command = currentCommand()) {
            addTerminalCommandActions(&menu, *this, *command);
            menu.addSeparator();
        }
        addTerminalMarkMenus(&menu, [this] { return this; }, false);
    }
    menu.addSeparator();
    menu.addAction(QStringLiteral("Restart Terminal"), this, [this] { restart(); });
    menu.exec(event->globalPos());
    contextLine_.reset();
}

} // namespace faifocode
