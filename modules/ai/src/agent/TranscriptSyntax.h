#pragma once

#include "FaifoTokens.h"
class QTextDocument;

namespace ketplus {
struct ColorScheme;
// Colour only fenced code; never rewrite source, links or Markdown blocks.
void applyTranscriptSyntax(QTextDocument* document, faifo::Theme theme,
                           const ColorScheme* resolved = nullptr);
} // namespace ketplus
