#pragma once
#include "ui/theme/ColorScheme.h"
#include <array>
#include <ketplus/syntax/Tokens.h>
#include <string_view>

namespace faifocode {
struct LexerSchemeStyle {
    QColor fg;
    bool bold{false};
    bool italic{false};
    bool underline{false};
};
// The default themes tell code apart by colour alone. Of the bold styles in the shared syntax
// table they keep only what a Markdown author wrote: strong text and headings (ADR 0134).
[[nodiscard]] bool defaultThemeEmphasis(std::string_view lexer,
                                        const ketplus::syntax::TokenStyle& token);
// Uses the pinned syntax library's explicit style tables for every supported lexer.
// Roles a lexer cannot emit remain separate scheme data, with plain text fallback.
[[nodiscard]] std::array<LexerSchemeStyle, 256> lexillaSchemeStyles(std::string_view lexer,
                                                                    const ColorScheme& scheme);
} // namespace faifocode
