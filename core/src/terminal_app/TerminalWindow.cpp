#include "terminal_app/TerminalWindow.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "ui/theme/ThemeSchemeController.h"

#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "ui/MessageDialog.h"
#include "ui/Theme.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoProfile.h"
#include "FaifoRecipes.h"
#include "FaifoToast.h"
#include "FaifoTokens.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>

#include <array>
#include <utility>

namespace faifocode {

namespace {

constexpr auto appearanceKey = "appearance/theme";
constexpr auto fontFamilyKey = "terminal/fontFamily";
constexpr auto interfaceZoomKey = "appearance/interfaceZoom";

// The names ThemeManager saved, so an existing preference survives the move to the kit.
constexpr std::array<std::pair<const char*, faifo::Appearance::Mode>, 3> appearanceModes{{
    {"system", faifo::Appearance::Mode::System},
    {"light", faifo::Appearance::Mode::Light},
    {"dark", faifo::Appearance::Mode::Dark},
}};

ThemeSchemeController* terminalSchemes() {
    if (auto* existing = qApp->findChild<ThemeSchemeController*>(QStringLiteral("terminalSchemes"),
                                                                 Qt::FindDirectChildrenOnly))
        return existing;
    auto* controller = new ThemeSchemeController(
        {},
        QSettings().value(QLatin1StringView(appearanceKey), QStringLiteral("system")).toString(),
        qApp);
    controller->setObjectName(QStringLiteral("terminalSchemes"));
    controller->start();
    return controller;
}
ColorScheme terminalWindowScheme() {
    auto scheme = terminalSchemes()->scheme();
    // The standalone app historically used the page, while embedded terminals
    // used the subtle panel. Preserve that visual for reserved built-ins only.
    if (scheme.id == u"builtin-light" || scheme.id == u"builtin-dark")
        scheme.terminal[QStringLiteral("bg")] =
            scheme.ui.value(QStringLiteral("chrome.pageBackground"));
    return scheme;
}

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

} // namespace

void restoreTerminalAppearance() {
    const qreal savedZoom = QSettings().value(QLatin1StringView(interfaceZoomKey), 1.0).toDouble();
    faifo::Appearance::instance().setZoom(qBound(0.75, savedZoom, 2.0));
    const QString saved = QSettings().value(QLatin1StringView(appearanceKey)).toString();
    for (const auto& [name, mode] : appearanceModes) {
        if (saved == QLatin1StringView(name)) {
            faifo::Appearance::instance().setMode(mode);
            return;
        }
    }
}

TerminalWindow::TerminalWindow(const QString& workingDirectory, const QString& commandPath,
                               SecureKeyboardEntry* secureEntry, QWidget* parent)
    : QMainWindow(parent), tabs_(new QTabWidget(this)), secureEntry_(secureEntry),
      workingDirectory_(
          QDir::cleanPath(workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(480, 280);
    resize(920, 580);

    tabs_->setDocumentMode(true);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setElideMode(Qt::ElideMiddle);
    tabs_->tabBar()->setExpanding(false);
    setCentralWidget(tabs_);

    // The embedded panel's actions (core/src/terminal/TerminalPanel), beside the tabs.
    auto* actions = new TabActions(tabs_);
    actions->setObjectName(QStringLiteral("terminalTabActions"));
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
                            static_cast<QWidget*>(clear), static_cast<QWidget*>(restart)}) {
        actionsLayout->addWidget(button);
    }
    if (secureEntry_ != nullptr) {
        createSecureEntryIndicator(actions);
    }
    tabs_->setCornerWidget(actions, Qt::TopRightCorner);
    connect(newTab, &QAbstractButton::clicked, this, [this] { addTab(workingDirectory_); });
    connect(find, &QAbstractButton::clicked, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            tab->view()->openSearch();
        }
    });
    connect(clear, &QAbstractButton::clicked, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            tab->view()->clearScrollback();
        }
    });
    connect(restart, &QAbstractButton::clicked, this, &TerminalWindow::restartSession);

    terminalSchemes();
    createMenus();

    const QByteArray savedGeometry =
        QSettings().value(QStringLiteral("window/geometry")).toByteArray();
    if (!savedGeometry.isEmpty()) {
        restoreGeometry(savedGeometry);
    }

    connect(terminalSchemes(), &ThemeSchemeController::applied, this, &TerminalWindow::applyTheme);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, actions,
            qOverload<>(&QWidget::update));
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &TerminalWindow::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            workingDirectory_ = tab->workingDirectory();
            tab->view()->setFocus(Qt::ShortcutFocusReason);
        }
        updateWindowTitle();
    });
    connect(tabs_->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](const int index) {
        if (index < 0) {
            addTab(workingDirectory_);
        }
    });

    addTab(workingDirectory_, commandPath);
}

