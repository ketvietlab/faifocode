#pragma once

#include <QJsonArray>
#include <QStringList>

namespace faifocode {

// What a terminal showed, as Resume (#613) saves it: only text, without colors, control sequences
// or commands.
struct TerminalText final {
    QStringList lines; // A row of the terminal each, without the blanks at its end.
    QJsonArray marks;  // TerminalMarks::toJson(), counted from the first of `lines`.
};

} // namespace faifocode
