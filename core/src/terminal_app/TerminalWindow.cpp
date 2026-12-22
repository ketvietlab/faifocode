#include "terminal_app/TerminalWindow.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/inspector/TerminalInspector.h"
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
                               const QString& profileId, QWidget* parent)
    : QMainWindow(parent), tabs_(new QTabWidget(this)) {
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

    const QByteArray savedGeometry =
        QSettings().value(QStringLiteral("window/geometry")).toByteArray();
    if (!savedGeometry.isEmpty()) {
        restoreGeometry(savedGeometry);
    }

    connect(terminalSchemes(), &ThemeSchemeController::applied, this,
            &TerminalWindow::applyProfiles);
    connect(&TerminalProfileStore::shared(), &TerminalProfileStore::changed, this,
            &TerminalWindow::applyProfiles);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, actions,
            qOverload<>(&QWidget::update));
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &TerminalWindow::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            workingDirectory_ = tab->workingDirectory();
            tab->view()->setFocus(Qt::ShortcutFocusReason);
        }
        updateWindowTitle();
        emit currentTabChanged(currentTab());
    });
    connect(tabs_->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](const int index) {
        if (index < 0) {
            openTab();
        }
    });

    addTab(workingDirectory, commandPath, profileId);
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

void TerminalWindow::openTab(const QString& profileId) { addTab({}, {}, profileId); }

void TerminalWindow::addTab(const QString& workingDirectory, const QString& commandPath,
                            const QString& profileId) {
    const TerminalProfile& profile = TerminalProfileStore::shared().profile(profileId);
    auto* tab = new TerminalTab(workingDirectory.isEmpty() ? profile.directoryFor(workingDirectory_)
                                                           : workingDirectory,
                                commandPath, tabs_);
    applyProfile(tab, profile);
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
    // Queued: the tab is still reporting its shell's exit, and closing it deletes it.
    connect(
        tab, &TerminalTab::exited, this,
        [this, tab](const int exitCode) { closeAfterExit(tab, exitCode); }, Qt::QueuedConnection);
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

void TerminalWindow::closeAfterExit(TerminalTab* tab, const int exitCode) {
    // The tab may have been closed or restarted since.
    const int index = tabs_->indexOf(tab);
    if (index < 0 || tab->isRunning())
        return;
    if (TerminalProfileStore::shared().profile(tab->profileId()).closesAfterExit(exitCode))
        closeTab(index);
}

void TerminalWindow::setTabProfile(TerminalTab* tab, const QString& profileId) {
    applyProfile(tab, TerminalProfileStore::shared().profile(profileId));
}

void TerminalWindow::applyProfiles() {
    for (int index = 0; index < tabs_->count(); ++index) {
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(index)))
            setTabProfile(tab, tab->profileId());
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

void TerminalWindow::updateWindowTitle() {
    const TerminalTab* tab = currentTab();
    const QString title = !customTitle_.isEmpty() ? customTitle_
                          : tab == nullptr ? QStringLiteral("FaifoTerm")
                                           : QStringLiteral("%1 — FaifoTerm").arg(tab->title());
    setWindowTitle(title);
}

void TerminalWindow::setCustomTitle(const QString& title) {
    customTitle_ = terminalTitleText(title);
    updateWindowTitle();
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
    return qobject_cast<TerminalTab*>(tabs_->currentWidget());
}

} // namespace faifocode
