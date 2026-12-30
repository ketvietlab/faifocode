#include "ui/OneBandHeader.h"

#include "agent/AgentWorkspaceView.h"
#include "ui/AppMenu.h"
#include "ui/MacTitleBar.h"
#include "ui/TitleBand.h"
#include "ui/WindowsTitleBar.h"
#ifdef Q_OS_LINUX
#include "ui/LinuxMoveResize.h"
#include "ui/LinuxTitleBar.h"
#endif

#include "FaifoAppearance.h"
#include "FaifoDialog.h"
#include "FaifoRecipes.h"

#include <QApplication>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QWindow>

#include <algorithm>

namespace faifocode {
namespace {
std::optional<HeaderStyle> chosenStyle;

// The only place that asks which platform this is; everything else reads style().
HeaderStyle platformStyle() {
    if (WindowsTitleBar::available())
        return HeaderStyle::MenuBand;
#ifdef Q_OS_LINUX
    if (LinuxTitleBar::wanted() && LinuxTitleBar::available())
        return HeaderStyle::MenuBand;
#endif
    return mac_title_bar::supported() ? HeaderStyle::MacBand : HeaderStyle::System;
}

const auto kDragSurface = "bandDragSurface";

// The end of a tab row: the corner's own actions, then the room the window buttons take. It
// has the row's surface and rule, so the row reads as one up to the buttons.
class TabRowEnd final : public QWidget {
  public:
    explicit TabRowEnd(QWidget* parent) : QWidget(parent) {
        QObject::connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
                         [this] { update(); });
    }
    // The tab widget places its corner by this hint: as tall as the row, so what the corner
    // holds sits in the row's middle.
    [[nodiscard]] QSize sizeHint() const override {
        const QSize hint = QWidget::sizeHint();
        return {hint.width(), qMax(hint.height(), minimumHeight())};
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const auto row = faifo::tabBarRecipe(faifo::Appearance::instance().theme());
        QPainter painter(this);
        painter.fillRect(rect(), row.background);
        painter.fillRect(QRect(0, height() - 1, width(), 1), row.border);
    }
};

// Empty space of the band moves the window and its double-click maximizes it.
class SurfaceDrag final : public QObject {
  public:
    explicit SurfaceDrag(OneBandHeader* header) : QObject(header), header_(header) {}

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget == nullptr)
            return false;
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            pressing_ = false;
            if (mouse->button() != Qt::LeftButton ||
                !header_->isDragArea(widget->mapTo(widget->window(), mouse->position().toPoint())))
                return false;
            if (event->type() == QEvent::MouseButtonDblClick) {
                OneBandHeader::toggleMaximized(widget->window()->windowHandle());
                return true;
            }
            pressed_ = mouse->position().toPoint();
            pressing_ = true;
            // Taken here: a modal's backdrop would close on it.
            return true;
        }
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (pressing_ && (mouse->position().toPoint() - pressed_).manhattanLength() >=
                                 QApplication::startDragDistance()) {
                pressing_ = false;
                if (QWindow* handle = widget->window()->windowHandle())
                    OneBandHeader::startMove(handle);
                return true;
            }
            return false;
        }
        case QEvent::MouseButtonRelease:
            pressing_ = false;
            return false;
        default:
            return false;
        }
    }

  private:
    const OneBandHeader* header_;
    QPoint pressed_;
    bool pressing_{false};
};
} // namespace

HeaderStyle OneBandHeader::style() {
    return chosenStyle.has_value() ? *chosenStyle : platformStyle();
}

void OneBandHeader::setStyle(const std::optional<HeaderStyle> style) { chosenStyle = style; }

void OneBandHeader::startMove(QWindow* window) {
#ifdef Q_OS_LINUX
    linux_move_resize::move(window);
#else
    window->startSystemMove();
#endif
}

void OneBandHeader::toggleMaximized(QWindow* window) {
    if (window == nullptr)
        return;
    if (window->windowStates().testFlag(Qt::WindowMaximized))
        window->showNormal();
    else
        window->showMaximized();
}

OneBandHeader::OneBandHeader(QMainWindow* window)
    : QObject(window), window_(window), appMenu_(new AppMenu(window)),
      drag_(new SurfaceDrag(this)) {
    // Until whoever draws the window buttons says what they take.
    TitleBand::setWindowButtonsRight(0);
    qApp->installEventFilter(this);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { schedule(); });
}

void OneBandHeader::setButtonsRoom(const int left, const int right) {
    if (left == leftRoom_ && right == rightRoom_)
        return;
    leftRoom_ = left;
    rightRoom_ = right;
    // The bands and the sidebar place their controls after the buttons at the left.
    TitleBand::setWindowButtonsRight(left);
    emit roomChanged();
    schedule();
}

int OneBandHeader::leftRoom() const { return window_->isFullScreen() ? 0 : leftRoom_; }

int OneBandHeader::rightRoom() const { return window_->isFullScreen() ? 0 : rightRoom_; }

