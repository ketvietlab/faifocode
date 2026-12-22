#pragma once

#include "terminal/TerminalProfile.h"
#include "ui/theme/ColorScheme.h"

#include "FaifoAppearance.h"

#include <array>
#include <utility>

namespace faifocode {

class ThemeSchemeController;

// The names ThemeManager saved, so an existing preference survives the move to the kit.
inline constexpr std::array<std::pair<const char*, faifo::Appearance::Mode>, 3>
    terminalAppearanceModes{{
        {"system", faifo::Appearance::Mode::System},
        {"light", faifo::Appearance::Mode::Light},
        {"dark", faifo::Appearance::Mode::Dark},
    }};
inline constexpr auto terminalAppearanceKey = "appearance/theme";
inline constexpr auto terminalInterfaceZoomKey = "appearance/interfaceZoom";

// Applies the appearance saved under appearance/theme ("system", "light" or "dark") to
// faifo::Appearance. Call once, before the first window; that window then loads
// the canonical committed selection, migrating the legacy value only once.
void restoreTerminalAppearance();

// The application's scheme selection, shared by its windows.
[[nodiscard]] ThemeSchemeController* terminalSchemes();

// What a tab with this profile is drawn with: the scheme it names, or the app's, light or dark,
// with the profile's own colors on top.
[[nodiscard]] ColorScheme terminalProfileScheme(const TerminalProfile& profile);
// The profile's font family, or the kit's monospace (Porto Faifo Mono when it is installed).
[[nodiscard]] QString terminalProfileFontFamily(const TerminalProfile& profile);

} // namespace faifocode
