#pragma once

class QTextDocument;
namespace faifo {
struct MarkdownRecipe;
}

namespace faifocode {
void styleTranscriptTables(QTextDocument* document, const faifo::MarkdownRecipe& recipe,
                           double zoom, double codePadding);
}