bool OneBandHeader::isDragArea(const QPoint& position) const {
    const int height = TitleBand::bandHeight(faifo::Appearance::instance().zoom());
    if (position.y() < 0 || position.y() >= height || position.x() < leftRoom() ||
        position.x() >= window_->width() - rightRoom())
        return false;
    const QWidget* hit = window_->childAt(position);
    if (hit == nullptr || qobject_cast<const TitleBand*>(hit) != nullptr ||
        hit->property(kDragSurface).toBool())
        return true;
    if (const auto* bar = qobject_cast<const QTabBar*>(hit))
        return bar->tabAt(bar->mapFrom(window_, position)) < 0;
    // A tab widget's own area: only its top row, not the pane below it.
    if (const auto* tabs = qobject_cast<const QTabWidget*>(hit))
        return tabs->mapFrom(window_, position).y() < tabs->tabBar()->geometry().bottom();
    // A conversation header is QML in a window of its own: its view answers for its items.
    for (const auto* view : window_->findChildren<AgentWorkspaceView*>()) {
        if (view->isVisible() && view->headerDragAreaAt(position))
            return true;
    }
    return false;
}

void OneBandHeader::watchForDrag(QObject* widget) { widget->installEventFilter(drag_); }

void OneBandHeader::addDragSurface(QWidget* surface) {
    if (surface == nullptr || surface->property(kDragSurface).toBool())
        return;
    surface->setProperty(kDragSurface, true);
    watchForDrag(surface);
}

void OneBandHeader::setEndsInTabRow(const bool tabRow) {
    if (tabRow == endsInTabRow_)
        return;
    endsInTabRow_ = tabRow;
    emit endSurfaceChanged(tabRow);
}

void OneBandHeader::setStartsInSidebar(const bool sidebar) {
    if (sidebar == startsInSidebar_)
        return;
    startsInSidebar_ = sidebar;
    emit startSurfaceChanged(sidebar);
}

bool OneBandHeader::drawsButtons(const QWidget* widget) const {
    return std::ranges::any_of(buttons_, [widget](const QPointer<QWidget>& each) {
        return each != nullptr && (each == widget || each->isAncestorOf(widget));
    });
}

void OneBandHeader::reserveTabRow(QTabWidget* tabs, const int room) {
    if (tabs == nullptr)
        return;
    QWidget* holder = tabs->property("captionReserve").value<QWidget*>();
    if (holder == nullptr) {
        // The corner keeps its own actions; the holder adds the room after them.
        QWidget* corner = tabs->cornerWidget(Qt::TopRightCorner);
        if (room <= 0 && corner == nullptr)
            return;
        holder = new TabRowEnd(tabs);
        holder->setObjectName(QStringLiteral("captionReserve"));
        auto* layout = new QHBoxLayout(holder);
        layout->setSpacing(0);
        layout->setContentsMargins(0, 0, 0, 0);
        if (corner != nullptr)
            layout->addWidget(corner, 0, Qt::AlignVCenter);
        tabs->setCornerWidget(holder, Qt::TopRightCorner);
        // setCornerWidget hides the widget it replaces, here the corner now inside the holder.
        if (corner != nullptr)
            corner->show();
        tabs->setProperty("captionReserve", QVariant::fromValue(holder));
        addDragSurface(holder);
        watchForDrag(tabs->tabBar());
        watchForDrag(tabs);
    }
    const int band = room > 0 ? TitleBand::bandHeight(faifo::Appearance::instance().zoom()) : 0;
    // QTabWidget puts a corner at the row's bottom at its own height: the holder is as tall as
    // the row, below the band too, so its actions sit in the row's middle.
    const int height = band > 0 ? band : tabs->tabBar()->sizeHint().height();
    // The bottom point is the row's rule: an action as tall as the row must not paint over it.
    const QMargins margins(0, 0, room, 1);
    if (holder->layout()->contentsMargins() == margins && holder->minimumHeight() == height &&
        tabs->tabBar()->minimumHeight() == band)
        return;
    holder->layout()->setContentsMargins(margins);
    holder->setMinimumHeight(height);
    tabs->tabBar()->setMinimumHeight(band);
    // QTabWidget lays out its corner and tab bar again only when told its hints changed. It
    // hides the corner it replaces even when that is the holder itself.
    tabs->setCornerWidget(holder, Qt::TopRightCorner);
    holder->show();
}

void OneBandHeader::schedule() {
    if (scheduled_)
        return;
    scheduled_ = true;
    QTimer::singleShot(0, this, [this] {
        scheduled_ = false;
        emit changed();
    });
}

bool OneBandHeader::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    // A window that holds the keyboard nowhere (at start, and after a menu closes) has Qt give
    // it to the first control, which is in the band: nobody asked for that ring.
    case QEvent::FocusIn:
    case QEvent::FocusOut: {
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget == nullptr || widget->window() != window_ ||
            (widget->objectName() != QStringLiteral("appMenuButton") &&
             widget->objectName() != QStringLiteral("sidebarToggle")))
            break;
        const auto reason = static_cast<QFocusEvent*>(event)->reason();
        const bool passing =
            reason == Qt::ActiveWindowFocusReason || reason == Qt::PopupFocusReason;
        if (event->type() == QEvent::FocusOut) {
            if (!passing)
                keyboardFocus_ = nullptr;
        } else if (!passing) {
            keyboardFocus_ = widget;
        } else if (keyboardFocus_ != widget) {
            widget->clearFocus();
        }
        break;
    }
    case QEvent::Show:
        if (auto* dialog = qobject_cast<faifo::Dialog*>(watched);
            dialog != nullptr && dialog->window() == window_)
            addDragSurface(dialog);
        [[fallthrough]];
    case QEvent::Hide:
    case QEvent::Resize:
    case QEvent::WindowStateChange: {
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (widget != nullptr && widget->window() == window_ && !drawsButtons(widget))
            schedule();
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace faifocode
