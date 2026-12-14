#pragma once
#include "ui/theme/ColorScheme.h"
class QTextDocument;
namespace faifocode {
// The caller supplies a resolved snapshot. Reuses the document's highlighter;
// unchanged snapshots perform no resolution or rehighlight on streaming deltas.
void applySchemeDocumentSyntax(QTextDocument* document, const ColorScheme& resolved,
                               bool enabled = true);
// Marks each fenced block without a language that reads as shell (most lines start a command
// or continue one) as `shell`, and recolours it. Writers often leave the language off a
// command listing.
void markUntaggedShellBlocks(QTextDocument* document);
} // namespace faifocode
