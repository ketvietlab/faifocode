#include "ui/LinuxMoveResize.h"

#include <QCursor>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPointer>
#include <QWindow>

#include <private/qhighdpiscaling_p.h>
#include <qpa/qwindowsysteminterface.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <string_view>
#include <utility>

namespace faifocode::linux_move_resize {
namespace {
struct FreeReply {
    void operator()(void* reply) const { std::free(reply); }
};
template <typename Reply> using XcbReply = std::unique_ptr<Reply, FreeReply>;

// _NET_WM_MOVERESIZE directions besides the edges.
constexpr uint32_t kMove = 8;
constexpr uint32_t kCancel = 11;

bool handed = false;
QPointer<QWindow> held; // where the button last went down

xcb_connection_t* x11Connection() {
    if (QGuiApplication::platformName() != QStringLiteral("xcb"))
        return nullptr;
    const auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    return x11 != nullptr ? x11->connection() : nullptr;
}

xcb_atom_t atom(xcb_connection_t* connection, const std::string_view name) {
    const auto cookie = xcb_intern_atom(connection, 1, uint16_t(name.size()), name.data());
    const XcbReply<xcb_intern_atom_reply_t> reply(
        xcb_intern_atom_reply(connection, cookie, nullptr));
    return reply != nullptr ? reply->atom : xcb_atom_t(XCB_ATOM_NONE);
}

bool listedByWindowManager(xcb_connection_t* connection) {
    const xcb_atom_t supported = atom(connection, "_NET_SUPPORTED");
    const xcb_atom_t moveResize = atom(connection, "_NET_WM_MOVERESIZE");
    if (supported == XCB_ATOM_NONE || moveResize == XCB_ATOM_NONE)
        return false;
    for (auto screen = xcb_setup_roots_iterator(xcb_get_setup(connection)); screen.rem > 0;
         xcb_screen_next(&screen)) {
        const auto cookie =
            xcb_get_property(connection, 0, screen.data->root, supported, XCB_ATOM_ATOM, 0, 4096);
        const XcbReply<xcb_get_property_reply_t> reply(
            xcb_get_property_reply(connection, cookie, nullptr));
        if (reply == nullptr || reply->format != 32)
            continue;
        const auto* atoms = static_cast<const xcb_atom_t*>(xcb_get_property_value(reply.get()));
        const auto* end = atoms + xcb_get_property_value_length(reply.get()) / sizeof(xcb_atom_t);
        if (std::find(atoms, end, moveResize) != end)
            return true;
    }
    return false;
}

uint32_t directionOf(const Qt::Edges edges) {
    // Clockwise from the top left corner, as the specification numbers them.
    const Qt::Edges order[] = {Qt::TopEdge | Qt::LeftEdge,     Qt::TopEdge,
                               Qt::TopEdge | Qt::RightEdge,    Qt::RightEdge,
                               Qt::BottomEdge | Qt::RightEdge, Qt::BottomEdge,
                               Qt::BottomEdge | Qt::LeftEdge,  Qt::LeftEdge};
    return uint32_t(std::find(std::begin(order), std::end(order), edges) - std::begin(order));
}

// False when the mouse does not hold its left button, as in a touch: Qt has its own way there.
bool ask(QWindow* window, const uint32_t direction) {
    xcb_connection_t* connection = x11Connection();
    if (connection == nullptr)
        return false;
    const auto id = xcb_window_t(window->winId());
    const XcbReply<xcb_query_pointer_reply_t> pointer(
        xcb_query_pointer_reply(connection, xcb_query_pointer(connection, id), nullptr));
    if (pointer == nullptr || (direction != kCancel && (pointer->mask & XCB_BUTTON_MASK_1) == 0))
        return false;
    xcb_client_message_event_t message{};
    message.response_type = XCB_CLIENT_MESSAGE;
    message.format = 32;
    message.window = id;
    message.type = atom(connection, "_NET_WM_MOVERESIZE");
    message.data.data32[0] = uint32_t(pointer->root_x);
    message.data.data32[1] = uint32_t(pointer->root_y);
    message.data.data32[2] = direction;
    message.data.data32[3] = XCB_BUTTON_INDEX_1;
    message.data.data32[4] = 1; // asked by an application
    // The press holds the pointer for this application until then.
    xcb_ungrab_pointer(connection, XCB_CURRENT_TIME);
    xcb_send_event(connection, 0, pointer->root,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   reinterpret_cast<const char*>(&message));
    xcb_flush(connection);
    handed = direction != kCancel;
    if (handed)
        endPress();
    return true;
}
} // namespace

bool available() {
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        return true;
    // Settled once: a window cannot change its frame later.
    static const bool listed = [] {
        xcb_connection_t* connection = x11Connection();
        return connection != nullptr && listedByWindowManager(connection);
    }();
    return listed;
}

bool move(QWindow* window) { return ask(window, kMove) || window->startSystemMove(); }

bool resize(QWindow* window, const Qt::Edges edges) {
    return ask(window, directionOf(edges)) || window->startSystemResize(edges);
}

void pressed(QWindow* view) { held = view; }

void endPress() {
    QWindow* view = held.data();
    held = nullptr;
    if (view == nullptr)
        return;
    const QPointF at = QCursor::pos();
    QWindowSystemInterface::handleMouseEvent(
        view, QHighDpi::toNativeLocalPosition(view->mapFromGlobal(at), view),
        QHighDpi::toNativePixels(at, view), Qt::NoButton, Qt::LeftButton,
        QEvent::MouseButtonRelease, Qt::NoModifier, Qt::MouseEventSynthesizedByApplication);
}

void released(QWindow* window, const QMouseEvent* release) {
    if (release->source() == Qt::MouseEventSynthesizedByApplication)
        return;
    held = nullptr;
    if (std::exchange(handed, false))
        ask(window, kCancel);
}

} // namespace faifocode::linux_move_resize
