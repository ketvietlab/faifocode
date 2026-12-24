#pragma once

#include "ui/CaptionButtons.h"

#include <QByteArray>
#include <QList>
#include <QPoint>
#include <QSize>
#include <QString>

// What a window that draws its own frame has to work out, apart from any platform: which window
// buttons go where, and which edge a point of the window resizes.
namespace faifocode {

// The window buttons at either end of the title bar, each list from left to right. A desktop
// may leave some out.
struct WindowButtonLayout {
    QList<CaptionButton::Kind> left;
    QList<CaptionButton::Kind> right;

    bool operator==(const WindowButtonLayout&) const = default;

    // All three at the right, for desktops whose setting is not known.
    [[nodiscard]] static WindowButtonLayout standard();
    // GNOME's button-layout: names split by commas, the left end before the colon. What this
    // window has no button for (the application menu, spacers) is left out.
    [[nodiscard]] static WindowButtonLayout fromGnome(const QString& setting);
    // KWin's configuration files, the user's first. A file that does not say leaves it to the
    // next one, and the last word is KWin's own default.
    [[nodiscard]] static WindowButtonLayout fromKWin(const QList<QByteArray>& files);
};

// Logical pixels inside the window's edge that resize it, and how far from a corner along the
// edges both of its sides move.
inline constexpr int kResizeEdge = 5;
inline constexpr int kResizeCorner = 14;
// Over a scroll bar at the edge, only the margin beside its handle.
inline constexpr int kResizeEdgeOnScrollBar = 2;

// The edges a press at `position` resizes in a window of `size`; none away from the edges. The
// top edge gives way to what is clicked: away from the corners it resizes only over
// `emptyBand`, so a control in the band keeps all of itself. `edge` is how deep the edges are.
[[nodiscard]] Qt::Edges resizeEdgesAt(const QPoint& position, const QSize& size, bool emptyBand,
                                      int edge = kResizeEdge);

} // namespace faifocode
