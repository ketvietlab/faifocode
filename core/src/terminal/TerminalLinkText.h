#pragma once

#include <QString>
#include <QVector>

#include <optional>

namespace faifocode {

// Finds what may be a link around one character of a line. Only text is read here: whether a path
// names a file, and whether anything may open, is TerminalLinkPolicy's to say.

struct TerminalTextSpan final {
    qsizetype start{0};
    qsizetype end{0}; // After the last character.
};

// The http or https address around `index`, without the punctuation of the sentence it is in.
[[nodiscard]] std::optional<TerminalTextSpan> webAddressAt(const QString& text, qsizetype index);

struct TerminalPathCandidate final {
    TerminalTextSpan span; // With the :line:column.
    QString path;
    int line{0};
    int column{0};
};

inline constexpr int maximumPathCandidates = 128;

// What could be a path around `index`, longest first. A name may contain spaces and any
// punctuation, so only the disk can tell where it ends. `rowStarts` are where the rows of a wrapped
// line begin: a full row may also just end there.
[[nodiscard]] QVector<TerminalPathCandidate>
pathCandidatesAt(const QString& text, qsizetype index, const QVector<qsizetype>& rowStarts = {});

} // namespace faifocode
