#pragma once

#include <QColor>
#include <QHash>
#include <QRgb>

#include <vterm.h>

namespace faifocode {

// The color that shows when a translucent one is painted over an opaque background.
[[nodiscard]] QColor blendedOver(const QColor& color, const QColor& background);

// The WCAG contrast of two opaque colors, from 1 to 21.
[[nodiscard]] double contrastRatio(const QColor& first, const QColor& second);

// Keeps text in a scheme's own colors readable on whatever it is painted on. A scheme has one white
// for text on a page and on a blue fill, so no single value of it can suit both.
class TerminalTextColors final {
  public:
    // Text from this contrast on keeps its exact color; other text is moved to the target.
    static constexpr double minimumContrast = 3.0;
    static constexpr double targetContrast = 4.5;

    // Both colors are opaque. The answer is remembered for each pair.
    [[nodiscard]] QColor readable(const QColor& text, const QColor& background);
    void clear() { known_.clear(); }

    // Whether the text of a cell may be adjusted: not in a color the program chose itself, not when
    // it hides the text in its own fill, and not for characters that join into shapes.
    [[nodiscard]] static bool mayAdjust(const VTermScreenCell& cell);

  private:
    QHash<quint64, QRgb> known_;
};

} // namespace faifocode
