// SPDX-License-Identifier: MPL-2.0
#include "TerminalMockWindow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoProfile.h"
#include "FaifoRecipes.h"
#include "FaifoToast.h"
#include "FaifoTokens.h"
#include "GroupMenu.h"
#include "InspectorWindow.h"
#include "MockProfiles.h"
#include "ProfilePreview.h"
#include "ProfilesWindow.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalLinkOpener.h"
#include "terminal/TerminalMarkMenus.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/CommandNoticeForm.h"
#include "terminal/notice/TerminalAttention.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QTabBar>
#include <QTabWidget>

#include <tuple>
#include <utility>

namespace {

// The tab strip's trailing area: the strip background and its bottom edge, so the actions sit
// on the strip instead of the page.
class TabActions final : public QWidget {
  public:
    using QWidget::QWidget;

  protected:
    void paintEvent(QPaintEvent*) override {
        const faifo::TabBarRecipe recipe =
            faifo::tabBarRecipe(faifo::Appearance::instance().theme());
        QPainter painter(this);
        painter.fillRect(rect(), recipe.background);
        painter.fillRect(QRect(0, height() - 1, width(), 1), recipe.border);
    }
};

faifo::IconButton* actionButton(const QString& code, const QString& label, QWidget* parent) {
    auto* button = new faifo::IconButton(faifo::Icons::icon(code), label, parent);
    button->setToolTip(label);
    return button;
}

const QStringList defaultParts{QStringLiteral("Program's title")};

bool choseParts(const QWidget* panes) {
    const QVariant saved = panes->property("titleParts");
    return saved.isValid() && saved.toStringList() != defaultParts;
}

} // namespace