void TerminalWindow::closeEvent(QCloseEvent* event) {
    QSettings().setValue(QStringLiteral("window/geometry"), saveGeometry());
    while (tabs_->count() > 0) {
        TerminalTab* tab = qobject_cast<TerminalTab*>(tabs_->widget(0));
        tabs_->removeTab(0);
        delete tab;
    }
    QMainWindow::closeEvent(event);
}

void TerminalWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (secureEntry_ != nullptr) {
        secureEntry_->refreshTerminalActive();
    }
}

void TerminalWindow::hideEvent(QHideEvent* event) {
    QMainWindow::hideEvent(event);
    if (secureEntry_ != nullptr) {
        secureEntry_->refreshTerminalActive();
    }
}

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
    add(fileMenu, QStringLiteral("New Window"), QKeySequence::New,
        [this] { emit newWindowRequested(workingDirectory_); });
    add(fileMenu, QStringLiteral("New Tab"), QKeySequence(QStringLiteral("Ctrl+T")),
        [this] { addTab(workingDirectory_); });
    add(fileMenu, QStringLiteral("Open Folder in New Tab…"), QKeySequence(QStringLiteral("Ctrl+O")),
        [this] {
            const QString path = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Open Terminal in Folder"), workingDirectory_);
            if (!path.isEmpty()) {
                addTab(path);
            }
        });
    fileMenu->addSeparator();
    add(fileMenu, QStringLiteral("Close Tab"), QKeySequence::Close,
        [this] { closeTab(tabs_->currentIndex()); });
    add(fileMenu, QStringLiteral("Close Window"), QKeySequence(QStringLiteral("Ctrl+Shift+W")),
        [this] { close(); });
    QAction* quitAction = add(fileMenu, QStringLiteral("Quit FaifoTerm"), QKeySequence::Quit,
                              [] { QApplication::closeAllWindows(); });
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
    add(editMenu, QStringLiteral("Select All"), QKeySequence::SelectAll,
        onView(&TerminalView::selectAll));
    editMenu->addSeparator();
    add(editMenu, QStringLiteral("Find…"), QKeySequence::Find, onView(&TerminalView::openSearch));

    QMenu* shellMenu = menuBar()->addMenu(QStringLiteral("&Shell"));
    add(shellMenu, QStringLiteral("Restart Session"), QKeySequence(QStringLiteral("Ctrl+Shift+R")),
        [this] { restartSession(); });
    add(shellMenu, QStringLiteral("Clear Scrollback"), QKeySequence(QStringLiteral("Ctrl+K")),
        onView(&TerminalView::clearScrollback));

    QMenu* viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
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
        fontSizePixels_ = 14;
        lineHeightPixels_ = 22;
        applyTheme();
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
            QSettings().setValue(QLatin1StringView(interfaceZoomKey), factor);
            faifo::Appearance::instance().setZoom(factor);
        });
    }

    QMenu* appearanceMenu = viewMenu->addMenu(QStringLiteral("Appearance"));
    auto* appearanceGroup = new QActionGroup(this);
    appearanceGroup->setExclusive(true);
    for (const auto& [name, mode] : appearanceModes) {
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
                QSettings().setValue(QLatin1StringView(appearanceKey), QLatin1StringView(name));
        });
    }

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("&Help"));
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

void TerminalWindow::createSecureEntryIndicator(QWidget* actions) {
    auto* indicator =
        new faifo::Button(QStringLiteral("Secure"), faifo::ButtonVariant::Secondary, actions);
    indicator->setObjectName(QStringLiteral("terminalSecureIndicator"));
    indicator->setControlSize(faifo::ControlSize::Small);
    indicator->setIcon(faifo::Icons::icon(QStringLiteral("lock")));
    indicator->setAccessibleName(QStringLiteral("Secure Keyboard Entry is on"));
    indicator->setToolTip(QStringLiteral("Secure Keyboard Entry is on. Other apps cannot read "
                                         "what you type here or type into the terminal."));
    // A click must not take the keyboard from the shell.
    indicator->setFocusPolicy(Qt::TabFocus);
    qobject_cast<QHBoxLayout*>(actions->layout())->insertWidget(0, indicator);
    connect(indicator, &QAbstractButton::clicked, this, &TerminalWindow::showSecureEntryHelp);

    const auto refresh = [this, indicator] {
        indicator->setVisible(secureEntry_->isOn() && !secureEntry_->hasFailed());
    };
    refresh();
    connect(secureEntry_, &SecureKeyboardEntry::changed, indicator, refresh);
    connect(secureEntry_, &SecureKeyboardEntry::changed, this, [this] {
        if (secureEntry_->hasFailed() && isActiveWindow()) {
            showStatus(QStringLiteral("macOS could not turn on Secure Keyboard Entry."));
        }
    });
}

