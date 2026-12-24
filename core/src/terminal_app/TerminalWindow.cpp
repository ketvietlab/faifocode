#include "terminal_app/TerminalWindow.h"

#include "terminal/TerminalLinkOpener.h"
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/TerminalAttention.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TabLocations.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/inspector/TerminalInspector.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "FaifoToast.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>

#include <utility>

namespace faifocode {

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

} // namespace

TerminalWindow::TerminalWindow(const QString& workingDirectory, const QString& commandPath,
                               const QString& profileId, SecureKeyboardEntry* secureEntry,
                               QWidget* parent)
    : TerminalWindow(secureEntry, parent) {
    const QByteArray savedGeometry =
        QSettings().value(QStringLiteral("window/geometry")).toByteArray();
    if (!savedGeometry.isEmpty()) {
        restoreGeometry(savedGeometry);
    }
    addTab(workingDirectory, commandPath, profileId);
}

TerminalWindow::TerminalWindow(SecureKeyboardEntry* secureEntry, QWidget* parent)
    : QMainWindow(parent), tabs_(new QTabWidget(this)),
      locations_(new TabLocations(tabs_, TabLocations::sharedReader(), this)),
      secureEntry_(secureEntry) {
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(480, 280);
    resize(920, 580);

    tabs_->setDocumentMode(true);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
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
    // Only while a pane is zoomed: it says that others are hidden and brings them back. It goes
    // before the Secure Keyboard Entry lock, which so keeps its place.
    showAllPanes_ = new faifo::Button({}, faifo::ButtonVariant::Secondary, actions);
    showAllPanes_->setObjectName(QStringLiteral("showAllPanesButton"));
    showAllPanes_->setControlSize(faifo::ControlSize::Small);
    showAllPanes_->hide();
    actionsLayout->insertWidget(0, showAllPanes_);
    connect(showAllPanes_, &QAbstractButton::clicked, this, [this] {
        if (TerminalPaneArea* panes = currentPanes())
            panes->setZoomed(false);
    });
    tabs_->setCornerWidget(actions, Qt::TopRightCorner);
    connect(newTab, &QAbstractButton::clicked, this, [this] { openTab(); });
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

    static_cast<void>(terminalSchemes()); // Loads the saved scheme before the menus read it.
    createMenus();
    createAttention();
    createTabMenu();

    connect(terminalSchemes(), &ThemeSchemeController::applied, this,
            &TerminalWindow::applyProfiles);
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            &TerminalWindow::applyProfiles);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, actions,
            qOverload<>(&QWidget::update));
    connect(tabs_, &QTabWidget::tabCloseRequested, this, qOverload<int>(&TerminalWindow::closeTab));
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            workingDirectory_ = tab->workingDirectory();
            tab->view()->setFocus(Qt::ShortcutFocusReason);
        }
        updateWindowTitle();
        updateZoomAction();
        emit currentTabChanged();
    });
    connect(locations_, &TabLocations::labelChanged, this, [this](const QWidget* page) {
        if (page != tabs_->currentWidget())
            return;
        updateWindowTitle();
        emit currentTabTitleChanged();
    });
    connect(tabs_->tabBar(), &QTabBar::tabMoved, this, &TerminalWindow::arrangementChanged);
    connect(tabs_->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](const int index) {
        if (index < 0) {
            openTab();
        }
    });
}