TerminalMockWindow::TerminalMockWindow(QString workingDirectory, QWidget* parent)
    : QMainWindow(parent), tabs_(new QTabWidget(this)),
      workingDirectory_(QDir::cleanPath(workingDirectory.isEmpty() ? QDir::homePath()
                                                                   : std::move(workingDirectory))) {
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(480, 280);
    resize(920, 580);
    tabs_->setDocumentMode(true);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    // Titles arrive shortened. Qt would cut them again to a text box narrower than the kit's.
    tabs_->setElideMode(Qt::ElideNone);
    tabs_->tabBar()->setExpanding(false);
    setCentralWidget(tabs_);

    // The embedded panel's actions (core/src/terminal/TerminalPanel), beside the tabs.
    auto* actions = new TabActions(tabs_);
    auto* actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(4, 0, 6, 0);
    actionsLayout->setSpacing(2);
    auto* newTab = actionButton(QStringLiteral("plus"), QStringLiteral("New tab"), actions);
    auto* find =
        actionButton(QStringLiteral("search"), QStringLiteral("Find in terminal"), actions);
    auto* clear =
        actionButton(QStringLiteral("trash"), QStringLiteral("Clear terminal scrollback"), actions);
    auto* restart = actionButton(QStringLiteral("refresh"),
                                 QStringLiteral("Restart terminal session"), actions);
    for (QWidget* button : {static_cast<QWidget*>(newTab), static_cast<QWidget*>(find),
                            static_cast<QWidget*>(clear), static_cast<QWidget*>(restart)})
        actionsLayout->addWidget(button);
    // While Secure Keyboard Entry is on, a labelled lock sits before the actions and opens the
    // help.
    auto* secure =
        new faifo::Button(QStringLiteral("Secure"), faifo::ButtonVariant::Secondary, actions);
    secure->setControlSize(faifo::ControlSize::Small);
    secure->setIcon(faifo::Icons::icon(QStringLiteral("lock")));
    secure->setAccessibleName(QStringLiteral("Secure Keyboard Entry is on"));
    secure->setToolTip(QStringLiteral("Secure Keyboard Entry is on. Other apps cannot read "
                                      "what you type here or type into the terminal."));
    secure->setFocusPolicy(Qt::TabFocus);
    secure->hide();
    actionsLayout->insertWidget(0, secure);
    secureIndicator_ = secure;
    connect(secure, &QAbstractButton::clicked, this, &TerminalMockWindow::showSecureEntryHelp);
    // Only while a pane is zoomed: it says that others are hidden and brings them back.
    showAllPanes_ = new faifo::Button({}, faifo::ButtonVariant::Secondary, actions);
    showAllPanes_->setControlSize(faifo::ControlSize::Small);
    showAllPanes_->hide();
    actionsLayout->insertWidget(0, showAllPanes_);
    connect(showAllPanes_, &QAbstractButton::clicked, this,
            [this] { currentPanes()->setZoomed(false); });
    tabs_->setCornerWidget(actions, Qt::TopRightCorner);
    connect(newTab, &QAbstractButton::clicked, this, [this] { addTab(workingDirectory_); });
    connect(find, &QAbstractButton::clicked, this, [this] {
        if (faifocode::TerminalTab* tab = currentTab())
            tab->view()->openSearch();
    });
    connect(clear, &QAbstractButton::clicked, this, [this] {
        if (faifocode::TerminalTab* tab = currentTab())
            tab->view()->clearScrollback();
    });
    connect(restart, &QAbstractButton::clicked, this, [this] {
        if (faifocode::TerminalTab* tab = currentTab(); tab && !tab->restart())
            showStatus(QStringLiteral("Unable to restart the terminal session."));
    });

    createMenus();
    // The app's own badges; the mock only shows them, without system notifications.
    const auto panes = [](const QWidget* page) {
        return qobject_cast<const faifocode::TerminalPaneArea*>(page);
    };
    attention_ = new faifocode::TerminalAttention(
        tabs_,
        {[panes](const QWidget* page) { return panes(page)->panes(); },
         [panes](const QWidget* page) { return panes(page)->focusedPane(); },
         [](faifocode::TerminalTab*) {}},
        this);
    // Beside the button that brings the hidden panes back, which draws its icon in one colour.
    auto* hidden = new faifocode::AttentionBadge(faifocode::AttentionBadge::Place::Tab,
                                                 showAllPanes_->parentWidget());
    hidden->setObjectName(QStringLiteral("hiddenPanesBadge"));
    hidden->hide();
    qobject_cast<QBoxLayout*>(showAllPanes_->parentWidget()->layout())->insertWidget(0, hidden);
    connect(attention_, &faifocode::TerminalAttention::changed, this, [this, hidden] {
        hidden->setAttention(attention_->behindZoomedPane());
        hidden->setVisible(hidden->attention() != faifocode::Attention::None);
    });
    QMenu* tabMenu = createTabMenu();
    tabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tabs_->tabBar(), &QWidget::customContextMenuRequested, this,
            [this, tabMenu](const QPoint& position) {
                if (const int index = tabs_->tabBar()->tabAt(position); index >= 0) {
                    tabs_->setCurrentIndex(index);
                    tabMenu->popup(tabs_->tabBar()->mapToGlobal(position));
                }
            });
    connect(&MockProfiles::instance(), &MockProfiles::changed, this,
            &TerminalMockWindow::applyTheme);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            &TerminalMockWindow::applyTheme);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, actions,
            qOverload<>(&QWidget::update));
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &TerminalMockWindow::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        if (faifocode::TerminalTab* tab = currentTab()) {
            workingDirectory_ = tab->workingDirectory();
            tab->view()->setFocus(Qt::ShortcutFocusReason);
        }
        showTitles();
    });
    connect(tabs_->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](int index) {
        if (index < 0)
            addTab(workingDirectory_);
    });
}

