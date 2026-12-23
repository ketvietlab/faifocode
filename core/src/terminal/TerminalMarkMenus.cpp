#include "terminal/TerminalMarkMenus.h"

#include "terminal/TerminalView.h"

#include <QAction>
#include <QMenu>

namespace faifocode {
namespace {

constexpr int maximumTitleLength = 60;

} // namespace

void addTerminalMarkMenus(QMenu* menu, const std::function<TerminalView*()>& view,
                          const bool shortcuts) {
    const auto add = [&view, shortcuts](QMenu* target, const QString& text, const char* keys,
                                        auto action) {
        QAction* item = target->addAction(text);
        if (shortcuts && keys != nullptr)
            item->setShortcut(QKeySequence(QString::fromLatin1(keys), QKeySequence::PortableText));
        QObject::connect(item, &QAction::triggered, target, [view, action] {
            if (TerminalView* current = view())
                action(*current);
        });
    };
    const auto jump = [](const TerminalMarkKind kind, const bool backwards) {
        return [kind, backwards](TerminalView& current) { current.jumpToMark(kind, backwards); };
    };

    // The keys of macOS Terminal. Its keys for jumping between bookmarks select the pane above or
    // below in FaifoTerm, so those two have none.
    QMenu* marks = menu->addMenu(QStringLiteral("Marks"));
    marks->setObjectName(QStringLiteral("terminalMarksMenu"));
    add(marks, QStringLiteral("Mark"), "Ctrl+U", [](TerminalView& v) { v.markLine(); });
    add(marks, QStringLiteral("Unmark"), "Ctrl+Shift+U", [](TerminalView& v) { v.unmarkLine(); });
    QAction* automatic = marks->addAction(QStringLiteral("Automatically Mark Prompt Lines"));
    automatic->setCheckable(true);
    automatic->setChecked(TerminalView::automaticallyMarksPromptLines());
    QObject::connect(automatic, &QAction::triggered, marks,
                     &TerminalView::setAutomaticallyMarksPromptLines);
    // Another window may have changed it.
    QObject::connect(marks, &QMenu::aboutToShow, automatic, [automatic] {
        automatic->setChecked(TerminalView::automaticallyMarksPromptLines());
    });
    marks->addSeparator();
    add(marks, QStringLiteral("Jump to Previous Mark"), "Ctrl+Up",
        jump(TerminalMarkKind::Mark, true));
    add(marks, QStringLiteral("Jump to Next Mark"), "Ctrl+Down",
        jump(TerminalMarkKind::Mark, false));
    marks->addSeparator();
    add(marks, QStringLiteral("Select Between Marks"), "Ctrl+Shift+A",
        [](TerminalView& v) { v.selectBetweenMarks(); });
    add(marks, QStringLiteral("Clear to Previous Mark"), "Ctrl+L",
        [](TerminalView& v) { v.clearToPreviousMark(); });

    QMenu* bookmarks = menu->addMenu(QStringLiteral("Bookmarks"));
    bookmarks->setObjectName(QStringLiteral("terminalBookmarksMenu"));
    add(bookmarks, QStringLiteral("Insert Bookmark"), "Ctrl+Shift+M",
        [](TerminalView& v) { v.insertBookmark(); });
    add(bookmarks, QStringLiteral("Insert Bookmark with Name…"), "Ctrl+Alt+Shift+M",
        [](TerminalView& v) { v.insertNamedBookmark(); });
    bookmarks->addSeparator();
    add(bookmarks, QStringLiteral("Jump to Previous Bookmark"), nullptr,
        jump(TerminalMarkKind::Bookmark, true));
    add(bookmarks, QStringLiteral("Jump to Next Bookmark"), nullptr,
        jump(TerminalMarkKind::Bookmark, false));
    bookmarks->addSeparator();
    QObject::connect(bookmarks, &QMenu::aboutToShow, bookmarks, [bookmarks, view] {
        const QList<QAction*> actions = bookmarks->actions();
        for (QAction* action : actions) {
            if (action->property("terminalBookmark").isValid()) {
                bookmarks->removeAction(action);
                action->deleteLater();
            }
        }
        const TerminalView* current = view();
        const QList<TerminalMark> found =
            current == nullptr ? QList<TerminalMark>() : current->bookmarks();
        for (const TerminalMark& bookmark : found) {
            QString title = current->bookmarkTitle(bookmark);
            if (title.size() > maximumTitleLength)
                title = title.left(maximumTitleLength - 1) + QChar(0x2026);
            title.replace(QLatin1Char('&'), QStringLiteral("&&"));
            QAction* item = bookmarks->addAction(title);
            item->setProperty("terminalBookmark", true);
            QObject::connect(item, &QAction::triggered, bookmarks, [view, line = bookmark.line] {
                if (TerminalView* target = view())
                    target->jumpToLine(line);
            });
        }
        if (found.isEmpty()) {
            QAction* none = bookmarks->addAction(QStringLiteral("No Bookmarks"));
            none->setProperty("terminalBookmark", true);
            none->setEnabled(false);
        }
    });
}

} // namespace faifocode