// Badges and notifications for panes the user is not looking at.
void TerminalWindow::createAttention() {
    const auto panes = [](const QWidget* page) {
        return qobject_cast<const TerminalPaneArea*>(page);
    };
    attention_ =
        new TerminalAttention(tabs_,
                              {[panes](const QWidget* page) { return panes(page)->panes(); },
                               [panes](const QWidget* page) { return panes(page)->focusedPane(); },
                               [this](TerminalTab* pane) {
                                   const int index = indexOfPane(pane);
                                   setWindowState(windowState() & ~Qt::WindowMinimized);
                                   show();
                                   raise();
                                   activateWindow();
                                   tabs_->setCurrentIndex(index);
                                   panesAt(index)->focusPane(pane);
                               }},
                              this);
    connect(this, &TerminalWindow::currentTabChanged, attention_, &TerminalAttention::refresh);
    // Beside the button that brings the hidden panes back, which draws its icon in one colour.
    auto* hidden = new AttentionBadge(AttentionBadge::Place::Tab, showAllPanes_->parentWidget());
    hidden->setObjectName(QStringLiteral("hiddenPanesBadge"));
    hidden->hide();
    qobject_cast<QBoxLayout*>(showAllPanes_->parentWidget()->layout())->insertWidget(0, hidden);
    connect(attention_, &TerminalAttention::changed, this, [this, hidden] {
        hidden->setAttention(attention_->behindZoomedPane());
        hidden->setVisible(hidden->attention() != Attention::None);
        for (int index = 0; index < tabs_->count(); ++index) {
            QWidget* page = tabs_->widget(index);
            locations_->setNotice(page, attentionText(attention_->onTab(page)));
        }
    });
}