void TerminalWindow::showSecureEntryHelp() {
    message_dialog::information(
        this, QStringLiteral("Secure Keyboard Entry"),
        QStringLiteral(
            "While it is on and a FaifoTerm window is active, other apps cannot read what you "
            "type.\n\n"
            "Screen-control and text-expansion tools cannot type into the terminal while it is "
            "on. Input methods that watch the keyboard, instead of being a macOS input source, "
            "may stop working too.\n\n"
            "Turn it on or off with Secure Keyboard Entry in the FaifoTerm menu."));
}

void TerminalWindow::addTab(const QString& workingDirectory, const QString& commandPath) {
    auto* tab = new TerminalTab(workingDirectory, commandPath, tabs_);
    tab->applyColorScheme(terminalWindowScheme());
    applyTypography(tab);
    const int index = tabs_->addTab(tab, tab->title());
    tabs_->setCurrentIndex(index);
    workingDirectory_ = tab->workingDirectory();

    connect(tab, &TerminalTab::titleChanged, this, [this, tab](const QString& title) {
        const int tabIndex = tabs_->indexOf(tab);
        if (tabIndex >= 0) {
            tabs_->setTabText(tabIndex, title.left(32));
            tabs_->setTabToolTip(tabIndex, title);
        }
        if (tab == currentTab()) {
            updateWindowTitle();
        }
    });
    connect(tab, &TerminalTab::statusMessageRequested, this, &TerminalWindow::showStatus);
    tab->start();
    updateWindowTitle();
}

void TerminalWindow::closeTab(const int index) {
    if (index < 0 || index >= tabs_->count()) {
        return;
    }
    TerminalTab* tab = qobject_cast<TerminalTab*>(tabs_->widget(index));
    tabs_->removeTab(index);
    delete tab;
    if (tabs_->count() == 0) {
        close();
    }
}

void TerminalWindow::activateAdjacentTab(const int delta) {
    if (tabs_->count() < 2) {
        return;
    }
    const int next = (tabs_->currentIndex() + delta + tabs_->count()) % tabs_->count();
    tabs_->setCurrentIndex(next);
}

void TerminalWindow::applyTheme() {
    const auto scheme = terminalWindowScheme();
    for (int index = 0; index < tabs_->count(); ++index) {
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(index))) {
            tab->applyColorScheme(scheme);
            applyTypography(tab);
        }
    }
}

// The family saved under terminal/fontFamily, else the profile's monospace (Porto Faifo Mono when
// it is installed, then the platform's).
void TerminalWindow::applyTypography(TerminalTab* tab) const {
    QString family = QSettings().value(QLatin1StringView(fontFamilyKey)).toString().trimmed();
    if (family.isEmpty()) {
        family = faifo::Profile::current().monoFamily();
    }
    tab->setTypography(fontSizePixels_, lineHeightPixels_, family);
}

void TerminalWindow::restartSession() {
    if (TerminalTab* tab = currentTab(); tab != nullptr && !tab->restart()) {
        showStatus(QStringLiteral("Unable to restart the terminal session."));
    }
}

void TerminalWindow::changeFontSize(const int delta) {
    fontSizePixels_ = qBound(10, fontSizePixels_ + delta, 28);
    lineHeightPixels_ = qRound(fontSizePixels_ * 22.0 / 14.0);
    applyTheme();
    showStatus(QStringLiteral("Text size %1 px").arg(fontSizePixels_));
}

void TerminalWindow::showStatus(const QString& message) {
    faifo::Toast::showMessage(this, message);
}

void TerminalWindow::updateWindowTitle() {
    const TerminalTab* tab = currentTab();
    const QString title = tab == nullptr ? QStringLiteral("FaifoTerm")
                                         : QStringLiteral("%1 — FaifoTerm").arg(tab->title());
    setWindowTitle(title);
}

TerminalTab* TerminalWindow::currentTab() const {
    return qobject_cast<TerminalTab*>(tabs_->currentWidget());
}

} // namespace faifocode