void TerminalMockWindow::createMenus() {
    const auto add = [this](QMenu* menu, const QString& text, const QKeySequence& shortcut,
                            auto&& slot) {
        QAction* action = menu->addAction(text);
        action->setShortcut(shortcut);
        connect(action, &QAction::triggered, this, std::forward<decltype(slot)>(slot));
        return action;
    };
    const auto onView = [this](auto method) {
        return [this, method] {
            if (faifocode::TerminalTab* tab = currentTab())
                (tab->view()->*method)();
        };
    };

    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    // As in macOS Terminal: the shortcut opens the default profile, which the first entry names,
    // and the profiles follow in their Settings order.
    const auto openMenu = [&](const QString& title, const QKeySequence& shortcut, auto open) {
        QMenu* menu = file->addMenu(title);
        QAction* standard = add(menu, {}, shortcut, [open] { open(QString()); });
        const auto name = [standard, title] {
            const auto& profiles = MockProfiles::instance();
            standard->setText(QStringLiteral("%1 with Default Profile (%2)")
                                  .arg(title, profiles.profile(profiles.defaultId()).name));
        };
        name();
        connect(&MockProfiles::instance(), &MockProfiles::changed, standard, name);
        menu->addSeparator();
        listProfiles(menu, false, open);
        return menu;
    };
    openMenu(QStringLiteral("New Window"), QKeySequence::New, [this](const QString& profile) {
        emit newWindowRequested(workingDirectory_, profile);
    })->setObjectName(QStringLiteral("newWindowMenu"));
    openMenu(QStringLiteral("New Tab"), QKeySequence(QStringLiteral("Ctrl+T")),
             [this](const QString& profile) { addTab(workingDirectory_, {}, profile); })
        ->setObjectName(QStringLiteral("newTabMenu"));
    QMenu* worktrees = file->addMenu(QStringLiteral("New Tab in Worktree"));
    worktrees->setObjectName(QStringLiteral("newWorktreeTabMenu"));
    listWorktrees(worktrees);
    add(file, QStringLiteral("Open Folder in New Tab…"), QKeySequence(QStringLiteral("Ctrl+O")),
        [this] {
            const QString path = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Open Terminal in Folder"), workingDirectory_);
            if (!path.isEmpty())
                addTab(path);
        });
    file->addSeparator();
    // Closing the last pane closes its tab.
    add(file, QStringLiteral("Close Pane"), QKeySequence::Close, [this] { closePane(); });
    add(file, QStringLiteral("Close Tab"), QKeySequence(QStringLiteral("Ctrl+Alt+W")),
        [this] { closeTab(tabs_->currentIndex()); });
    add(file, QStringLiteral("Close Window"), QKeySequence(QStringLiteral("Ctrl+Shift+W")),
        [this] { close(); });
    QAction* settings = add(file, QStringLiteral("Settings…"), QKeySequence::Preferences,
                            [] { ProfilesWindow::showWindow(); });
    settings->setMenuRole(QAction::PreferencesRole);
    QAction* quit = add(file, QStringLiteral("Quit FaifoTerm"), QKeySequence::Quit,
                        [] { QApplication::closeAllWindows(); });
    quit->setMenuRole(QAction::QuitRole);
    quitAction_ = quit;
    secureAction_ = file->addAction(QStringLiteral("Secure Keyboard Entry"));
    secureAction_->setMenuRole(QAction::ApplicationSpecificRole);
    secureAction_->setCheckable(true);
    connect(secureAction_, &QAction::toggled, this, &TerminalMockWindow::setSecureKeyboardEntry);

    QMenu* edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    add(edit, QStringLiteral("Copy"), QKeySequence::Copy,
        onView(&faifocode::TerminalView::copySelection));
    add(edit, QStringLiteral("Paste"), QKeySequence::Paste,
        onView(&faifocode::TerminalView::pasteClipboard));
    add(edit, QStringLiteral("Select All"), QKeySequence::SelectAll,
        onView(&faifocode::TerminalView::selectAll));
    edit->addSeparator();
    add(edit, QStringLiteral("Find…"), QKeySequence::Find,
        onView(&faifocode::TerminalView::openSearch));
    edit->addSeparator();
    const auto currentView = [this] {
        faifocode::TerminalTab* tab = currentTab();
        return tab == nullptr ? nullptr : tab->view();
    };
    faifocode::addTerminalMarkMenus(edit, currentView, true);
    faifocode::addTerminalCommandMenu(edit, currentView);

    QMenu* shell = menuBar()->addMenu(QStringLiteral("&Shell"));
    add(shell, QStringLiteral("Restart Session"), QKeySequence(QStringLiteral("Ctrl+Shift+R")),
        [this] {
            if (faifocode::TerminalTab* tab = currentTab(); tab && !tab->restart())
                showStatus(QStringLiteral("Unable to restart the terminal session."));
        });
    add(shell, QStringLiteral("Clear Scrollback"), QKeySequence(QStringLiteral("Ctrl+K")),
        onView(&faifocode::TerminalView::clearScrollback));

    shell->addSeparator();
    QMenu* profiles = shell->addMenu(QStringLiteral("Profile"));
    profiles->setObjectName(QStringLiteral("tabProfileMenu"));
    add(profiles, QStringLiteral("Edit Profile…"), {}, [this] {
        if (const auto* tab = currentTab())
            ProfilesWindow::showWindow(tab->property("profileId").toString());
    });
    profiles->addSeparator();
    listProfiles(profiles, true, [this](const QString& profile) { setTabProfile(profile); });
    shell->addSeparator();
    QAction* inspector = add(shell, {}, QKeySequence(QStringLiteral("Ctrl+I")), [this] {
        if (inspector_ != nullptr && inspector_->isVisible())
            inspector_->close();
        else
            showInspector();
    });
    connect(shell, &QMenu::aboutToShow, inspector, [this, inspector] {
        inspector->setText(inspector_ != nullptr && inspector_->isVisible()
                               ? QStringLiteral("Hide Inspector")
                               : QStringLiteral("Show Inspector"));
    });
    inspector->setText(QStringLiteral("Show Inspector"));

    add(shell, QStringLiteral("Command Notifications…"), {},
        [this] { faifocode::showCommandNoticeSettings(this); });

    QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
    add(view, QStringLiteral("Split Right"), QKeySequence(QStringLiteral("Ctrl+D")),
        [this] { splitPane(Qt::Horizontal); });
    add(view, QStringLiteral("Split Down"), QKeySequence(QStringLiteral("Ctrl+Shift+D")),
        [this] { splitPane(Qt::Vertical); });
    QMenu* panes = view->addMenu(QStringLiteral("Select Pane"));
    using Direction = faifocode::TerminalPaneTree::Direction;
    for (const auto& [label, key, direction] :
         {std::tuple{QStringLiteral("Left"), Qt::Key_Left, Direction::Left},
          std::tuple{QStringLiteral("Right"), Qt::Key_Right, Direction::Right},
          std::tuple{QStringLiteral("Above"), Qt::Key_Up, Direction::Up},
          std::tuple{QStringLiteral("Below"), Qt::Key_Down, Direction::Down}})
        add(panes, label, QKeySequence(Qt::CTRL | Qt::ALT | key),
            [this, to = direction] { currentPanes()->focusNeighbour(to); });
    add(view, QStringLiteral("Zoom Pane"), QKeySequence(QStringLiteral("Ctrl+Shift+Return")),
        [this] { currentPanes()->setZoomed(!currentPanes()->isZoomed()); });
    view->addSeparator();
    QAction* next =
        add(view, QStringLiteral("Next Tab"), QKeySequence(QStringLiteral("Ctrl+Shift+]")),
            [this] { activateAdjacentTab(1); });
    next->setShortcuts(
        {QKeySequence(QStringLiteral("Ctrl+Shift+]")), QKeySequence(QStringLiteral("Ctrl+Tab"))});
    QAction* previous =
        add(view, QStringLiteral("Previous Tab"), QKeySequence(QStringLiteral("Ctrl+Shift+[")),
            [this] { activateAdjacentTab(-1); });
    previous->setShortcuts({QKeySequence(QStringLiteral("Ctrl+Shift+[")),
                            QKeySequence(QStringLiteral("Ctrl+Shift+Tab"))});
    view->addSeparator();
    add(view, QStringLiteral("Bigger Text"), QKeySequence::ZoomIn, [this] { changeFontSize(1); });
    add(view, QStringLiteral("Smaller Text"), QKeySequence::ZoomOut,
        [this] { changeFontSize(-1); });
    add(view, QStringLiteral("Actual Size"), QKeySequence(QStringLiteral("Ctrl+0")), [this] {
        zoomPixels_ = 0;
        applyTheme();
    });
    view->addSeparator();
    add(view, QStringLiteral("Enter Full Screen"), QKeySequence::FullScreen,
        [this] { isFullScreen() ? showNormal() : showFullScreen(); });
    QMenu* appearance = view->addMenu(QStringLiteral("Appearance"));
    auto* group = new QActionGroup(this);
    for (const auto& [label, mode] :
         {std::pair{QStringLiteral("System"), faifo::Appearance::Mode::System},
          std::pair{QStringLiteral("Light"), faifo::Appearance::Mode::Light},
          std::pair{QStringLiteral("Dark"), faifo::Appearance::Mode::Dark}}) {
        QAction* action = appearance->addAction(label);
        action->setCheckable(true);
        action->setChecked(faifo::Appearance::instance().mode() == mode);
        group->addAction(action);
        connect(action, &QAction::triggered, this,
                [mode] { faifo::Appearance::instance().setMode(mode); });
    }

    addGroupMenu(menuBar(), this);
    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    QAction* secureHelp = help->addAction(QStringLiteral("About Secure Keyboard Entry"));
    secureHelp->setMenuRole(QAction::NoRole);
    connect(secureHelp, &QAction::triggered, this, &TerminalMockWindow::showSecureEntryHelp);
    QAction* about = help->addAction(QStringLiteral("About FaifoTerm"));
    about->setMenuRole(QAction::AboutRole);
    aboutAction_ = about;
    connect(about, &QAction::triggered, this, [this] {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("About FaifoTerm"));
        box.setIconPixmap(windowIcon().pixmap(64, 64));
        box.setText(QStringLiteral("FaifoTerm %1").arg(QCoreApplication::applicationVersion()));
        box.setInformativeText(QStringLiteral("A lightweight native terminal for macOS."));
        box.exec();
    });
}

