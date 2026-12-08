#include "editor/IndentationDetection.h"

#include <array>

namespace faifocode {
namespace {

// Enough lines to tell how a file indents without reading the whole of a large one.
constexpr int maximumLinesRead = 10000;
constexpr int maximumStep = 8;

} // namespace

std::optional<DetectedIndentation> detectIndentation(const QByteArray& text) {
    int tabLines = 0;
    int spaceLines = 0;
    // How often each change of indentation between neighbouring lines occurs, by its size.
    std::array<int, maximumStep + 1> steps{};
    int previousSpaces = 0;
    int linesRead = 0;
    qsizetype start = 0;
    while (start < text.size() && linesRead < maximumLinesRead) {
        qsizetype end = text.indexOf('\n', start);
        if (end < 0)
            end = text.size();
        const QByteArrayView line(text.constData() + start, end - start);
        start = end + 1;
        ++linesRead;

        qsizetype content = 0;
        while (content < line.size() && (line.at(content) == ' ' || line.at(content) == '\t'))
            ++content;
        // Blank lines say nothing, and a block comment's ` *` lines sit one space in.
        if (content == line.size() || line.at(content) == '\r' || line.at(content) == '*')
            continue;
        if (line.at(0) == '\t') {
            ++tabLines;
            continue;
        }
        if (line.mid(0, content).contains('\t'))
            continue;
        const int spaces = static_cast<int>(content);
        if (spaces > 0)
            ++spaceLines;
        const int step =
            spaces > previousSpaces ? spaces - previousSpaces : previousSpaces - spaces;
        // A one-space change is alignment, not a level.
        if (step >= 2 && step <= maximumStep)
            ++steps[static_cast<std::size_t>(step)];
        previousSpaces = spaces;
    }

    if (tabLines == 0 && spaceLines == 0)
        return std::nullopt;
    if (tabLines > spaceLines)
        return DetectedIndentation{true, 0};
    int width = 0;
    for (int step = 2; step <= maximumStep; ++step) {
        if (steps[static_cast<std::size_t>(step)] > steps[static_cast<std::size_t>(width)])
            width = step;
    }
    if (width == 0)
        return std::nullopt;
    return DetectedIndentation{false, width};
}

} // namespace faifocode
