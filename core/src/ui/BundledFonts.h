#pragma once

#include <QStringList>

namespace faifocode {

// Registers every font under :/faifocode/fonts (Porto Faifo Sans and Porto Faifo Mono, compiled in
// by faifocode_cm_add_bundled_fonts). Call once, before the kit or a window reads a font family.
// Returns the families that were registered, e.g. "Porto Faifo Sans" and "Porto Faifo Mono".
QStringList registerBundledFonts();

} // namespace faifocode
