#include "terminal_app/TerminalWindow.h"

#include "terminal/PasteSettingsForm.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalMarkMenus.h"
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/CommandNoticeForm.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TabLabel.h"
#include "terminal_app/TabLocations.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/WorktreeMenu.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/settings/ProfilesWindow.h"
#include "ui/MessageDialog.h"
#include "ui/Theme.h"
#include "ui/theme/ThemeSchemeController.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>

#include <tuple>
#include <utility>

namespace faifocode {
namespace {

// The Settings window has no menu bar of its own, so macOS keeps a terminal window's while it is
// active. Command+W then closes Settings, not a tab behind it.
bool closeOtherActiveWindow(const QWidget* window) {
    QWidget* active = QApplication::activeWindow();
    if (active == nullptr || active == window)
        return false;
    active->close();
    return true;
}

} // namespace

void TerminalWindow::createMenus() {
    const auto add = [this](QMenu* menu, const QString& text, const QKeySequence& shortcut,
                            auto&& slot) {
        QAction* action = menu->addAction(text);
        action->setShortcut(shortcut);
        connect(action, &QAction::triggered, this, std::forward<decltype(slot)>(slot));
        return action;
    };
    const auto onView = [this](auto method) {
        return [this, method] {
            if (TerminalTab* tab = currentTab()) {
                (tab->view()->*method)();
            }
        };
    };

    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    // As in macOS Terminal: the shortcut opens the default profile, which the first entry names,
    // and the profiles follow in their Settings order.
    const auto addOpenMenu = [&](const QString& title, const QString& name,
                                 const QKeySequence& shortcut,
                                 const std::function<void(const QString&)>& open) {
        QMenu* menu = fileMenu->addMenu(title);
        menu->setObjectName(name + QStringLiteral("Menu"));
        QAction* action = add(menu, {}, shortcut, [open] { open(QString()); });
        action->setObjectName(name + QStringLiteral("Action"));
        const auto showDefault = [action, title] {
            action->setText(
                QStringLiteral("%1 with Default Profile (%2)")
                    .arg(title, menuEscaped(TerminalProfileStore::shared().defaultProfile().name)));
        };
        showDefault();
        connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, action,
                showDefault);
        menu->addSeparator();
        listProfiles(menu, false, open);
    };
    addOpenMenu(QStringLiteral("New Window"), QStringLiteral("newWindow"), QKeySequence::New,
                [this](const QString& profileId) {
                    const auto& profile = TerminalProfileStore::shared().profile(profileId);
                    emit newWindowRequested(profile.directoryFor(workingDirectory_), profile.id);
                });
    addOpenMenu(QStringLiteral("New Tab"), QStringLiteral("newTab"),
                QKeySequence(QStringLiteral("Ctrl+T")),
                [this](const QString& profileId) { openTab(profileId); });
    addWorktreeMenu(fileMenu, QStringLiteral("newWorktreeTabMenu"));
    add(fileMenu, QStringLiteral("Open Folder in New Tab…"), QKeySequence(QStringLiteral("Ctrl+O")),
        [this] {
            const QString path = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Open Terminal in Folder"), workingDirectory_);
            if (!path.isEmpty()) {
                addTab(path);
            }
        });
    fileMenu->addSeparator();
    // Closing the last pane closes its tab, so Command+W still closes a tab that is not split.
    add(fileMenu, QStringLiteral("Close Pane"), QKeySequence::Close, [this] {
        if (!closeOtherActiveWindow(this))
            closePane(currentTab());
    });
    add(fileMenu, QStringLiteral("Close Tab"), QKeySequence(QStringLiteral("Ctrl+Alt+W")), [this] {
        if (!closeOtherActiveWindow(this))
            closeTab(tabs_->currentIndex());
    });
    addCloseTabsActions(fileMenu);
    add(fileMenu, QStringLiteral("Close Window"), QKeySequence(QStringLiteral("Ctrl+Shift+W")),
        [this] {
            if (!closeOtherActiveWindow(this))
                close();
        });
    QAction* settingsAction = add(fileMenu, QStringLiteral("Settings…"), QKeySequence::Preferences,
                                  [] { ProfilesWindow::showWindow(); });
    settingsAction->setObjectName(QStringLiteral("settingsAction"));
    settingsAction->setMenuRole(QAction::PreferencesRole);
    QAction* quitAction = add(fileMenu, QStringLiteral("Quit FaifoTerm"), QKeySequence::Quit,
                              [] { QCoreApplication::quit(); });
    quitAction->setMenuRole(QAction::QuitRole);
    if (secureEntry_ != nullptr) {
        // macOS shows it in the application menu, where Terminal has it.
        QAction* secure = fileMenu->addAction(QStringLiteral("Secure Keyboard Entry"));
        secure->setObjectName(QStringLiteral("terminalSecureKeyboardEntry"));
        secure->setMenuRole(QAction::ApplicationSpecificRole);
        secure->setCheckable(true);
        secure->setChecked(secureEntry_->isOn());
        connect(secure, &QAction::triggered, secureEntry_, &SecureKeyboardEntry::setOn);
        connect(secureEntry_, &SecureKeyboardEntry::changed, secure,
                [this, secure] { secure->setChecked(secureEntry_->isOn()); });
    }

