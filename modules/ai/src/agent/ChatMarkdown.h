#pragma once

#include <QString>

#include <functional>

namespace faifocode::chat_markdown {

// Assistant Markdown as the transcript renders it: every '<' that could open raw HTML outside
// code is backslash-escaped. Qt's Markdown importer hands raw HTML to its HTML parser, and a tag
// that is never closed (a "<title>" placeholder in prose) hides all following text except code
// spans. Code spans, fenced and indented code blocks, autolinks and already escaped characters
// are left as they are, so the escaping never shows. Safe to call from worker threads.
QString escapeRawHtml(const QString& markdown);

// Escape raw HTML and make bare HTTP(S) URLs in prose explicit Markdown autolinks. Preserve
// code and existing links; the stored/copied message remains unchanged. Safe in worker threads.
QString prepareForDisplay(const QString& markdown);

// The same, with each image in prose replaced by the Markdown `image` returns for its label (as
// written) and its destination. Images at a network address become links first, as above.
using ImageRewriter = std::function<QString(const QString& label, const QString& destination)>;
QString prepareForDisplay(const QString& markdown, const ImageRewriter& image);

} // namespace faifocode::chat_markdown
