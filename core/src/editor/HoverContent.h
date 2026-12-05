#pragma once

#include <QString>
#include <QStringList>

namespace ketplus {

// What a hover card shows: a code block and Markdown below it.
struct HoverContent final {
    QString code;
    QString language; // for the code block: `typescript`, `javascript`
    QString markdown;

    [[nodiscard]] bool isEmpty() const noexcept { return code.isEmpty() && markdown.isEmpty(); }
};

// How a same-file definition reads, from what tree-sitter found in the buffer.
struct LocalHoverInput final {
    enum class Kind { parameter, variable, function, classType, type, import };
    Kind kind{Kind::variable};
    QString name;
    QString signature; // as written
    QString comment;   // the comment block above, with its delimiters
    QString language;
};

// Longer code is cut to this many lines, ending with a line `…`.
inline constexpr int maxHoverCodeLines = 12;

// A local definition: `(parameter) name: string` and its `@param` text for a parameter; the
// declaration and its doc comment (JSDoc tags as Markdown) otherwise.
[[nodiscard]] HoverContent localHover(const LocalHoverInput& input);

// The Markdown of a doc comment: delimiters and leading `*` removed, JSDoc tags as Markdown.
// For `onlyParameter`, only that parameter's `@param` text.
[[nodiscard]] QString docCommentMarkdown(const QString& comment, const QString& onlyParameter = {});

// Cuts code to `maxHoverCodeLines`, keeping its own indentation relative to the first line.
[[nodiscard]] QString trimCode(const QString& code);

} // namespace ketplus
