#include "ui/WindowsTitleBar.h"

#include "ui/CaptionButtons.h"
#include "ui/TitleBand.h"

#include "FaifoAppearance.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QMouseEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QWindow>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <windowsx.h>
#endif

namespace faifocode {
namespace {
bool forced = false;

// The empty space of a tab row moves the window, as the rest of the band does.
class TabRowDrag final : public QObject {
  public:
    explicit TabRowDrag(QObject* parent) : QObject(parent) {}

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
            if (mouse->button() != Qt::LeftButton || !empty(widget, mouse->position().toPoint()))
                return false;
            if (event->type() == QEvent::MouseButtonDblClick) {
                WindowsTitleBar::toggleMaximized(widget->window()->windowHandle());
                return true;
            }
            pressed_ = mouse->position().toPoint();
            pressing_ = true;
            return false;
        }
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (pressing_ && (mouse->position().toPoint() - pressed_).manhattanLength() >=
                                 QApplication::startDragDistance()) {
                pressing_ = false;
                if (QWindow* handle = widget->window()->windowHandle())
                    handle->startSystemMove();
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
    [[nodiscard]] static bool empty(QWidget* widget, const QPoint& position) {
        if (const auto* bar = qobject_cast<QTabBar*>(widget))
            return bar->tabAt(position) < 0 && widget->childAt(position) == nullptr;
        // A tab widget's own area: only its top row, not the pane below it.
        if (const auto* tabs = qobject_cast<QTabWidget*>(widget))
            return position.y() < tabs->tabBar()->geometry().bottom() &&
                   widget->childAt(position) == nullptr;
        return widget->childAt(position) == nullptr;
    }

    QPoint pressed_;
    bool pressing_{false};
};
} // namespace

bool WindowsTitleBar::wanted() {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == QStringLiteral("windows"))
        return true;
#endif
    return forced;
}

void WindowsTitleBar::setForced(const bool value) { forced = value; }

void WindowsTitleBar::toggleMaximized(QWindow* window) {
    if (window == nullptr)
        return;
    if (window->windowStates().testFlag(Qt::WindowMaximized))
        window->showNormal();
    else
        window->showMaximized();
}

WindowsTitleBar::WindowsTitleBar(QMainWindow* window)
    : QObject(window), window_(window), buttons_(new CaptionButtons(window)) {
    window_->setWindowFlags(window_->windowFlags() | Qt::ExpandedClientAreaHint |
                            Qt::NoTitleBarBackgroundHint);
    window_->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    connect(buttons_->minimizeButton(), &QAbstractButton::clicked, window_,
            &QWidget::showMinimized);
    connect(buttons_->maximizeButton(), &QAbstractButton::clicked, this,
            [this] { toggleMaximized(window_->windowHandle()); });
    connect(buttons_->closeButton(), &QAbstractButton::clicked, window_, &QWidget::close);
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == QStringLiteral("windows")) {
        // A native child of its own, so it can stack above the native views that reach the top
        // edge. Its siblings stay as they are.
        const bool siblings =
            QCoreApplication::testAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
        QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
        buttons_->setAttribute(Qt::WA_DontCreateNativeAncestors);
        buttons_->setAttribute(Qt::WA_NativeWindow);
        window_->winId();
        buttons_->winId();
        QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings, siblings);
        qApp->installNativeEventFilter(this);
    }
#endif
    qApp->installEventFilter(this);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            [this] { schedule(); });
    place();
}

int WindowsTitleBar::reserved() const {
    return window_->isFullScreen() ? 0
                                   : CaptionButtons::widthFor(faifo::Appearance::instance().zoom());
}

void WindowsTitleBar::reserveTabRow(QTabWidget* tabs, const int reserved) {
    if (tabs == nullptr)
        return;
    QWidget* holder = tabs->property("captionReserve").value<QWidget*>();
    if (holder == nullptr) {
        if (reserved <= 0)
            return;
        // The corner keeps its own actions; the holder adds the room after them.
        QWidget* corner = tabs->cornerWidget(Qt::TopRightCorner);
        holder = new QWidget(tabs);
        holder->setObjectName(QStringLiteral("captionReserve"));
        auto* layout = new QHBoxLayout(holder);
        layout->setSpacing(0);
        layout->setContentsMargins(0, 0, 0, 0);
        if (corner != nullptr) {
            layout->addWidget(corner, 0, Qt::AlignVCenter);
            corner->show();
        }
        tabs->setCornerWidget(holder, Qt::TopRightCorner);
        holder->show();
        tabs->setProperty("captionReserve", QVariant::fromValue(holder));
        auto* drag = new TabRowDrag(holder);
        holder->installEventFilter(drag);
        tabs->tabBar()->installEventFilter(drag);
        tabs->installEventFilter(drag);
    }
    const int height =
        reserved > 0 ? TitleBand::bandHeight(faifo::Appearance::instance().zoom()) : 0;
    const QMargins margins(0, 0, reserved, 0);
    if (holder->layout()->contentsMargins() == margins && holder->minimumHeight() == height &&
        tabs->tabBar()->minimumHeight() == height)
        return;
    holder->layout()->setContentsMargins(margins);
    holder->setMinimumHeight(height);
    tabs->tabBar()->setMinimumHeight(height);
    // QTabWidget lays out its corner and tab bar again only when told its hints changed.
    tabs->setCornerWidget(holder, Qt::TopRightCorner);
}

void WindowsTitleBar::schedule() {
    if (scheduled_)
        return;
    scheduled_ = true;
    QTimer::singleShot(0, this, [this] {
        scheduled_ = false;
        emit layoutChanged();
        place();
    });
}

