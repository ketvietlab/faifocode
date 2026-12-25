#include "terminal/TerminalTextColors.h"

#include <algorithm>
#include <cmath>

namespace faifocode {
namespace {

// A program can fill cells with any RGB color, so the pairs need a limit.
constexpr qsizetype maximumKnownPairs = 4096;

double linear(const int channel) {
    const double value = channel / 255.0;
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double luminance(const QColor& color) {
    return 0.2126 * linear(color.red()) + 0.7152 * linear(color.green()) +
           0.0722 * linear(color.blue());
}

// Mixing with black or white keeps the hue.
QColor mixed(const QColor& color, const int target, const int step, const int steps) {
    const auto channel = [=](const int from) { return from + (target - from) * step / steps; };
    return QColor(channel(color.red()), channel(color.green()), channel(color.blue()));
}

QColor adjusted(const QColor& text, const QColor& background) {
    constexpr int black = 0;
    constexpr int white = 255;
    constexpr int steps = 256;
    // Text stays on its side of the background if that side has room. One of the two always has:
    // black or white reaches 4.58 on any background.
    const bool lighter = luminance(text) > luminance(background);
    int target = lighter ? white : black;
    if (contrastRatio(QColor(target, target, target), background) <
        TerminalTextColors::targetContrast)
        target = lighter ? black : white;
    int tooClose = 0;
    int enough = steps;
    while (enough - tooClose > 1) {
        const int middle = (tooClose + enough) / 2;
        const QColor candidate = mixed(text, target, middle, steps);
        // On the way to the other side the text first passes the background itself.
        const bool past = target == white ? luminance(candidate) > luminance(background)
                                          : luminance(candidate) < luminance(background);
        if (past && contrastRatio(candidate, background) >= TerminalTextColors::targetContrast)
            enough = middle;
        else
            tooClose = middle;
    }
    return mixed(text, target, enough, steps);
}

bool isSchemeColor(const VTermColor& color) {
    // 38;5;0 to 38;5;15 name the 16 ANSI colors too, and look the same here.
    return VTERM_COLOR_IS_DEFAULT_FG(&color) || VTERM_COLOR_IS_DEFAULT_BG(&color) ||
           (VTERM_COLOR_IS_INDEXED(&color) && color.indexed.idx < 16);
}

// Box drawing, block elements, the two blocks for legacy computing, and Powerline separators. They
// continue the fill of a neighbor, so another shade would show as a seam.
bool joinsItsNeighbors(const uint32_t character) {
    return (character >= 0x2500 && character <= 0x259F) ||
           (character >= 0xE0B0 && character <= 0xE0D7) ||
           (character >= 0x1CC00 && character <= 0x1CEBF) ||
           (character >= 0x1FB00 && character <= 0x1FBFF);
}

} // namespace

QColor blendedOver(const QColor& color, const QColor& background) {
    if (color.alpha() == 255)
        return color;
    const qreal alpha = color.alphaF();
    return QColor::fromRgbF(color.redF() * alpha + background.redF() * (1 - alpha),
                            color.greenF() * alpha + background.greenF() * (1 - alpha),
                            color.blueF() * alpha + background.blueF() * (1 - alpha));
}

double contrastRatio(const QColor& first, const QColor& second) {
    const auto [darker, lighter] = std::minmax({luminance(first), luminance(second)});
    return (lighter + 0.05) / (darker + 0.05);
}

QColor TerminalTextColors::readable(const QColor& text, const QColor& background) {
    const quint64 pair = (quint64{text.rgb()} << 32) | background.rgb();
    if (const auto known = known_.constFind(pair); known != known_.cend())
        return QColor(*known);
    const QRgb color = contrastRatio(text, background) >= minimumContrast
                           ? text.rgb()
                           : adjusted(text, background).rgb();
    if (known_.size() >= maximumKnownPairs)
        known_.clear();
    known_.insert(pair, color);
    return QColor(color);
}

bool TerminalTextColors::mayAdjust(const VTermScreenCell& cell) {
    const VTermColor& text = cell.attrs.reverse != 0U ? cell.bg : cell.fg;
    if (!isSchemeColor(text) || joinsItsNeighbors(cell.chars[0]))
        return false;
    // Text in the very color of its own fill, as in ESC[30;40m, is meant not to be seen.
    return !(VTERM_COLOR_IS_INDEXED(&cell.fg) && VTERM_COLOR_IS_INDEXED(&cell.bg) &&
             cell.fg.indexed.idx == cell.bg.indexed.idx);
}

} // namespace faifocode