    QMenu* editMenu = menuBar()->addMenu(QStringLiteral("&Edit"));
    add(editMenu, QStringLiteral("Copy"), QKeySequence::Copy, onView(&TerminalView::copySelection));
    add(editMenu, QStringLiteral("Paste"), QKeySequence::Paste,
        onView(&TerminalView::pasteClipboard));
    add(editMenu, QStringLiteral("Paste Settings…"), {}, [this] { showPasteSettings(this); });
    add(editMenu, QStringLiteral("Select All"), QKeySequence::SelectAll,
        onView(&TerminalView::selectAll));
    editMenu->addSeparator();
    add(editMenu, QStringLiteral("Find…"), QKeySequence::Find, onView(&TerminalView::openSearch));
    editMenu->addSeparator();
    const auto currentView = [this] {
        const TerminalTab* tab = currentTab();
        return tab == nullptr ? nullptr : tab->view();
    };
    addTerminalMarkMenus(editMenu, currentView, true);
    addTerminalCommandMenu(editMenu, currentView);

    QMenu* shellMenu = menuBar()->addMenu(QStringLiteral("&Shell"));
    add(shellMenu, QStringLiteral("Restart Session"), QKeySequence(QStringLiteral("Ctrl+Shift+R")),
        [this] { restartSession(); });
    add(shellMenu, QStringLiteral("Clear Scrollback"), QKeySequence(QStringLiteral("Ctrl+K")),
        onView(&TerminalView::clearScrollback));
    shellMenu->addSeparator();
    QMenu* profileMenu = shellMenu->addMenu(QStringLiteral("Profile"));
    profileMenu->setObjectName(QStringLiteral("tabProfileMenu"));
    add(profileMenu, QStringLiteral("Edit Profile…"), {}, [this] {
        if (const TerminalTab* tab = currentTab())
            ProfilesWindow::showWindow(tab->profileId());
    });
    profileMenu->addSeparator();
    listProfiles(profileMenu, true, [this](const QString& profileId) {
        if (TerminalTab* tab = currentTab())
            setTabProfile(tab, profileId);
    });
    add(shellMenu, QStringLiteral("Command Notifications…"), {},
        [this] { showCommandNoticeSettings(this); });

    shellMenu->addSeparator();
    QAction* inspectorAction =
        add(shellMenu, QStringLiteral("Show Inspector"), QKeySequence(QStringLiteral("Ctrl+I")),
            [this] { toggleInspector(); });
    inspectorAction->setObjectName(QStringLiteral("inspectorAction"));
    connect(shellMenu, &QMenu::aboutToShow, inspectorAction, [this, inspectorAction] {
        inspectorAction->setText(inspectorVisible() ? QStringLiteral("Hide Inspector")
                                                    : QStringLiteral("Show Inspector"));
    });

    QMenu* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    createPaneMenu(viewMenu);
    viewMenu->addSeparator();
    QAction* nextTabAction = add(viewMenu, QStringLiteral("Next Tab"), QKeySequence(),
                                 [this] { activateAdjacentTab(1); });
    nextTabAction->setShortcuts(
        {QKeySequence(QStringLiteral("Ctrl+Shift+]")), QKeySequence(QStringLiteral("Ctrl+Tab"))});
    QAction* previousTabAction = add(viewMenu, QStringLiteral("Previous Tab"), QKeySequence(),
                                     [this] { activateAdjacentTab(-1); });
    previousTabAction->setShortcuts({QKeySequence(QStringLiteral("Ctrl+Shift+[")),
                                     QKeySequence(QStringLiteral("Ctrl+Shift+Tab"))});
    viewMenu->addSeparator();
    add(viewMenu, QStringLiteral("Bigger Text"), QKeySequence::ZoomIn,
        [this] { changeFontSize(1); });
    add(viewMenu, QStringLiteral("Smaller Text"), QKeySequence::ZoomOut,
        [this] { changeFontSize(-1); });
    add(viewMenu, QStringLiteral("Actual Size"), QKeySequence(QStringLiteral("Ctrl+0")), [this] {
        zoomPixels_ = 0;
        applyProfiles();
    });
    viewMenu->addSeparator();
    add(viewMenu, QStringLiteral("Enter Full Screen"), QKeySequence::FullScreen,
        [this] { isFullScreen() ? showNormal() : showFullScreen(); });

