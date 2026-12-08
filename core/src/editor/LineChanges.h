#pragma once

#include <QByteArray>

#include <vector>

namespace faifocode {

// A run of lines that differ from the base a file is compared with, as the gutter shows it.
struct LineChange final {
    enum class Kind { Added, Modified, Deleted };

    Kind kind{Kind::Added};
    // Zero-based line of the current text. Lines removed from the base have no line of their
    // own: a deletion marks the line that now follows them, or the last line at the end.
    int firstLine{0};
    // Zero for a deletion.
    int lineCount{0};

    bool operator==(const LineChange&) const = default;
};

// Compares two texts line by line. A line ending in "\r\n" equals the same line ending in
// "\n". When the texts differ in too many places to compare cheaply, the differing middle is
// reported as one modified run.
[[nodiscard]] std::vector<LineChange> compareLines(const QByteArray& base,
                                                   const QByteArray& current);

} // namespace faifocode
