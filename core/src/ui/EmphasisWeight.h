#pragma once

#include <QFont>

namespace faifocode {

// The weight that draws bold code in `font` with a face the family has: its real bold (600 or
// more, the closest to 700), else Medium. Asking Qt for 700 from a family that stops at Medium,
// as Porto Faifo Mono does, emboldens the outlines: heavy strokes, and on Windows glyphs wider
// than the column (ADR 0134).
[[nodiscard]] int emphasisWeight(const QFont& font);

} // namespace faifocode