void WindowsTitleBar::place() {
    const qreal zoom = faifo::Appearance::instance().zoom();
    const int width = CaptionButtons::widthFor(zoom);
    buttons_->setMaximized(window_->isMaximized());
    buttons_->setGeometry(window_->width() - width, 0, width, TitleBand::bandHeight(zoom));
    buttons_->setVisible(!window_->isFullScreen());
    // Above whatever native view arrived since.
    buttons_->raise();
#ifdef Q_OS_WIN
    // Qt's own overlay for an expanded client area would draw its title and buttons here.
    if (buttons_->testAttribute(Qt::WA_WState_Created)) {
        const auto top = reinterpret_cast<HWND>(window_->winId());
        if (const HWND overlay = FindWindowExW(top, nullptr, L"_q_titlebar", nullptr))
            ShowWindow(overlay, SW_HIDE);
    }
#endif
}

bool WindowsTitleBar::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::Resize:
    case QEvent::WindowStateChange: {
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (widget != nullptr && widget->window() == window_ && widget != buttons_ &&
            !buttons_->isAncestorOf(widget)) {
            schedule();
        }
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

#ifdef Q_OS_WIN
namespace {
// The invisible resize border at this window's scale.
int borderThickness(const HWND window) {
    const UINT dpi = GetDpiForWindow(window);
    return GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// Whether `point` (screen, physical) is over the maximize button's third of the buttons.
bool overMaximize(const HWND buttons, const POINT& point) {
    RECT rect{};
    if (!IsWindowVisible(buttons) || !GetWindowRect(buttons, &rect))
        return false;
    const LONG third = (rect.right - rect.left) / 3;
    return point.y >= rect.top && point.y < rect.bottom && point.x >= rect.left + third &&
           point.x < rect.left + 2 * third;
}
} // namespace
#endif

bool WindowsTitleBar::nativeEventFilter(const QByteArray&, void* message, qintptr* result) {
#ifdef Q_OS_WIN
    const auto* msg = static_cast<MSG*>(message);
    if (!buttons_->testAttribute(Qt::WA_WState_Created))
        return false;
    const auto top = reinterpret_cast<HWND>(window_->winId());
    const auto buttons = reinterpret_cast<HWND>(buttons_->winId());
    const bool isTop = msg->hwnd == top;
    if (!isTop && GetAncestor(msg->hwnd, GA_ROOT) != top)
        return false;

    const bool resizable = !IsZoomed(top) && !window_->isFullScreen();
    const auto setHover = [this](const bool hovered, const bool pressed) {
        buttons_->maximizeButton()->setNativeState(hovered, pressed);
    };
    // A message taken from the queue (the frame's mouse messages) comes through the event
    // dispatcher, which gives no result to write; consuming it is the whole answer.
    const auto answer = [result](const LRESULT value) {
        if (result != nullptr)
            *result = value;
        return true;
    };

    if (msg->message == WM_NCHITTEST) {
        const POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        RECT rect{};
        GetWindowRect(top, &rect);
        const bool onTopEdge =
            resizable && point.y >= rect.top && point.y < rect.top + borderThickness(top);
        if (!isTop) {
            // A native child covering the edge or the maximize button lets the window answer.
            if (!onTopEdge && !overMaximize(buttons, point))
                return false;
            return answer(HTTRANSPARENT);
        }
        // The left, right and bottom borders are still outside the client area.
        const LRESULT frame = DefWindowProcW(top, WM_NCHITTEST, msg->wParam, msg->lParam);
        if (frame != HTCLIENT && frame != HTCAPTION && frame != HTNOWHERE)
            return answer(frame);
        if (onTopEdge) {
            const int corner = 2 * borderThickness(top);
            return answer(point.x < rect.left + corner     ? HTTOPLEFT
                          : point.x >= rect.right - corner ? HTTOPRIGHT
                                                           : HTTOP);
        }
        return answer(overMaximize(buttons, point) ? HTMAXBUTTON : HTCLIENT);
    }
    if (!isTop)
        return false;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (!msg->wParam)
            return false;
        // As Qt does for an expanded client area, but with the border at this window's scale:
        // Qt's is the 96 dpi one, which cuts the content of a maximized window above 100%.
        RECT& client = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam)->rgrc[0];
        const int border = borderThickness(top);
        if (IsZoomed(top) && !window_->isFullScreen())
            client.top += border;
        client.left += border;
        client.right -= border;
        client.bottom -= border;
        return answer(0);
    }
    case WM_NCMOUSEMOVE:
        setHover(msg->wParam == HTMAXBUTTON,
                 msg->wParam == HTMAXBUTTON && (GetKeyState(VK_LBUTTON) & 0x8000) != 0);
        if (msg->wParam == HTMAXBUTTON) {
            TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT, top, 0};
            TrackMouseEvent(&track);
        }
        return false;
    case WM_NCMOUSELEAVE:
        setHover(false, false);
        return false;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        // Kept from the default handling, which draws the classic button.
        setHover(true, true);
        return answer(0);
    case WM_NCLBUTTONUP:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        setHover(false, false);
        toggleMaximized(window_->windowHandle());
        return answer(0);
    case WM_SYSCOMMAND:
        // Alt on its own opens the app menu; without this Windows enters its own menu mode.
        // Alt+Space, which carries the space, still opens the system menu.
        if ((msg->wParam & 0xFFF0) == SC_KEYMENU && msg->lParam == 0)
            return answer(0);
        return false;
    default:
        return false;
    }
#else
    Q_UNUSED(message)
    Q_UNUSED(result)
    return false;
#endif
}

} // namespace faifocode
