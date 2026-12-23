#include "terminal_app/groups/TerminalWindows.h"

#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/SaveGroupDialog.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/groups/WindowGroupsWindow.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QWindow>

namespace faifocode {
namespace {

QList<TerminalScreen> currentScreens() {
    QList<TerminalScreen> screens; // Qt names the primary one first.
    for (const QScreen* screen : QGuiApplication::screens())
        screens.append({screen->name(), screen->availableGeometry()});
    return screens;
}

void showAt(TerminalWindow* window, const TerminalWindowLayout& saved) {
    window->winId(); // The frame is known once there is a native window.
    window->setGeometry(
        placeTerminalWindow(saved, currentScreens(), window->windowHandle()->frameMargins()));
    switch (saved.state) {
    case TerminalWindowLayout::State::Normal:
        window->show();
        break;
    case TerminalWindowLayout::State::Maximized:
        window->showMaximized();
        break;
    case TerminalWindowLayout::State::FullScreen:
        window->showFullScreen();
        break;
    }
}

} // namespace

TerminalWindows::TerminalWindows(WindowGroupStore& groups, SecureKeyboardEntry* secureEntry,
                                 QObject* parent)
    : QObject(parent), groups_(groups), secureEntry_(secureEntry) {}

TerminalWindow* TerminalWindows::open(const QString& workingDirectory, const QString& commandPath,
                                      const QString& profileId) {
    auto* window = new TerminalWindow(workingDirectory, commandPath, profileId, secureEntry_);
    add(window);
    window->show();
    window->raise();
    window->activateWindow();
    return window;
}

bool TerminalWindows::openGroup(const QString& id) {
    const WindowGroup* group = groups_.group(id);
    if (group == nullptr)
        return false;
    const TerminalArrangement arrangement = group->arrangement;
    openArrangement(arrangement);
    return !arrangement.windows.isEmpty();
}

void TerminalWindows::openArrangement(const TerminalArrangement& arrangement,
                                      const Prepare& prepare) {
    TerminalWindow* front = nullptr;
    for (qsizetype index = 0; index < arrangement.windows.size(); ++index) {
        const TerminalWindowLayout& saved = arrangement.windows.at(index);
        auto* window = new TerminalWindow(saved, secureEntry_);
        if (prepare)
            prepare(window, saved);
        add(window);
        showAt(window, saved);
        window->sizeHiddenPanes(); // Their shells start with it.
        if (front == nullptr || index == arrangement.front)
            front = window;
    }
    if (front != nullptr) {
        front->raise();
        front->activateWindow();
    }
}

void TerminalWindows::openPath(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir())
        open(info.absoluteFilePath());
    else if (info.isFile())
        open(info.absolutePath(), info.absoluteFilePath());
    else
        open(QDir::homePath());
}

void TerminalWindows::openAtLaunch() {
    if (windows().isEmpty() && !openGroup(groups_.startupId()))
        open(); // The default profile, in the folder it names.
}

QList<TerminalWindow*> TerminalWindows::windows() const {
    QList<TerminalWindow*> open;
    for (const QPointer<TerminalWindow>& window : windows_)
        if (!window.isNull() && window->isVisible()) // A closed one is deleted a little later.
            open.append(window);
    return open;
}

TerminalArrangement TerminalWindows::arrangement() const {
    TerminalArrangement arrangement;
    for (const TerminalWindow* window : windows()) {
        if (window->isActiveWindow())
            arrangement.front = static_cast<int>(arrangement.windows.size());
        arrangement.windows.append(window->savedLayout());
    }
    return arrangement;
}

void TerminalWindows::add(TerminalWindow* window) {
    windows_.removeIf([](const QPointer<TerminalWindow>& item) { return item.isNull(); });
    windows_.append(window);
    connect(window, &TerminalWindow::newWindowRequested, this,
            [this](const QString& workingDirectory, const QString& profileId) {
                open(workingDirectory, {}, profileId);
            });
    addMenu(window);
    emit opened(window);
}

void TerminalWindows::addMenu(TerminalWindow* window) {
    auto* menu = new QMenu(QStringLiteral("&Window"), window);
    menu->setObjectName(QStringLiteral("windowMenu"));
    const auto* help = window->findChild<QMenu*>(QStringLiteral("helpMenu"));
    window->menuBar()->insertMenu(help == nullptr ? nullptr : help->menuAction(), menu);

    connect(menu->addAction(QStringLiteral("Save Windows as Group…")), &QAction::triggered, this,
            [this, window] {
                const TerminalArrangement now = arrangement(); // Before the dialog takes the focus.
                window->activateWindow();
                askForGroupName(window, groups_, now);
            });
    QMenu* open = menu->addMenu(QStringLiteral("Open Window Group"));
    open->setObjectName(QStringLiteral("openGroupMenu"));
    const auto rebuild = [this, open] {
        open->clear();
        for (const WindowGroup& group : groups_.groups()) {
            QString name = group.name; // A menu reads & as the mark of an access key.
            QAction* action = open->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")));
            // Whatever the user called it, it is not the application's Quit or Settings.
            action->setMenuRole(QAction::NoRole);
            connect(action, &QAction::triggered, this, [this, id = group.id] { openGroup(id); });
        }
        if (open->isEmpty())
            open->addAction(QStringLiteral("No Window Groups"))->setEnabled(false);
    };
    rebuild();
    connect(&groups_, &WindowGroupStore::changed, open, rebuild);
    connect(menu->addAction(QStringLiteral("Edit Window Groups…")), &QAction::triggered, this,
            [this] { WindowGroupsWindow::showWindow(groups_); });
}

} // namespace faifocode
