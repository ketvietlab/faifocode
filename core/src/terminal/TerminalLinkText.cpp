#include "terminal/TerminalLinkText.h"

#include <QRegularExpression>

#include <algorithm>

namespace faifocode {
namespace {

constexpr int maximumStarts = 8;
constexpr int maximumEnds = maximumPathCandidates / maximumStarts;
constexpr qsizetype maximumPathLength = 4096;
// The longest ":line:column" that is read.
constexpr qsizetype maximumSuffixLength = 20;

bool isBoxDrawing(const QChar character) {
    return character.unicode() >= 0x2500 && character.unicode() <= 0x259f;
}

bool endsBefore(const QChar character) {
    return character.isSpace() || isBoxDrawing(character) ||
           QStringLiteral("\"'`)]}>,;:|=").contains(character);
}

bool startsAfter(const QChar character) {
    return character.isSpace() || isBoxDrawing(character) ||
           QStringLiteral("\"'`([{<,;:|=").contains(character);
}

// A full stop that ends a sentence rather than starting a file extension.
bool endsSentence(const QString& text, const qsizetype index) {
    return QStringLiteral(".!?").contains(text.at(index)) &&
           (index + 1 == text.size() || endsBefore(text.at(index + 1)));
}

// Reads ":12" or ":12:5" at `index`; returns where it ends, or `index` when there is none.
qsizetype readLineAndColumn(const QString& text, const qsizetype index, int& line, int& column) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\G:([0-9]{1,9})(?![0-9A-Za-z_])(?::([0-9]{1,9})(?![0-9A-Za-z_]))?)"));
    const QRegularExpressionMatch match = pattern.match(text, index);
    if (!match.hasMatch())
        return index;
    line = match.captured(1).toInt();
    column = match.captured(2).toInt();
    return match.capturedEnd();
}

} // namespace

std::optional<TerminalTextSpan> webAddressAt(const QString& text, const qsizetype index) {
    static const QRegularExpression address(
        QStringLiteral(R"((?<![A-Za-z0-9])https?://[^\s"'<>`{}|\\^\x{2500}-\x{259f}]+)"),
        QRegularExpression::CaseInsensitiveOption);
    auto matches = address.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        if (match.capturedStart() > index)
            break;
        QStringView found = match.capturedView();
        const auto unopened = [&found](const QChar opening, const QChar closing) {
            return found.endsWith(closing) && found.count(closing) > found.count(opening);
        };
        while (QStringLiteral(".,;:!?*").contains(found.back()) ||
               unopened(QLatin1Char('('), QLatin1Char(')')) ||
               unopened(QLatin1Char('['), QLatin1Char(']')))
            found.chop(1);
        const qsizetype end = match.capturedStart() + found.size();
        if (index < end)
            return TerminalTextSpan{match.capturedStart(), end};
    }
    return std::nullopt;
}

QVector<TerminalPathCandidate> pathCandidatesAt(const QString& text, const qsizetype index,
                                                const QVector<qsizetype>& rowStarts) {
    if (index < 0 || index >= text.size() || text.at(index).isSpace())
        return {};

    QVector<qsizetype> starts;
    const qsizetype firstStart = std::max<qsizetype>(0, index - maximumPathLength);
    for (qsizetype start = index; start >= firstStart && starts.size() < maximumStarts; --start) {
        if (text.at(start).isSpace())
            continue;
        if (start == 0 || startsAfter(text.at(start - 1)) || rowStarts.contains(start))
            starts.append(start);
    }

    struct End final {
        qsizetype path{0};
        qsizetype span{0};
        int line{0};
        int column{0};
    };
    QVector<End> ends;
    const qsizetype lastEnd = std::min(text.size(), index + maximumPathLength);
    for (qsizetype end = std::max<qsizetype>(1, index - maximumSuffixLength);
         end <= lastEnd && ends.size() < maximumEnds; ++end) {
        if (text.at(end - 1).isSpace())
            continue;
        if (end < text.size() && !endsBefore(text.at(end)) && !endsSentence(text, end) &&
            !rowStarts.contains(end))
            continue;
        End found{end, end};
        if (end < text.size())
            found.span = readLineAndColumn(text, end, found.line, found.column);
        if (found.span > index)
            ends.append(found);
    }

    QVector<TerminalPathCandidate> candidates;
    for (const qsizetype start : starts) {
        for (const End& end : ends) {
            if (end.path > start)
                candidates.append({{start, end.span},
                                   text.sliced(start, end.path - start),
                                   end.line,
                                   end.column});
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const TerminalPathCandidate& left, const TerminalPathCandidate& right) {
                         return left.path.size() > right.path.size();
                     });
    return candidates;
}

} // namespace faifocode
