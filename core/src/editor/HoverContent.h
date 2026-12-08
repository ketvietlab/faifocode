#pragma once

#include <QString>
#include <QStringList>

namespace faifocode {

// What a hover card shows: a code block, Markdown below it and a muted footer.
struct HoverContent final {
    QString code;
    QString language; // for the code block: `typescript`, `javascript`
    QString markdown;
    QString footer; // where an imported declaration comes from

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

// A declaration another file exports, read from the declaration store (ADR 0138): its
// signature and doc comment as written there, and `source` (the file, relative to the importing
// one) as the footer. `input.name` is unused.
[[nodiscard]] HoverContent importedHover(const LocalHoverInput& input, const QString& source);

// A namespace import: the module it names.
[[nodiscard]] HoverContent moduleHover(const QString& specifier, const QString& source);

// The Markdown of a doc comment: delimiters and leading `*` removed, JSDoc tags as Markdown.
// For `onlyParameter`, only that parameter's `@param` text.
[[nodiscard]] QString docCommentMarkdown(const QString& comment, const QString& onlyParameter = {});

// Cuts code to `maxHoverCodeLines`, keeping its own indentation relative to the first line.
[[nodiscard]] QString trimCode(const QString& code);

} // namespace faifocode