    QMenu* zoomMenu = viewMenu->addMenu(QStringLiteral("Interface Zoom"));
    auto* zoomGroup = new QActionGroup(this);
    zoomGroup->setExclusive(true);
    for (int percent : {75, 100, 125, 150, 200}) {
        QAction* zoom = zoomMenu->addAction(QStringLiteral("%1%").arg(percent));
        zoom->setObjectName(QStringLiteral("terminalInterfaceZoom%1").arg(percent));
        zoom->setCheckable(true);
        zoomGroup->addAction(zoom);
        const qreal factor = percent / 100.0;
        const auto synchronize = [zoom, factor] {
            zoom->setChecked(qFuzzyCompare(faifo::Appearance::instance().zoom(), factor));
        };
        synchronize();
        connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, zoom, synchronize);
        connect(zoom, &QAction::triggered, this, [factor] {
            QSettings().setValue(QLatin1StringView(terminalInterfaceZoomKey), factor);
            faifo::Appearance::instance().setZoom(factor);
        });
    }

    QMenu* appearanceMenu = viewMenu->addMenu(QStringLiteral("Appearance"));
    auto* appearanceGroup = new QActionGroup(this);
    appearanceGroup->setExclusive(true);
    for (const auto& [name, mode] : terminalAppearanceModes) {
        QString label = QString::fromLatin1(name);
        label[0] = label[0].toUpper();
        QAction* action = appearanceMenu->addAction(label);
        action->setCheckable(true);
        const auto refreshMode = [action, mode] {
            const auto selected = terminalSchemes()->mode();
            action->setChecked(
                selected == ThemeManager::Mode::System ? mode == faifo::Appearance::Mode::System
                : selected == ThemeManager::Mode::Dark ? mode == faifo::Appearance::Mode::Dark
                                                       : mode == faifo::Appearance::Mode::Light);
        };
        refreshMode();
        connect(terminalSchemes(), &ThemeSchemeController::applied, action, refreshMode);
        appearanceGroup->addAction(action);
        connect(action, &QAction::triggered, this, [name, mode] {
            auto wanted = terminalSchemes()->selection();
            wanted.followSystem = mode == faifo::Appearance::Mode::System;
            if (!wanted.followSystem)
                wanted.schemeId = mode == faifo::Appearance::Mode::Dark
                                      ? QStringLiteral("builtin-dark")
                                      : QStringLiteral("builtin-light");
            if (terminalSchemes()->commit(wanted))
                QSettings().setValue(QLatin1StringView(terminalAppearanceKey),
                                     QLatin1StringView(name));
        });
    }

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
    helpMenu->setObjectName(QStringLiteral("helpMenu")); // The Window menu goes before it.
    if (secureEntry_ != nullptr) {
        QAction* secureHelp = helpMenu->addAction(QStringLiteral("About Secure Keyboard Entry"));
        secureHelp->setObjectName(QStringLiteral("terminalSecureKeyboardEntryHelp"));
        // Without a role macOS would take "About …" for the application's own About item.
        secureHelp->setMenuRole(QAction::NoRole);
        connect(secureHelp, &QAction::triggered, this, &TerminalWindow::showSecureEntryHelp);
    }
    QAction* aboutAction = helpMenu->addAction(QStringLiteral("About FaifoTerm"));
    aboutAction->setMenuRole(QAction::AboutRole);
    connect(aboutAction, &QAction::triggered, this, [this] {
        message_dialog::information(
            this, QStringLiteral("About FaifoTerm"),
            QStringLiteral("FaifoTerm %1\n\nA lightweight native terminal for macOS.\n\n"
                           "Icons: Porto Faifo Symbols, SIL Open Font License 1.1.")
                .arg(QCoreApplication::applicationVersion()));
    });
}

void TerminalWindow::addWorktreeMenu(QMenu* parent, const QString& name) {
    auto* menu = new WorktreeMenu(
        TabLocations::sharedReader(),
        [this] { return locations_->directory(tabs_->currentWidget()); }, parent);
    menu->setObjectName(name);
    parent->addMenu(menu);
    connect(menu, &WorktreeMenu::worktreeChosen, this,
            [this](const QString& path) { addTab(path); });
}

