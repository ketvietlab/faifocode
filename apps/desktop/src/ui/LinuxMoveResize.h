#pragma once

#include <Qt>

class QMouseEvent;
class QWindow;

namespace faifocode::linux_move_resize {

// Whether the window manager moves and resizes a window when the window asks: always on Wayland,
// and on X11 when it lists _NET_WM_MOVERESIZE. A display without a window manager lists nothing.
[[nodiscard]] bool available();

// Hands the press the pointer is in to the window manager. QWindow's own calls start from where
// the pointer last was in this very window, which on X11 is out of date when the press went to a
// native child: the window jumps. These start from where the pointer is.
bool move(QWindow* window);
bool resize(QWindow* window, Qt::Edges edges);

// The native window a press of the left button went to, before move() or resize() hands it on.
void pressed(QWindow* view);

// Ends the press for the application. On X11 the release goes to the window manager, and a view
// left waiting for it takes the next click for part of the drag. move() and resize() do this.
void endPress();

// A release that still reached the application after move() or resize(): the window manager had
// not taken the pointer yet, and would otherwise keep the window on it.
void released(QWindow* window, const QMouseEvent* release);

} // namespace faifocode::linux_move_resize
