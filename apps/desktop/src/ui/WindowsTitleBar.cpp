#include "ui/WindowsTitleBar.h"

#include "ui/CaptionButtons.h"
#include "ui/OneBandHeader.h"
#include "ui/TitleBand.h"

#include "FaifoAppearance.h"
#include "FaifoDialog.h"

#include <QApplication>
#include <QMainWindow>
#include <QWindow>
#include <QtMath>

#include <algorithm>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <windowsx.h>
#endif

namespace faifocode {

bool WindowsTitleBar::available() {
#ifdef Q_OS_WIN
    return QGuiApplication::platformName() == QStringLiteral("windows");
#else
    return false;
#endif
}

WindowsTitleBar::WindowsTitleBar(QMainWindow* window, OneBandHeader* header)
    : QObject(window), window_(window), header_(header), buttons_(new CaptionButtons(window)) {
    header->setButtonsWidget(buttons_);
    window_->setWindowFlags(window_->windowFlags() | Qt::ExpandedClientAreaHint |
                            Qt::NoTitleBarBackgroundHint);
    window_->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    connect(buttons_->minimizeButton(), &QAbstractButton::clicked, window_,
            &QWidget::showMinimized);
    connect(buttons_->maximizeButton(), &QAbstractButton::clicked, this,
            [this] { OneBandHeader::toggleMaximized(window_->windowHandle()); });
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
    // The buttons sit at the right and follow what is shown, the window's size and the zoom.
    const auto takeRoom = [header] {
        header->setButtonsRoom(0, CaptionButtons::widthFor(faifo::Appearance::instance().zoom()));
    };
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, takeRoom);
    connect(header, &OneBandHeader::changed, this, [this] { place(); });
    connect(header, &OneBandHeader::endSurfaceChanged, buttons_, &CaptionButtons::setOnTabRow);
    qApp->installEventFilter(this);
    takeRoom();
    place();
}

bool WindowsTitleBar::eventFilter(QObject* watched, QEvent* event) {
    const auto type = event->type();
    if (type != QEvent::Show && type != QEvent::Hide)
        return false;
    // A dialog drawn inside this window covers the band; the buttons stack above it.
    if (auto* dialog = qobject_cast<faifo::Dialog*>(watched);
        dialog && dialog->window() == window_) {
        if (!dialogs_.contains(dialog)) {
            dialogs_.append(dialog);
            // A widget reports its end while it still looks alive, so it is dropped here.
            connect(dialog, &QObject::destroyed, this, [this](QObject* gone) {
                dialogs_.removeIf([gone](const QWidget* listed) { return listed == gone; });
                dimUnderDialogs();
            });
        }
        dimUnderDialogs();
    }
    return false;
}

void WindowsTitleBar::dimUnderDialogs() {
    if (buttons_ == nullptr)
        return;
    buttons_->setDimmed(std::ranges::any_of(dialogs_, [this](const QWidget* dialog) {
        return dialog->isVisible() && dialog->window() == window_;
    }));
}

// Qt 6.11 takes an expanded client area's side borders to be 2 px (times the rounded scale) each
// thinner than WM_NCCALCSIZE makes them, its own handler included, so the window's width runs
// past what is on screen. Measured, so that it is nothing once Qt agrees with Windows.
int WindowsTitleBar::clippedWidth() const {
#ifdef Q_OS_WIN
    // Another platform plugin's window ids are not window handles.
    if (QGuiApplication::platformName() != QStringLiteral("windows") ||
        !buttons_->testAttribute(Qt::WA_WState_Created))
        return 0;
    RECT client{};
    // Minimized, the client area is empty.
    if (!GetClientRect(reinterpret_cast<HWND>(window_->winId()), &client) || client.right <= 0)
        return 0;
    const int shown = qFloor(client.right / window_->devicePixelRatioF());
    // Bounded: between a native resize and Qt hearing of it the two differ by anything.
    return std::clamp(window_->width() - shown, 0, 8);
#else
    return 0;
#endif
}

void WindowsTitleBar::place() {
    if (buttons_ == nullptr)
        return;
    const qreal zoom = faifo::Appearance::instance().zoom();
    const int width = CaptionButtons::widthFor(zoom);
    const int clipped = clippedWidth();
    window_->setContentsMargins(0, 0, clipped, 0);
    buttons_->setMaximized(window_->isMaximized());
    buttons_->setGeometry(window_->width() - clipped - width, 0, width,
                          TitleBand::bandHeight(zoom));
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
    if (buttons_ == nullptr || !buttons_->testAttribute(Qt::WA_WState_Created))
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
        POINT inside = point;
        ScreenToClient(top, &inside);
        RECT client{};
        GetClientRect(top, &client);
        // The top edge gives way to what is clicked: a control, a window button among them,
        // keeps all of itself. The side borders, outside the client area, keep the corners.
        bool onTopEdge =
            resizable && point.y >= rect.top && point.y < rect.top + borderThickness(top);
        if (onTopEdge && header_ != nullptr) {
            const qreal scale = window_->devicePixelRatioF();
            onTopEdge = inside.x < 0 || inside.x >= client.right ||
                        header_->isDragArea({qFloor(inside.x / scale), qFloor(inside.y / scale)});
        }
        if (!isTop) {
            // A native child covering the edge or the maximize button lets the window answer.
            if (!onTopEdge && !overMaximize(buttons, point))
                return false;
            return answer(HTTRANSPARENT);
        }
        if (onTopEdge) {
            const int corner = 2 * borderThickness(top);
            return answer(point.x < rect.left + corner     ? HTTOPLEFT
                          : point.x >= rect.right - corner ? HTTOPRIGHT
                                                           : HTTOP);
        }
        // The left, right and bottom borders are still outside the client area. Inside it
        // Windows would answer for its own top border, over the corner of the close button.
        if (!PtInRect(&client, inside)) {
            const LRESULT frame = DefWindowProcW(top, WM_NCHITTEST, msg->wParam, msg->lParam);
            if (frame != HTCLIENT && frame != HTCAPTION && frame != HTNOWHERE)
                return answer(frame);
        }
        return answer(overMaximize(buttons, point) ? HTMAXBUTTON : HTCLIENT);
    }
    if (!isTop)
        return false;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (!msg->wParam)
            return false;
        // Full screen has no border to keep clear: the content takes the whole screen.
        if (window_->isFullScreen())
            return answer(0);
        // As Qt does for an expanded client area, but with the border at this window's scale:
        // Qt's is the 96 dpi one, which cuts the content of a maximized window above 100%.
        RECT& client = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam)->rgrc[0];
        const int border = borderThickness(top);
        if (IsZoomed(top))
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
        OneBandHeader::toggleMaximized(window_->windowHandle());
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