void TerminalWindow::createTabMenu() {
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("tabMenu"));
    addWorktreeMenu(menu, QStringLiteral("tabWorktreeMenu"));
    menu->addSeparator();
    const auto directory = [this] { return locations_->directory(tabs_->currentWidget()); };
    QAction* copy = menu->addAction(QStringLiteral("Copy Path"), this, [directory] {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(directory()));
    });
    QAction* reveal =
        menu->addAction(revealActionText(), this, [directory] { revealFolder(directory()); });
    connect(menu, &QMenu::aboutToShow, this, [copy, reveal, directory] {
        const bool known = !directory().isEmpty();
        copy->setEnabled(known);
        reveal->setEnabled(known);
    });
    menu->addSeparator();
    menu->addAction(QStringLiteral("Close Tab"), this, [this] { closeTab(tabs_->currentIndex()); });
    addCloseTabsActions(menu);

    QTabBar* bar = tabs_->tabBar();
    bar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bar, &QWidget::customContextMenuRequested, this, [this, bar, menu](const QPoint& at) {
        // The menu acts on the tab under the pointer, so that tab comes to the front first.
        const int index = bar->tabAt(at);
        if (index < 0)
            return;
        tabs_->setCurrentIndex(index);
        menu->popup(bar->mapToGlobal(at));
    });
}

void TerminalWindow::showSecureEntryHelp() {
    message_dialog::information(
        this, QStringLiteral("Secure Keyboard Entry"),
        QStringLiteral(
            "While it is on and a terminal window is active, other apps cannot read what you "
            "type.\n\n"
            "Screen-control and text-expansion tools cannot type into the terminal while it is "
            "on. Input methods that watch the keyboard, instead of being a macOS input source, "
            "may stop working too.\n\n"
            "It does not stop AppleScript: apps you allow to control FaifoTerm, under Automation "
            "in the Privacy & Security settings, can still read it and run commands.\n\n"
            "Turn it on or off with Secure Keyboard Entry in the FaifoTerm menu."));
}

void TerminalWindow::createPaneMenu(QMenu* viewMenu) {
    const auto add = [this](QMenu* menu, const QString& text, const QString& shortcut,
                            auto&& slot) {
        QAction* action = menu->addAction(text);
        action->setShortcut(QKeySequence(shortcut));
        connect(action, &QAction::triggered, this, std::forward<decltype(slot)>(slot));
    };
    add(viewMenu, QStringLiteral("Split Right"), QStringLiteral("Ctrl+D"),
        [this] { splitPane(Qt::Horizontal); });
    add(viewMenu, QStringLiteral("Split Down"), QStringLiteral("Ctrl+Shift+D"),
        [this] { splitPane(Qt::Vertical); });
    QMenu* selectMenu = viewMenu->addMenu(QStringLiteral("Select Pane"));
    using Direction = TerminalPaneTree::Direction;
    for (const auto& [text, shortcut, direction] :
         {std::tuple{QStringLiteral("Left"), QStringLiteral("Ctrl+Alt+Left"), Direction::Left},
          std::tuple{QStringLiteral("Right"), QStringLiteral("Ctrl+Alt+Right"), Direction::Right},
          std::tuple{QStringLiteral("Above"), QStringLiteral("Ctrl+Alt+Up"), Direction::Up},
          std::tuple{QStringLiteral("Below"), QStringLiteral("Ctrl+Alt+Down"), Direction::Down}}) {
        add(selectMenu, text, shortcut, [this, to = direction] {
            if (TerminalPaneArea* panes = currentPanes())
                panes->focusNeighbour(to);
        });
    }
    add(viewMenu, QStringLiteral("Zoom Pane"), QStringLiteral("Ctrl+Shift+Return"), [this] {
        if (TerminalPaneArea* panes = currentPanes())
            panes->setZoomed(!panes->isZoomed());
    });
}

void TerminalWindow::listProfiles(QMenu* menu, const bool markCurrent,
                                  const std::function<void(const QString&)>& chosen) {
    auto* group = new QActionGroup(menu);
    const auto rebuild = [this, menu, group, markCurrent, chosen] {
        qDeleteAll(group->actions());
        const auto& store = TerminalProfileStore::shared();
        const TerminalTab* tab = markCurrent ? currentTab() : nullptr;
        const QString current = tab == nullptr ? QString() : store.profile(tab->profileId()).id;
        for (const TerminalProfile& profile : store.profiles()) {
            QAction* action = menu->addAction(menuEscaped(profile.name));
            action->setData(profile.id);
            group->addAction(action);
            action->setCheckable(markCurrent);
            action->setChecked(markCurrent && profile.id == current);
            connect(action, &QAction::triggered, this, [chosen, id = profile.id] { chosen(id); });
        }
    };
    rebuild();
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, menu, rebuild);
    if (markCurrent)
        connect(menu, &QMenu::aboutToShow, menu, rebuild);
}

} // namespace faifocode