void TerminalWindow::closeEvent(QCloseEvent* event) {
    QSettings().setValue(QStringLiteral("window/geometry"), saveGeometry());
    while (tabs_->count() > 0) {
        QWidget* page = tabs_->widget(0);
        tabs_->removeTab(0);
        delete page;
    }
    QMainWindow::closeEvent(event);
    emit closed();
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

void TerminalWindow::createSecureEntryIndicator(QWidget* actions) {
    auto* indicator =
        new faifo::Button(QStringLiteral("Secure"), faifo::ButtonVariant::Secondary, actions);
    indicator->setObjectName(QStringLiteral("terminalSecureIndicator"));
    indicator->setControlSize(faifo::ControlSize::Small);
    indicator->setIcon(faifo::Icons::icon(QStringLiteral("lock")));
    indicator->setAccessibleName(QStringLiteral("Secure Keyboard Entry is on"));
    indicator->setToolTip(QStringLiteral("Secure Keyboard Entry is on. Other apps cannot read "
                                         "what you type here or send it keystrokes."));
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

void TerminalWindow::openTab(const QString& profileId) { addTab({}, {}, profileId); }

TerminalPaneArea* TerminalWindow::addTab(const QString& workingDirectory,
                                         const QString& commandPath, const QString& profileId) {
    const TerminalProfile& profile = TerminalProfileStore::shared().profile(profileId);
    const QString directory =
        workingDirectory.isEmpty() ? profile.directoryFor(workingDirectory_) : workingDirectory;
    return insertTab(TerminalPaneTree(TerminalPaneSpec{directory, profile.id}), commandPath);
}

TerminalPaneArea* TerminalWindow::insertTab(TerminalPaneTree layout, const QString& commandPath) {
    // Only the first pane runs the file; those split from it are new shells.
    auto* panes = new TerminalPaneArea(
        {[this, command = commandPath](const TerminalPaneSpec& spec, QWidget* parent) mutable {
             return createPane(spec, std::exchange(command, {}), parent);
         },
         [](const TerminalTab& pane) {
             return TerminalPaneSpec{pane.workingDirectory(), pane.profileId()};
         }},
        std::move(layout), tabs_);
    connect(panes, &TerminalPaneArea::focusedPaneChanged, this, [this, panes] {
        locations_->showPane(panes, panes->focusedPane());
        if (panes != currentPanes())
            return;
        workingDirectory_ = panes->focusedPane()->workingDirectory();
        emit currentTabChanged();
    });
    connect(panes, &TerminalPaneArea::arrangementChanged, this, &TerminalWindow::updateZoomAction);
    connect(panes, &TerminalPaneArea::arrangementChanged, attention_, &TerminalAttention::refresh);
    connect(panes, &TerminalPaneArea::arrangementChanged, this,
            &TerminalWindow::arrangementChanged);
    connect(panes, &TerminalPaneArea::titleSettingsChanged, this,
            &TerminalWindow::arrangementChanged);
    connect(panes, &TerminalPaneArea::titleSettingsChanged, this, [this, panes] {
        locations_->setTitleChosen(panes, panes->titleSettings().isChosen());
    });
    tabs_->setCurrentIndex(tabs_->addTab(panes, panes->focusedPane()->title()));
    locations_->showPane(panes, panes->focusedPane());
    workingDirectory_ = panes->focusedPane()->workingDirectory();
    panes->start();
    updateWindowTitle();
    emit arrangementChanged();
    return panes;
}

TerminalTab* TerminalWindow::createPane(const TerminalPaneSpec& spec, const QString& commandPath,
                                        QWidget* parent) {
    auto* pane = new TerminalTab(spec.directory, commandPath, parent);
    applyProfile(pane, TerminalProfileStore::shared().profile(spec.profileId));
    const auto showTitle = [this, pane] {
        locations_->setTitle(pane, pane->title(), pane->hasExited());
    };
    showTitle();
    locations_->setDirectory(pane, pane->workingDirectory());
    connect(pane, &TerminalTab::titleChanged, this, showTitle);
    // Also when a program had set the very title that says how the shell ended.
    connect(pane, &TerminalTab::exited, this, showTitle);
    connect(pane, &TerminalTab::directoryChanged, this,
            [this, pane](const QString& directory) { locations_->setDirectory(pane, directory); });
    connect(pane, &TerminalTab::commandFinished, this,
            [this, pane] { locations_->commandFinished(pane); });
    connect(pane, &TerminalTab::statusMessageRequested, this, &TerminalWindow::showStatus);
    connect(pane, &TerminalTab::fileLinkActivated, this, [this](const QString& path) {
        if (const QString problem = openTerminalFile(path); !problem.isEmpty())
            showStatus(problem);
    });
    attention_->watch(pane);
    // Queued: the pane is still reporting its shell's exit, and closing it deletes it.
    connect(
        pane, &TerminalTab::exited, this,
        [this, pane](const int exitCode) { closeAfterExit(pane, exitCode); }, Qt::QueuedConnection);
    return pane;
}

void TerminalWindow::splitPane(const Qt::Orientation orientation) {
    TerminalPaneArea* panes = currentPanes();
    if (panes != nullptr && panes->split(orientation) == nullptr)
        showStatus(QStringLiteral("There is no room for another pane."));
}

void TerminalWindow::closePane(TerminalTab* pane) {
    const int index = indexOfPane(pane);
    if (index >= 0 && !panesAt(index)->closePane(pane))
        closeTab(index);
}

void TerminalWindow::closeTab(TerminalPaneArea* tab) { closeTab(tabs_->indexOf(tab)); }

void TerminalWindow::closeTab(const int index) {
    if (index < 0 || index >= tabs_->count()) {
        return;
    }
    QWidget* page = tabs_->widget(index);
    tabs_->removeTab(index);
    delete page;
    if (tabs_->count() == 0) {
        close();
    } else {
        emit arrangementChanged();
    }
}

void TerminalWindow::activateAdjacentTab(const int delta) {
    if (tabs_->count() < 2) {
        return;
    }
    const int next = (tabs_->currentIndex() + delta + tabs_->count()) % tabs_->count();
    tabs_->setCurrentIndex(next);
}

void TerminalWindow::closeAfterExit(TerminalTab* pane, const int exitCode) {
    // The pane may have been closed or restarted since.
    if (indexOfPane(pane) < 0 || pane->isRunning())
        return;
    if (TerminalProfileStore::shared().profile(pane->profileId()).closesAfterExit(exitCode))
        closePane(pane);
}

void TerminalWindow::setTabProfile(TerminalTab* tab, const QString& profileId) {
    const QString before = tab->profileId();
    applyProfile(tab, TerminalProfileStore::shared().profile(profileId));
    if (tab->profileId() != before)
        emit arrangementChanged();
}

void TerminalWindow::applyProfiles() {
    for (int index = 0; index < tabs_->count(); ++index) {
        for (TerminalTab* pane : panesAt(index)->panes())
            setTabProfile(pane, pane->profileId());
    }
}

void TerminalWindow::applyProfile(TerminalTab* tab, const TerminalProfile& profile) const {
    tab->setProfile(profile);
    tab->applyColorScheme(terminalProfileScheme(profile));
    const int size = fontSizeFor(profile);
    tab->setTypography(size,
                       qRound(size * double(profile.lineHeightPixels) / profile.fontSizePixels),
                       terminalProfileFontFamily(profile));
}

int TerminalWindow::fontSizeFor(const TerminalProfile& profile) const {
    return qBound(TerminalProfile::minimumFontSizePixels, profile.fontSizePixels + zoomPixels_,
                  TerminalProfile::maximumFontSizePixels);
}

void TerminalWindow::restartSession() {
    if (TerminalTab* tab = currentTab(); tab != nullptr && !tab->restart()) {
        showStatus(QStringLiteral("Unable to restart the terminal session."));
    }
}

void TerminalWindow::changeFontSize(const int delta) {
    const TerminalTab* tab = currentTab();
    if (tab == nullptr)
        return;
    const TerminalProfile& profile = TerminalProfileStore::shared().profile(tab->profileId());
    const int size = qBound(TerminalProfile::minimumFontSizePixels, fontSizeFor(profile) + delta,
                            TerminalProfile::maximumFontSizePixels);
    zoomPixels_ = size - profile.fontSizePixels;
    applyProfiles();
    showStatus(QStringLiteral("Text size %1 px").arg(size));
}

void TerminalWindow::showStatus(const QString& message) {
    faifo::Toast::showMessage(this, message);
}

void TerminalWindow::updateZoomAction() {
    const TerminalPaneArea* panes = currentPanes();
    showAllPanes_->setVisible(panes != nullptr && panes->isZoomed());
    if (panes != nullptr)
        showAllPanes_->setText(QStringLiteral("Show all %1 panes").arg(panes->panes().size()));
}

void TerminalWindow::updateWindowTitle() {
    const TerminalPaneArea* panes = currentPanes();
    const QString title = !customTitle_.isEmpty() ? customTitle_
                          : panes == nullptr
                              ? QStringLiteral("FaifoTerm")
                              : QStringLiteral("%1 — FaifoTerm").arg(currentTabTitle());
    setWindowTitle(title);
}

QString TerminalWindow::currentTabTitle() const { return tabTitle(currentPanes()); }

QString TerminalWindow::tabTitle(const TerminalPaneArea* tab) const {
    return locations_->label(tab).title;
}

void TerminalWindow::setCustomTitle(const QString& title) {
    customTitle_ = terminalTitleText(title);
    updateWindowTitle();
    emit arrangementChanged();
}

void TerminalWindow::toggleInspector() {
    if (inspectorVisible()) {
        inspector_->close();
        return;
    }
    if (inspector_ == nullptr) {
        inspector_ = new TerminalInspector(this);
        // Beside the window, or over its edge when the screen ends there.
        const QRect available = screen()->availableGeometry();
        const QRect frame = frameGeometry();
        inspector_->move(qMin(frame.right() + 12, available.right() - inspector_->width()),
                         qBound(available.top(), frame.top(),
                                qMax(available.top(), available.bottom() - inspector_->height())));
    }
    inspector_->show();
    inspector_->raise();
    inspector_->activateWindow();
}

bool TerminalWindow::inspectorVisible() const {
    return inspector_ != nullptr && inspector_->isVisible();
}

TerminalTab* TerminalWindow::currentTab() const {
    const TerminalPaneArea* panes = currentPanes();
    return panes == nullptr ? nullptr : panes->focusedPane();
}

TerminalPaneArea* TerminalWindow::currentPanes() const { return panesAt(tabs_->currentIndex()); }

QList<TerminalPaneArea*> TerminalWindow::tabs() const {
    QList<TerminalPaneArea*> tabs;
    for (int index = 0; index < tabs_->count(); ++index)
        tabs.append(panesAt(index));
    return tabs;
}

TerminalPaneArea* TerminalWindow::panesAt(const int index) const {
    return qobject_cast<TerminalPaneArea*>(tabs_->widget(index));
}

int TerminalWindow::indexOfPane(const TerminalTab* pane) const {
    for (int index = 0; index < tabs_->count(); ++index) {
        if (panesAt(index)->panes().contains(pane))
            return index;
    }
    return -1;
}

} // namespace faifocode
