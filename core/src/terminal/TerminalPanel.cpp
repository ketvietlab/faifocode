#include "terminal/TerminalPanel.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/TerminalAttention.h"
#include "ui/theme/ColorScheme.h"
#include <QDir>
#include <QHBoxLayout>
#include <QPointer>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>
namespace faifocode {
TerminalPanel::TerminalPanel(QWidget* parent, BackendFactory backends)
    : QWidget(parent), backends_(std::move(backends)), tabs_(new QTabWidget(this)),
      palette_(currentThemePalette()) {
    setProperty("kvRole", QStringLiteral("terminalPanel"));
    setMinimumHeight(120);
    tabs_->setObjectName(QStringLiteral("terminalPanelTabs"));
    tabs_->setDocumentMode(true);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setElideMode(Qt::ElideMiddle);
    tabs_->tabBar()->setExpanding(false);
    auto* actions = new QWidget(tabs_);
    actions_ = actions;
    auto* row = new QHBoxLayout(actions);
    row->setContentsMargins(0, 0, 4, 0);
    row->setSpacing(0);
    const auto add = [actions, row](QStringView icon, const QString& label) {
        auto* button = new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(icon)),
                                             label, actions);
        row->addWidget(button);
        return button;
    };
    auto* create = add(u"plus", tr("New terminal"));
    create->setObjectName(QStringLiteral("newTerminalTab"));
    auto* find = add(u"search", tr("Find in terminal"));
    auto* clear = add(u"trash-2", tr("Clear terminal scrollback"));
    auto* restart = add(u"refresh-cw", tr("Restart terminal session"));
    auto* hide = add(u"x", tr("Hide terminal"));
    tabs_->setCornerWidget(actions, Qt::TopRightCorner);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(tabs_);
    connect(create, &QAbstractButton::clicked, this, [this] { addTab(true); });
    connect(find, &QAbstractButton::clicked, this, [this] {
        if (auto* tab = currentTab())
            tab->view()->openSearch();
    });
    connect(clear, &QAbstractButton::clicked, this, [this] {
        if (auto* tab = currentTab())
            tab->view()->clearScrollback();
    });
    connect(restart, &QAbstractButton::clicked, this, [this] {
        if (auto* tab = currentTab(); tab && !tab->restart())
            emit statusMessageRequested(tr("Unable to restart terminal session."));
    });
    connect(hide, &QAbstractButton::clicked, this, &TerminalPanel::closeRequested);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, [this](int index) {
        auto* tab = tabs_->widget(index);
        if (auto* terminal = qobject_cast<TerminalTab*>(tab))
            terminal->stop();
        tabs_->removeTab(index);
        delete tab;
        if (!tabs_->count()) {
            addTab(false);
            emit closeRequested();
        }
    });
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        if (auto* tab = currentTab())
            setFocusProxy(tab->view());
    });
    addTab(false);
}
TerminalTab* TerminalPanel::currentTab() const {
    return qobject_cast<TerminalTab*>(tabs_->currentWidget());
}
void TerminalPanel::addTab(bool startSession, std::unique_ptr<PtyBackend> backend) {
    if (!backend && backends_)
        backend = backends_();
    auto* tab = new TerminalTab(workingDirectory_, {}, tabs_, std::move(backend));
    if (scheme_)
        tab->applyColorScheme(*scheme_);
    else
        tab->applyTheme(palette_);
    tab->setTypography(fontSizePixels_, lineHeightPixels_, fontFamily_);
    tab->view()->setCommandActions(commandActions_);
    tab->view()->setSelectionActions(selectionActions_);
    const int index = tabs_->addTab(tab, tab->title());
    tabs_->setTabToolTip(index, tab->workingDirectory());
    tabs_->setCurrentIndex(index);
    connect(tab, &TerminalTab::statusMessageRequested, this,
            &TerminalPanel::statusMessageRequested);
    connect(tab, &TerminalTab::fileLinkActivated, this, &TerminalPanel::fileLinkActivated);
    connect(tab, &TerminalTab::titleChanged, this, [this, tab](const QString& title) {
        const int index = tabs_->indexOf(tab);
        if (index >= 0)
            tabs_->setTabText(index, title);
    });
    if (attention_)
        attention_->watch(tab);
    if (startSession)
        tab->start();
}
void TerminalPanel::start(const QString& path) {
    workingDirectory_ = QDir::cleanPath(path.isEmpty() ? QDir::homePath() : path);
    if (auto* tab = currentTab()) {
        tab->setDirectoryBeforeStart(workingDirectory_);
        tabs_->setTabToolTip(tabs_->currentIndex(), tab->workingDirectory());
        tab->start();
    }
}
void TerminalPanel::open(const QString& path, std::unique_ptr<PtyBackend> backend) {
    // A tab keeps the backend it was made with, so an unused first tab is replaced.
    TerminalTab* const unused = currentTab();
    const QString previous = std::exchange(workingDirectory_, path);
    addTab(true, std::move(backend));
    if (unused != nullptr && !unused->hasStarted()) {
        tabs_->removeTab(tabs_->indexOf(unused));
        delete unused;
    } else if (!previous.isEmpty())
        workingDirectory_ = previous;
}
void TerminalPanel::stop() {
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->stop();
}
void TerminalPanel::typeText(const QString& text) {
    if (auto* tab = currentTab())
        tab->typeText(text);
}