template <typename Chosen>
void TerminalMockWindow::listProfiles(QMenu* menu, const bool markCurrent, Chosen chosen) {
    auto* group = new QActionGroup(menu);
    const auto rebuild = [this, menu, group, markCurrent, chosen] {
        qDeleteAll(group->actions());
        const auto* tab = currentTab();
        const QString current =
            tab == nullptr
                ? QString()
                : MockProfiles::instance().profile(tab->property("profileId").toString()).id;
        for (const MockProfile& profile : MockProfiles::instance().all()) {
            QAction* action = menu->addAction(profile.name);
            group->addAction(action);
            action->setCheckable(markCurrent);
            action->setChecked(markCurrent && profile.id == current);
            connect(action, &QAction::triggered, this, [chosen, id = profile.id] { chosen(id); });
        }
    };
    rebuild();
    connect(&MockProfiles::instance(), &MockProfiles::changed, menu, rebuild);
    if (markCurrent)
        connect(menu, &QMenu::aboutToShow, menu, rebuild);
}

// The current repository's checkouts, named as their tabs would be. The current one is checked;
// choosing it opens a second tab there.
void TerminalMockWindow::listWorktrees(QMenu* menu) {
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        menu->clear();
        const QString current = tabs_->currentWidget()->property("locationPath").toString();
        for (const MockLocation& location : mock_locations::worktrees()) {
            QAction* action = menu->addAction(mock_locations::checkoutText(location));
            action->setToolTip(location.path);
            action->setCheckable(true);
            action->setChecked(location.path == current);
            connect(action, &QAction::triggered, this, [this, location] {
                addTab(workingDirectory_);
                showLocation(location);
            });
        }
    });
}

