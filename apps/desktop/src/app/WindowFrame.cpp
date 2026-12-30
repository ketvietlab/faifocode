#include "app/WindowFrame.h"

#include "workspace/SidebarSections.h"

#include "ui/MacTitleBar.h"
#include "ui/OneBandHeader.h"
#include "ui/TitleBand.h"
#ifdef Q_OS_LINUX
#include "ui/LinuxTitleBar.h"
#else
#include "ui/WindowsTitleBar.h"
#endif

#include "FaifoAppearance.h"

#include <QEvent>
#include <QMainWindow>
#include <QTimer>
#include <QWindow>
#include <QWindowStateChangeEvent>

namespace faifocode {

namespace {
// The title of a workbench that has set none.
QString defaultTitle() { return QStringLiteral("FaifoCode"); }
} // namespace

WindowFrame::WindowFrame(QMainWindow* window) : QObject(window), window_(window) {
    window_->setWindowTitle(defaultTitle());
    window_->resize(1100, 720);
    window_->setMinimumSize(680, 420);
    window_->setUnifiedTitleAndToolBarOnMac(true);
    window_->installEventFilter(this);
}

void WindowFrame::setupChrome() {
    const HeaderStyle style = OneBandHeader::style();
    TitleBand::setMenuLayout(style == HeaderStyle::MenuBand);
    if (style == HeaderStyle::MenuBand) {
        // One band, as on macOS: no title bar and no menu bar row.
        header_ = new OneBandHeader(window_);
        // The frame, with window buttons of its own.
#ifdef Q_OS_LINUX
        new LinuxTitleBar(window_, header_);
#else
        new WindowsTitleBar(window_, header_);
#endif
    } else if (style == HeaderStyle::MacBand) {
        // As in the mock: no title bar. The sidebar's band, the band over the other screens and
        // the conversation header take its place, so the content starts at the top edge.
        window_->setWindowFlags(window_->windowFlags() | Qt::ExpandedClientAreaHint |
                                Qt::NoTitleBarBackgroundHint);
        window_->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
        TitleBand::setWindowButtonsRight(mac_title_bar::windowButtonsRight());
        window_->winId();
        mac_title_bar::placeWindowButtons(window_->windowHandle(), TitleBand::kHeight);
    }
}

void WindowFrame::show(QWidget*) {
    if (window_->isMinimized())
        window_->showNormal();
    window_->show();
    window_->raise();
    window_->activateWindow();
}

// The one workbench of a frame of its own is always in front.
bool WindowFrame::isInFront(const QWidget* workbench) const {
    return front_ == nullptr || front_ == workbench;
}

void WindowFrame::apply(const Document& document) {
    window_->setWindowTitle(document.title.isEmpty() ? defaultTitle() : document.title);
    window_->setWindowFilePath(document.filePath);
    // Qt warns about a modified mark on a title that has no place for it.
    if (document.modified || window_->isWindowModified())
        window_->setWindowModified(document.modified);
}

void WindowFrame::setTitle(const QWidget* workbench, const QString& title) {
    documents_[workbench].title = title;
    if (isInFront(workbench))
        window_->setWindowTitle(title.isEmpty() ? defaultTitle() : title);
}

void WindowFrame::setModified(const QWidget* workbench, const bool modified) {
    documents_[workbench].modified = modified;
    if (isInFront(workbench))
        window_->setWindowModified(modified);
}

void WindowFrame::setFilePath(const QWidget* workbench, const QString& path) {
    documents_[workbench].filePath = path;
    if (isInFront(workbench))
        window_->setWindowFilePath(path);
}

void WindowFrame::setMachineId(const QWidget* workbench, const QString& machineId) {
    sidebars_[workbench].machineId = machineId;
}

void WindowFrame::setMode(const QWidget* workbench, const ActivityBar::Mode mode) {
    sidebars_[workbench].mode = mode;
    applyMode(workbench);
}

void WindowFrame::setRepositories(const QWidget* workbench,
                                  const QList<SidebarRepository>& repositories) {
    // The rows say which of them is open, until setSelection says otherwise.
    Sidebar& sidebar = sidebars_[workbench];
    sidebar.repositories = repositories;
    sidebar.selection = selectionOf(repositories);
    applyRows(workbench);
}

void WindowFrame::setSelection(const QWidget* workbench, const SidebarSelection& selection) {
    Sidebar& sidebar = sidebars_[workbench];
    if (sidebar.selection == selection)
        return;
    sidebar.selection = selection;
    applyRows(workbench);
}

void WindowFrame::setRowsHeld(const QWidget* workbench, const bool held) {
    Sidebar& sidebar = sidebars_[workbench];
    if (sidebar.held == held)
        return;
    sidebar.held = held;
    applyRows(workbench);
}

void WindowFrame::applyMode(const QWidget* workbench) {
    const Sidebar sidebar = sidebars_.value(workbench);
    if (sidebar.bar != nullptr && sidebar.mode && isInFront(workbench))
        sidebar.bar->setMode(*sidebar.mode);
}

void WindowFrame::applyRows(const QWidget* workbench) {
    const Sidebar sidebar = sidebars_.value(workbench);
    if (sidebar.bar == nullptr || !sidebar.repositories || sidebar.held)
        return;
    const bool front = isInFront(workbench);
    // Rows that already agree are passed on as they are.
    const auto rows =
        front && sidebar.selection == selectionOf(*sidebar.repositories)
            ? *sidebar.repositories
            : withSelection(*sidebar.repositories, front ? &sidebar.selection : nullptr);
    // A window of one machine has one section, whatever its id.
    auto* list = sidebar.bar->sections()->list(sidebar.machineId);
    if (list != nullptr && list != sidebar.bar->repositoryList())
        sidebar.bar->sections()->setRepositories(sidebar.machineId, rows);
    else
        sidebar.bar->setRepositories(rows);
}

bool WindowFrame::holdSidebar(QWidget* workbench, ActivityBar* sidebar) {
    sidebars_[workbench].bar = sidebar;
    applyRows(workbench);
    applyMode(workbench);
    return false;
}

void WindowFrame::close() { window_->close(); }

void WindowFrame::setFront(const QWidget* workbench) {
    const QWidget* previous = front_;
    front_ = workbench;
    apply(documents_.value(workbench));
    if (previous != workbench)
        applyRows(previous);
    applyRows(workbench);
    applyMode(workbench);
    // Not from inside the press that switched.
    QTimer::singleShot(0, this, [this] { answer(); });
}

void WindowFrame::ask(const QWidget* workbench, std::function<void()> question) {
    if (isInFront(workbench))
        question();
    else
        waiting_[workbench].append(std::move(question));
}

// One at a time: a question may run an event loop in which the front changes again.
void WindowFrame::answer() {
    while (front_ != nullptr && !waiting_.value(front_).isEmpty()) {
        const auto question = waiting_[front_].takeFirst();
        question();
    }
}

void WindowFrame::forget(const QWidget* workbench) {
    documents_.remove(workbench);
    sidebars_.remove(workbench);
    waiting_.remove(workbench);
    if (front_ == workbench)
        front_ = nullptr;
}

void WindowFrame::setCompact(const QWidget* workbench, const bool compact) {
    if (!isInFront(workbench)) {
        qWarning("A workbench behind cannot change the window's size.");
        return;
    }
    if (compact == compact_)
        return;
    compact_ = compact;
    if (compact) {
        normalGeometry_ = window_->saveGeometry();
        normalMinimum_ = window_->minimumSize();
        normalSize_ = window_->size();
        if (window_->isFullScreen())
            setFullScreen(workbench, false);
        if (window_->isMaximized())
            window_->showNormal();
        window_->setMinimumSize(320, 420);
        const auto zoom = faifo::Appearance::instance().zoom();
        window_->resize(qRound(faifo::Appearance::scale(480, zoom)),
                        qMin(window_->height(), qRound(faifo::Appearance::scale(760, zoom))));
    } else {
        window_->setMinimumSize(normalMinimum_);
        window_->restoreGeometry(normalGeometry_);
        if (!window_->isFullScreen() && !window_->isMaximized())
            window_->resize(normalSize_);
    }
}

void WindowFrame::setFullScreen(const QWidget* workbench, const bool fullScreen) {
    if (!isInFront(workbench)) {
        qWarning("A workbench behind cannot change the window's state.");
        return;
    }
    if (fullScreen == window_->isFullScreen())
        return;
    if (fullScreen)
        window_->showFullScreen();
    else if (maximizedBeforeFullScreen_)
        window_->showMaximized();
    else
        window_->showNormal();
}

bool WindowFrame::isFullScreen() const { return window_->isFullScreen(); }
int WindowFrame::width() const { return window_->width(); }
int WindowFrame::height() const { return window_->height(); }
QWidget* WindowFrame::dialogParent() const { return window_; }

void WindowFrame::startMove() {
    if (QWindow* handle = window_->windowHandle())
        OneBandHeader::startMove(handle);
}

void WindowFrame::doubleClickBand() {
    if (header_ != nullptr)
        OneBandHeader::toggleMaximized(window_->windowHandle());
    else
        mac_title_bar::doubleClicked(window_->windowHandle());
}

bool WindowFrame::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window_ && event->type() == QEvent::WindowStateChange) {
        const auto previous = static_cast<QWindowStateChangeEvent*>(event)->oldState();
        // Entering full screen clears the maximized flag, so remember it for the way back.
        if (window_->isFullScreen() && !previous.testFlag(Qt::WindowFullScreen))
            maximizedBeforeFullScreen_ = previous.testFlag(Qt::WindowMaximized);
    }
    return QObject::eventFilter(watched, event);
}

} // namespace faifocode