void TerminalPanel::typeTextInNewTab(const QString& text) {
    if (!singleSession_ && currentTab() != nullptr)
        addTab(true);
    typeText(text);
}

void TerminalPanel::setSingleSession(const bool single) {
    singleSession_ = single;
    tabs_->tabBar()->setVisible(!single);
    actions_->setVisible(!single);
}

void TerminalPanel::enableCommandNotices() {
    if (attention_)
        return;
    const auto tabOf = [](QWidget* page) { return qobject_cast<TerminalTab*>(page); };
    attention_ = new TerminalAttention(
        tabs_,
        {[tabOf](QWidget* page) { return QList<TerminalTab*>{tabOf(page)}; }, tabOf,
         [this](TerminalTab* tab) {
             tabs_->setCurrentWidget(tab);
             emit showRequested();
         }},
        this);
    for (int i = 0; i < tabs_->count(); ++i)
        attention_->watch(tabOf(tabs_->widget(i)));
}

void TerminalPanel::focusTerminal() {
    auto* tab = currentTab();
    if (!tab)
        return;
    const QPointer<TerminalView> terminal = tab->view();
    terminal->setFocus(Qt::ShortcutFocusReason);
    QTimer::singleShot(0, terminal, [terminal] {
        if (terminal && terminal->isVisible()) {
            terminal->window()->activateWindow();
            terminal->setFocus(Qt::ShortcutFocusReason);
        }
    });
}
void TerminalPanel::applyTheme(const ThemePalette& palette) {
    scheme_.reset();
    palette_ = palette;
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->applyTheme(palette);
}
void TerminalPanel::applyColorScheme(const ColorScheme& scheme) {
    scheme_ = std::make_shared<const ColorScheme>(resolveColorScheme(scheme));
    palette_ = colorSchemePalette(*scheme_);
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->applyColorScheme(*scheme_);
}
void TerminalPanel::setTypography(int fontSize, int lineHeight, const QString& family) {
    fontSizePixels_ = fontSize;
    lineHeightPixels_ = lineHeight;
    fontFamily_ = family;
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->setTypography(fontSize, lineHeight, family);
}
void TerminalPanel::setCommandActions(const QList<TerminalCommandAction>& actions) {
    commandActions_ = actions;
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->view()->setCommandActions(actions);
}
void TerminalPanel::setSelectionActions(const QList<TerminalSelectionAction>& actions) {
    selectionActions_ = actions;
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)))
            tab->view()->setSelectionActions(actions);
}
bool TerminalPanel::isSessionRunning() const {
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto* tab = qobject_cast<TerminalTab*>(tabs_->widget(i)); tab && tab->isRunning())
            return true;
    return false;
}
} // namespace faifocode