QMenu* TerminalMockWindow::createTabMenu() {
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("tabMenu"));
    QMenu* worktrees = menu->addMenu(QStringLiteral("New Tab in Worktree"));
    worktrees->setObjectName(QStringLiteral("tabWorktreeMenu"));
    listWorktrees(worktrees);
    menu->addSeparator();
    menu->addAction(QStringLiteral("Copy Path"), this, [this] {
        QApplication::clipboard()->setText(
            tabs_->currentWidget()->property("locationPath").toString());
    });
    // "Reveal in File Manager" on Linux. The mock's folders do not exist, so it only says so.
    menu->addAction(QStringLiteral("Reveal in Finder"), this,
                    [this] { showStatus(QStringLiteral("The mock's folders are made up.")); });
    menu->addSeparator();
    menu->addAction(QStringLiteral("Close Tab"), this, [this] { closeTab(tabs_->currentIndex()); });
    return menu;
}

void TerminalMockWindow::showLocation(const MockLocation& location) {
    const int index = tabs_->count() - 1;
    QWidget* panes = tabs_->widget(index);
    panes->setProperty("locationPath", location.path);
    panes->setProperty("locationText", mock_locations::tabText(location));
    panes->setProperty("locationDirty", location.dirty);
    if (!location.customTitle.isEmpty())
        panes->setProperty("customTitle", location.customTitle);
    showTitles();
    tabs_->setTabToolTip(index, mock_locations::toolTip(location));
}

