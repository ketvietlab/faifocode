#pragma once

#include <QString>
#include <QStringView>

namespace faifocode {

// Text a person decides on, written so that nothing in it is invisible or changes how the rest
// reads: control, formatting (bidirectional, zero-width), private-use and unassigned characters,
// blank characters other than the space, and variation selectors become \u{...} with their
// Unicode number. A backslash that would read as such a code is written as one too, so two
// different texts never look the same.
enum class VisibleLines {
    Kept,   // line breaks and tabs stay as they are
    Escaped // for a value shown on one line
};
[[nodiscard]] QString visibleText(QStringView text, VisibleLines lines = VisibleLines::Kept);

enum class VisibleLimit {
    Characters,
    JsonBytes // what the text takes inside a JSON document
};
struct VisiblePrefix final {
    QString text;
    qsizetype omitted{0}; // characters of the source that did not fit
};
// As much of the start as `limit` holds, never ending inside a code or a surrogate pair.
[[nodiscard]] VisiblePrefix visiblePrefix(QStringView text, qsizetype limit,
                                          VisibleLimit unit = VisibleLimit::Characters,
                                          VisibleLines lines = VisibleLines::Kept);

// What text takes inside a JSON document, as VisibleLimit::JsonBytes counts it.
[[nodiscard]] qsizetype visibleJsonBytes(QStringView written);

// How much there is to read, and whether blank space separates parts of it: "52 lines, 1204
// characters. 48 blank lines in a row." Empty for a text short enough to take in at once.
[[nodiscard]] QString textExtentNote(QStringView text);

} // namespace faifocode
