#pragma once

#include "ui/WindowFrameLayout.h"

#include <QList>
#include <QObject>
#include <QPointer>

#include <optional>

class QMainWindow;
class QMouseEvent;
class QWidget;
class QWindow;

namespace faifocode {

class LinuxButtonSettings;
class OneBandHeader;

// The Linux frame of the one-band header (OneBandHeader), on X11 and Wayland alike: the window
// asks for no frame, and this draws a one-pixel border and the window buttons, at the ends and in
// the order the desktop has them. Moving and resizing are handed to the window manager, so
// snapping and tiling work as for any window.
class LinuxTitleBar final : public QObject {
    Q_OBJECT

  public:
    // True when the window manager will move and resize a window that has no frame: always on
    // Wayland, and on X11 when it says so. Settled once for the process, since a window cannot
    // change its frame later.
    [[nodiscard]] static bool available();
    // False when FAIFOCODE_SYSTEM_TITLE_BAR=1 asks for the system's title bar: a way out on a
    // desktop where this frame does not work.
    [[nodiscard]] static bool wanted();

    LinuxTitleBar(QMainWindow* window, OneBandHeader* header);

    [[nodiscard]] CaptionButtons* leftButtons() const { return left_; }
    [[nodiscard]] CaptionButtons* rightButtons() const { return right_; }
    void setButtonLayout(const WindowButtonLayout& layout);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void place();
    void takeRoom();
    void updateActive();
    // Gives a widget a native window of its own, so it can stack above the native views that
    // reach the window's edges.
    void makeNative(QWidget* widget);
    // Puts the buttons and the border back above a native view that has just been shown.
    void keepAbove(const QWindow* shown);
    [[nodiscard]] Qt::Edges edgesAt(QWindow* source, const QMouseEvent* event) const;
    void showCursor(Qt::Edges edges);

    QMainWindow* window_;
    QPointer<OneBandHeader> header_;
    // These go with the window's children, in an order this cannot count on.
    QPointer<CaptionButtons> left_;
    QPointer<CaptionButtons> right_;
    QList<QPointer<QWidget>> border_;
    LinuxButtonSettings* settings_{nullptr};
    WindowButtonLayout layout_;
    // The resize cursor shown now, over whichever native view the pointer is on.
    std::optional<Qt::CursorShape> cursor_;
    bool restacking_{false};
};

} // namespace faifocode