faifocode::TerminalTab* TerminalMockWindow::createPane(const faifocode::TerminalPaneSpec& spec,
                                                       QWidget* parent) {
    auto* pane =
        new faifocode::TerminalTab(spec.directory, std::exchange(nextCommand_, {}), parent);
    // The id, not the name or position: renaming or reordering keeps the pane's profile.
    const MockProfile profile = MockProfiles::instance().profile(spec.profileId);
    pane->setProperty("profileId", profile.id);
    pane->applyColorScheme(profileScheme(profile));
    applyTypography(pane);
    attention_->watch(pane);
    connect(pane, &faifocode::TerminalTab::titleChanged, this, &TerminalMockWindow::showTitles);
    connect(pane, &faifocode::TerminalTab::statusMessageRequested, this,
            &TerminalMockWindow::showStatus);
    connect(pane, &faifocode::TerminalTab::fileLinkActivated, this, [this](const QString& path) {
        if (const QString problem = faifocode::openTerminalFile(path); !problem.isEmpty())
            showStatus(problem);
    });
    return pane;
}

void TerminalMockWindow::addTab(const QString& workingDirectory, const QString& commandPath,
                                const QString& profileId) {
    nextCommand_ = commandPath;
    auto* panes = new faifocode::TerminalPaneArea(
        {[this](const auto& spec, QWidget* parent) { return createPane(spec, parent); },
         [](const faifocode::TerminalTab& pane) {
             return faifocode::TerminalPaneSpec{pane.workingDirectory(),
                                                pane.property("profileId").toString()};
         }},
        faifocode::TerminalPaneSpec{workingDirectory, profileId}, tabs_);
    connect(panes, &faifocode::TerminalPaneArea::focusedPaneChanged, this,
            &TerminalMockWindow::showTitles);
    connect(panes, &faifocode::TerminalPaneArea::focusedPaneChanged, attention_,
            &faifocode::TerminalAttention::refresh);
    connect(panes, &faifocode::TerminalPaneArea::arrangementChanged, attention_,
            &faifocode::TerminalAttention::refresh);
    connect(panes, &faifocode::TerminalPaneArea::arrangementChanged, this,
            &TerminalMockWindow::showTitles);
    tabs_->setCurrentIndex(tabs_->addTab(panes, panes->focusedPane()->title()));
    workingDirectory_ = panes->focusedPane()->workingDirectory();
    panes->start();
    showTitles();
}

void TerminalMockWindow::splitPane(const Qt::Orientation orientation, const QString& commandPath) {
    nextCommand_ = commandPath;
    if (currentPanes() != nullptr && currentPanes()->split(orientation) == nullptr)
        showStatus(QStringLiteral("There is no room for another pane."));
    nextCommand_.clear();
}

void TerminalMockWindow::showSampleAttention() {
    int sample = 0;
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* panes = qobject_cast<faifocode::TerminalPaneArea*>(tabs_->widget(index));
        for (faifocode::TerminalTab* pane : panes->panes()) {
            if (pane == currentTab())
                continue;
            const int kind = sample++ % 3;
            if (kind == 2) {
                emit pane->bellRequested();
                continue;
            }
            faifocode::TerminalCommand command;
            command.exitCode = kind == 0 ? 2 : 0;
            command.finishedAt = QDateTime::currentDateTimeUtc();
            command.startedAt = command.finishedAt.addSecs(-7200);
            emit pane->commandFinished(command);
        }
    }
}

