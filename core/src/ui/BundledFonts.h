#pragma once

#include <QStringList>

namespace ketplus {

// Registers every font under :/ketplus/fonts (Porto Faifo Sans and Porto Faifo Mono, compiled in
// by ketplus_cm_add_bundled_fonts). Call once, before the kit or a window reads a font family.
// Returns the families that were registered, e.g. "Porto Faifo Sans" and "Porto Faifo Mono".
QStringList registerBundledFonts();

} // namespace ketplus
