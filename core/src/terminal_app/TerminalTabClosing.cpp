// Close Other Tabs and Close Tabs to the Right.
#include "terminal_app/TerminalWindow.h"

#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/PaneActivity.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"

#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>

#include <algorithm>
#include <memory>

namespace faifocode {
namespace {

const QString questionName = QStringLiteral("closeTabsQuestion");

// Also when that is not certain: the question costs less than the work.
bool mayRunCommand(const TerminalPaneArea* tab) {
    const QList<TerminalTab*> panes = tab->panes();
    return std::any_of(panes.begin(), panes.end(), [](const TerminalTab* pane) {
        return paneActivity(*pane) != PaneActivity::Idle;
    });
}

QString questionText(const qsizetype closing, const qsizetype running) {
    if (closing == 1)
        return QStringLiteral("The tab to close is running a command, which will end.");
    if (running == 1)
        return QStringLiteral("1 of the %1 tabs to close is running a command, which will end.")
            .arg(closing);
    if (running == closing)
        return QStringLiteral("The %1 tabs to close are running commands, which will end.")
            .arg(closing);
    return QStringLiteral("%1 of the %2 tabs to close are running commands, which will end.")
        .arg(running)
        .arg(closing);
}

// The keyboard goes to the current tab, unless it is there already or another question has it.
void focusCurrentTab(const TerminalWindow& window) {
    const TerminalPaneArea* tab = window.currentPanes();
    const QWidget* focused = window.focusWidget();
    if (tab == nullptr || (focused != nullptr && tab->isAncestorOf(focused)))
        return;
    for (const QWidget* widget = focused; widget != nullptr; widget = widget->parentWidget()) {
        const auto* dialog = qobject_cast<const faifo::Dialog*>(widget);
        if (dialog != nullptr && dialog->isOpen())
            return;
    }
    window.currentTab()->view()->setFocus(Qt::OtherFocusReason);
}

} // namespace

void TerminalWindow::addCloseTabsActions(QMenu* menu) {
    // The tab the menu was opened for: its shell may end, and its tab close, before the choice.
    struct Opened final {
        bool isOpen{false};
        QPointer<TerminalPaneArea> tab;
    };
    const auto opened = std::make_shared<Opened>();
    connect(menu, &QMenu::aboutToShow, this, [this, opened] { *opened = {true, currentPanes()}; });
    // Queued: the menu hides before it says what was chosen.
    connect(menu, &QMenu::aboutToHide, this, [opened] { *opened = {}; }, Qt::QueuedConnection);

    // macOS keeps this menu bar while a window without one is active, such as Settings. These act
    // on tabs only, so they then do nothing.
    const bool inMenuBar = menu->parentWidget() == menuBar();
    const auto kept = [this, opened, inMenuBar]() -> TerminalPaneArea* {
        const QWidget* active = QApplication::activeWindow();
        if (inMenuBar && active != nullptr && active != this)
            return nullptr;
        return opened->isOpen ? opened->tab.data() : currentPanes();
    };
    const auto add = [&](const QString& text, const TabsToClose which) {
        QAction* action =
            menu->addAction(text, this, [this, kept, which] { closeTabs(kept(), which); });
        connect(menu, &QMenu::aboutToShow, action, [this, action, kept, which] {
            action->setEnabled(!tabsToClose(kept(), which).isEmpty());
        });
    };
    add(QStringLiteral("Close Other Tabs"), TabsToClose::Others);
    add(QStringLiteral("Close Tabs to the Right"), TabsToClose::ToTheRight);
}

QList<TerminalPaneArea*> TerminalWindow::tabsToClose(TerminalPaneArea* kept,
                                                     const TabsToClose which) const {
    QList<TerminalPaneArea*> closing = tabs();
    const qsizetype index = closing.indexOf(kept);
    if (index < 0)
        return {};
    if (which == TabsToClose::ToTheRight)
        return closing.mid(index + 1);
    closing.removeAt(index);
    return closing;
}

void TerminalWindow::closeTabs(TerminalPaneArea* kept, const TabsToClose which) {
    const QList<TerminalPaneArea*> closing = tabsToClose(kept, which);
    if (closing.isEmpty())
        return;
    // The menu bar still works under an open question; the later choice replaces it.
    for (auto* question : findChildren<faifo::Dialog*>(questionName))
        question->reject();
    const QList<QPointer<TerminalPaneArea>> remembered(closing.begin(), closing.end());
    const auto running = std::count_if(closing.begin(), closing.end(), mayRunCommand);
    if (running == 0) {
        closeTabs(kept, remembered);
        focusCurrentTab(*this);
        return;
    }

    auto* dialog =
        new faifo::Dialog(which == TabsToClose::Others ? QStringLiteral("Close other tabs?")
                                                       : QStringLiteral("Close tabs to the right?"),
                          this);
    dialog->setObjectName(questionName);
    auto* body = new QLabel(questionText(closing.size(), running));
    body->setWordWrap(true);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(QStringLiteral("Cancel"));
    auto* confirm =
        dialog->addButton(closing.size() == 1 ? QStringLiteral("Close Tab")
                                              : QStringLiteral("Close %1 Tabs").arg(closing.size()),
                          faifo::ButtonVariant::Danger);
    confirm->setObjectName(QStringLiteral("closeTabsConfirm"));
    connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    connect(confirm, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    const QPointer<TerminalPaneArea> keptTab(kept);
    connect(dialog, &faifo::Dialog::accepted, this,
            [this, keptTab, remembered] { closeTabs(keptTab, remembered); });
    connect(dialog, &faifo::Dialog::finished, this, [this, dialog] {
        dialog->deleteLater();
        focusCurrentTab(*this);
    });
    // Tabs can close by themselves meanwhile. Without the one to keep, closing the others would
    // take the window along.
    connect(this, &TerminalWindow::arrangementChanged, dialog, [dialog, keptTab, remembered] {
        if (keptTab.isNull() || std::all_of(remembered.begin(), remembered.end(),
                                            [](const auto& tab) { return tab.isNull(); }))
            dialog->reject();
    });
    dialog->open();
    cancel->setFocus(Qt::PopupFocusReason);
}

void TerminalWindow::closeTabs(TerminalPaneArea* kept,
                               const QList<QPointer<TerminalPaneArea>>& closing) {
    if (kept == nullptr)
        return;
    if (closing.contains(currentPanes()))
        tabs_->setCurrentWidget(kept);
    for (const QPointer<TerminalPaneArea>& tab : closing) {
        if (tab.isNull())
            continue;
        tabs_->removeTab(tabs_->indexOf(tab));
        delete tab.data();
    }
    emit arrangementChanged();
}

} // namespace faifocode