faifocode::TerminalPaneArea* TerminalMockWindow::currentPanes() const {
    return qobject_cast<faifocode::TerminalPaneArea*>(tabs_->currentWidget());
}

faifocode::TerminalTab* TerminalMockWindow::currentTab() const {
    const auto* panes = currentPanes();
    return panes == nullptr ? nullptr : panes->focusedPane();
}

void TerminalMockWindow::closePane() {
    if (auto* panes = currentPanes(); panes != nullptr && !panes->closePane(panes->focusedPane()))
        closeTab(tabs_->currentIndex());
}

void TerminalMockWindow::closeTab(int index) {
    if (index < 0 || index >= tabs_->count())
        return;
    QWidget* tab = tabs_->widget(index);
    tabs_->removeTab(index);
    delete tab;
    if (tabs_->count() == 0)
        close();
}

void TerminalMockWindow::activateAdjacentTab(int delta) {
    if (tabs_->count() > 1)
        tabs_->setCurrentIndex((tabs_->currentIndex() + delta + tabs_->count()) % tabs_->count());
}

void TerminalMockWindow::changeFontSize(int delta) {
    zoomPixels_ = qBound(-4, zoomPixels_ + delta, 14);
    applyTheme();
    if (const auto* tab = currentTab())
        showStatus(QStringLiteral("Text size %1 px").arg(tab->view()->font().pixelSize()));
}

void TerminalMockWindow::applyTheme() {
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* panes = qobject_cast<faifocode::TerminalPaneArea*>(tabs_->widget(index));
        for (faifocode::TerminalTab* pane : panes->panes()) {
            pane->applyColorScheme(profileScheme(
                MockProfiles::instance().profile(pane->property("profileId").toString())));
            applyTypography(pane);
        }
    }
}

// The profile's family and size, with Bigger Text on top. The shipped view draws a blinking block
// cursor only, so the profile's cursor shows in the Settings preview.
void TerminalMockWindow::applyTypography(faifocode::TerminalTab* tab) const {
    const MockProfile profile =
        MockProfiles::instance().profile(tab->property("profileId").toString());
    const int size = qBound(8, profile.fontSizePixels + zoomPixels_, 62);
    tab->setTypography(
        size, qRound(size * double(profile.lineHeightPixels) / profile.fontSizePixels),
        profile.fontFamily.isEmpty() ? faifo::Profile::current().monoFamily() : profile.fontFamily);
}

void TerminalMockWindow::showStatus(const QString& message) {
    faifo::Toast::showMessage(this, message);
}

// A title the user set replaces the one a program sets; the chosen parts follow it. Until the user
// chooses either, a repository names its tab.
QString TerminalMockWindow::titleOf(const faifocode::TerminalPaneArea* panes,
                                    const bool custom) const {
    const faifocode::TerminalTab* tab = panes->focusedPane();
    const QString own = custom ? panes->property("customTitle").toString() : QString();
    if (const QString location = panes->property("locationText").toString();
        !location.isEmpty() && own.isEmpty() && !choseParts(panes))
        return location;
    const QVariant saved = panes->property("titleParts");
    const QStringList chosen = saved.isValid() ? saved.toStringList() : defaultParts;
    QStringList shown;
    if (!own.isEmpty())
        shown.append(own);
    else if (chosen.contains(QStringLiteral("Program's title")))
        shown.append(tab->title());
    if (chosen.contains(QStringLiteral("Working folder")))
        shown.append(QFileInfo(tab->workingDirectory()).fileName());
    if (chosen.contains(QStringLiteral("Active process")) ||
        chosen.contains(QStringLiteral("Arguments")))
        shown.append(chosen.contains(QStringLiteral("Arguments")) ? QStringLiteral("npm run dev")
                                                                  : QStringLiteral("npm"));
    if (chosen.contains(QStringLiteral("Dimensions")))
        shown.append(QStringLiteral("120 × 32"));
    return shown.isEmpty() ? tab->title() : shown.join(QStringLiteral(" — "));
}

