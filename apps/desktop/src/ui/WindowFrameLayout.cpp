#include "ui/WindowFrameLayout.h"

#include <optional>

namespace faifocode {
namespace {
using Kind = CaptionButton::Kind;

void add(QList<Kind>& kinds, const Kind kind) {
    if (!kinds.contains(kind))
        kinds.append(kind);
}

QList<Kind> gnomeButtons(const QString& names) {
    QList<Kind> kinds;
    for (const QString& each : names.split(u',')) {
        const QString name = each.trimmed();
        if (name == QStringLiteral("minimize"))
            add(kinds, Kind::Minimize);
        else if (name == QStringLiteral("maximize"))
            add(kinds, Kind::Maximize);
        else if (name == QStringLiteral("close"))
            add(kinds, Kind::Close);
    }
    return kinds;
}

// KWin writes one letter for each button.
QList<Kind> kwinButtons(const QByteArray& letters) {
    QList<Kind> kinds;
    for (const char letter : letters) {
        if (letter == 'I')
            add(kinds, Kind::Minimize);
        else if (letter == 'A')
            add(kinds, Kind::Maximize);
        else if (letter == 'X')
            add(kinds, Kind::Close);
    }
    return kinds;
}

// A value of the decoration group; empty is a value too (no buttons at that end).
std::optional<QByteArray> decorationValue(const QByteArray& file, const QByteArray& key) {
    bool inGroup = false;
    std::optional<QByteArray> value;
    for (const QByteArray& each : file.split('\n')) {
        const QByteArray line = each.trimmed();
        if (line.startsWith('[')) {
            inGroup = line == "[org.kde.kdecoration2]";
            continue;
        }
        const qsizetype equals = line.indexOf('=');
        if (inGroup && equals > 0 && line.first(equals).trimmed() == key)
            value = line.sliced(equals + 1).trimmed();
    }
    return value;
}

QByteArray kwinValue(const QList<QByteArray>& files, const QByteArray& key,
                     const QByteArray& fallback) {
    for (const QByteArray& file : files) {
        if (const auto value = decorationValue(file, key))
            return *value;
    }
    return fallback;
}
} // namespace

WindowButtonLayout WindowButtonLayout::standard() {
    return {{}, {Kind::Minimize, Kind::Maximize, Kind::Close}};
}

WindowButtonLayout WindowButtonLayout::fromGnome(const QString& setting) {
    const qsizetype colon = setting.indexOf(u':');
    WindowButtonLayout layout{gnomeButtons(setting.left(colon)), {}};
    if (colon < 0)
        return layout;
    // A button stands at one end only.
    for (const Kind kind : gnomeButtons(setting.sliced(colon + 1))) {
        if (!layout.left.contains(kind))
            layout.right.append(kind);
    }
    return layout;
}

WindowButtonLayout WindowButtonLayout::fromKWin(const QList<QByteArray>& files) {
    WindowButtonLayout layout{kwinButtons(kwinValue(files, "ButtonsOnLeft", "MS")), {}};
    for (const Kind kind : kwinButtons(kwinValue(files, "ButtonsOnRight", "HIAX"))) {
        if (!layout.left.contains(kind))
            layout.right.append(kind);
    }
    return layout;
}

Qt::Edges resizeEdgesAt(const QPoint& position, const QSize& size, const bool emptyBand,
                        const int edge) {
    const int left = position.x();
    const int top = position.y();
    const int right = size.width() - 1 - left;
    const int bottom = size.height() - 1 - top;
    if (left < 0 || top < 0 || right < 0 || bottom < 0)
        return {};
    const bool onSide = left < edge || right < edge;
    const bool onTop = top < edge && (emptyBand || onSide);
    const bool onBottom = bottom < edge;
    Qt::Edges edges;
    if (!onSide && !onTop && !onBottom)
        return edges;
    // On a side, the ends near a corner move the edge across too; so do a top's or bottom's.
    edges.setFlag(Qt::LeftEdge, left < (onTop || onBottom ? kResizeCorner : edge));
    edges.setFlag(Qt::RightEdge, right < (onTop || onBottom ? kResizeCorner : edge));
    edges.setFlag(Qt::TopEdge, top < (onSide ? kResizeCorner : edge) && (onSide || onTop));
    edges.setFlag(Qt::BottomEdge, bottom < (onSide ? kResizeCorner : edge));
    return edges;
}

} // namespace faifocode
