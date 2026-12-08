#pragma once

#include "FaifoTokens.h"
class QString;
class QTextDocument;

namespace faifocode {
struct ColorScheme;
// Colour only fenced code; never rewrite source, links or Markdown blocks.
void applyTranscriptSyntax(QTextDocument* document, faifo::Theme theme,
                           const ColorScheme* resolved = nullptr);
// Colour the lines of a plain-text document that hold `command` as shell, the rest as they are.
// An activity's details start with its command and add cwd, exit code and duration below it.
void applyShellCommandSyntax(QTextDocument* document, const QString& command, faifo::Theme theme,
                             const ColorScheme* resolved = nullptr);
} // namespace faifocode