void TerminalMockWindow::setSecureKeyboardEntry(bool on) {
    secureAction_->setChecked(on);
    secureIndicator_->setVisible(on);
}

QMenu* TerminalMockWindow::applicationMenuPreview() {
    auto* menu = new QMenu(this);
    menu->addAction(aboutAction_);
    menu->addSeparator();
    menu->addAction(secureAction_);
    menu->addSeparator();
    menu->addAction(quitAction_);
    return menu;
}

void TerminalMockWindow::showSecureEntryHelp() {
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Secure Keyboard Entry"));
    box.setText(QStringLiteral("Secure Keyboard Entry"));
    box.setInformativeText(QStringLiteral(
        "While it is on and a terminal window is active, other apps cannot read what you "
        "type.\n\n"
        "Screen-control and text-expansion tools cannot type into the terminal while it is on. "
        "Input methods that watch the keyboard, instead of being a macOS input source, may stop "
        "working too.\n\n"
        "Turn it on or off with Secure Keyboard Entry in the FaifoTerm menu."));
    box.exec();
}

// A tab and its window are named after the focused pane.
void TerminalMockWindow::showTitles() {
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto* panes = qobject_cast<faifocode::TerminalPaneArea*>(tabs_->widget(index));
        const QString title = titleOf(panes);
        if (panes->property("locationPath").isValid()) {
            // Its tooltip keeps the location, also when the user names the tab.
            const bool named =
                choseParts(panes) || !panes->property("customTitle").toString().isEmpty();
            tabs_->setTabText(index, title);
            tabs_->setTabIcon(index, !named && panes->property("locationDirty").toBool()
                                         ? faifo::Icons::icon(QStringLiteral("dot"))
                                         : QIcon());
            continue;
        }
        tabs_->setTabText(index, title.left(32));
        tabs_->setTabToolTip(index, title);
    }
    const auto* panes = currentPanes();
    showAllPanes_->setVisible(panes != nullptr && panes->isZoomed());
    if (panes != nullptr)
        showAllPanes_->setText(QStringLiteral("Show all %1 panes").arg(panes->panes().size()));
    setWindowTitle(!customTitle_.isEmpty() ? customTitle_
                   : panes                 ? QStringLiteral("%1 — FaifoTerm").arg(titleOf(panes))
                                           : QStringLiteral("FaifoTerm"));
    if (inspector_ != nullptr && inspector_->isVisible())
        inspector_->showTab();
}

MockTabDetails TerminalMockWindow::currentTabDetails() const {
    const faifocode::TerminalTab* tab = currentTab();
    if (tab == nullptr)
        return {};
    const faifocode::TerminalPaneArea* panes = currentPanes();
    const QVariant parts = panes->property("titleParts");
    return {panes->property("customTitle").toString(),
            titleOf(panes, false),
            customTitle_,
            parts.isValid() ? parts.toStringList() : defaultParts,
            QStringLiteral("120 columns × 32 rows"),
            MockProfiles::instance().profile(tab->property("profileId").toString()).id};
}

void TerminalMockWindow::setTabTitle(const QString& title) {
    if (auto* panes = currentPanes())
        panes->setProperty("customTitle", title.simplified());
    showTitles();
}

void TerminalMockWindow::setCustomTitle(const QString& title) {
    customTitle_ = title.simplified();
    showTitles();
}

void TerminalMockWindow::setTitleParts(const QStringList& parts) {
    if (auto* panes = currentPanes())
        panes->setProperty("titleParts", parts);
    showTitles();
}

void TerminalMockWindow::setTabProfile(const QString& profileId) {
    if (auto* tab = currentTab())
        tab->setProperty("profileId", profileId);
    applyTheme();
}

InspectorWindow* TerminalMockWindow::showInspector() {
    if (inspector_ == nullptr)
        inspector_ = new InspectorWindow(this);
    inspector_->showTab();
    inspector_->move(frameGeometry().topRight() + QPoint(12, 0));
    inspector_->show();
    return inspector_;
}
