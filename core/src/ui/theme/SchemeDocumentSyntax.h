#pragma once
#include "ui/theme/ColorScheme.h"
#include <QString>
class QTextDocument;
namespace faifocode {
// The caller supplies a resolved snapshot. Reuses the document's highlighter;
// unchanged snapshots perform no resolution or rehighlight on streaming deltas.
void applySchemeDocumentSyntax(QTextDocument* document, const ColorScheme& resolved,
                               bool enabled = true);
// Markdown with `shell` added to each fence without a language whose lines read as shell (most
// lines start a command or continue one). Writers often leave the language off a command
// listing. Qt keeps no boundary between adjacent fenced blocks, so this works on the source.
[[nodiscard]] QString tagShellFences(const QString& markdown);
} // namespace faifocode
