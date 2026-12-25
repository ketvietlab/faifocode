#include "VisibleText.h"

#include <QStringList>
#include <algorithm>
#include <limits>

namespace faifocode {
namespace {

bool isBlankLetter(const char32_t character) {
    // Letters and symbols that fonts draw as nothing or as a space.
    switch (character) {
    case 0x034F: // combining grapheme joiner
    case 0x115F: // Hangul fillers
    case 0x1160:
    case 0x17B4: // Khmer inherent vowels
    case 0x17B5:
    case 0x2800: // blank Braille pattern
    case 0x3164:
    case 0xFFA0:
        return true;
    default:
        return false;
    }
}

bool needsCode(const char32_t character, const VisibleLines lines) {
    if (character == U' ')
        return false;
    if (character == U'\n' || character == U'\t')
        return lines == VisibleLines::Escaped;
    switch (QChar::category(character)) {
    case QChar::Other_Control:
    case QChar::Other_Format:
    case QChar::Other_Surrogate:
    case QChar::Other_PrivateUse:
    case QChar::Other_NotAssigned:
    case QChar::Separator_Space:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph:
        return true;
    default:
        return isBlankLetter(character) || (character >= 0xFE00 && character <= 0xFE0F) ||
               (character >= 0x180B && character <= 0x180F) ||
               (character >= 0xE0100 && character <= 0xE01EF);
    }
}

} // namespace

qsizetype visibleJsonBytes(const QStringView written) {
    qsizetype bytes = 0;
    for (const QChar unit : written) {
        const auto code = unit.unicode();
        if (code == u'"' || code == u'\\' || code == u'\n' || code == u'\t')
            bytes += 2;
        else if (code < 0x80)
            bytes += 1;
        else if (code < 0x800 || unit.isSurrogate()) // a pair takes four
            bytes += 2;
        else
            bytes += 3;
    }
    return bytes;
}

VisiblePrefix visiblePrefix(const QStringView text, const qsizetype limit, const VisibleLimit unit,
                            const VisibleLines lines) {
    VisiblePrefix result;
    result.text.reserve(std::min(text.size(), limit));
    qsizetype used = 0;
    for (qsizetype index = 0; index < text.size();) {
        const QChar first = text.at(index);
        const bool pair = first.isHighSurrogate() && index + 1 < text.size() &&
                          text.at(index + 1).isLowSurrogate();
        const char32_t character =
            pair ? QChar::surrogateToUcs4(first, text.at(index + 1)) : char32_t(first.unicode());
        const bool readsAsCode = character == U'\\' && text.sliced(index + 1).startsWith(u"u{");
        const qsizetype length = pair ? 2 : 1;
        const QString written =
            readsAsCode || needsCode(character, lines)
                ? QStringLiteral("\\u{%1}").arg(QString::number(uint(character), 16).toUpper())
                : text.sliced(index, length).toString();
        const qsizetype size =
            unit == VisibleLimit::JsonBytes ? visibleJsonBytes(written) : written.size();
        if (used + size > limit) {
            result.omitted = text.size() - index;
            break;
        }
        used += size;
        result.text += written;
        index += length;
    }
    return result;
}

QString visibleText(const QStringView text, const VisibleLines lines) {
    return visiblePrefix(text, std::numeric_limits<qsizetype>::max(), VisibleLimit::Characters,
                         lines)
        .text;
}

QString textExtentNote(const QStringView text) {
    constexpr qsizetype shortText = 300;
    constexpr qsizetype manyBlankLines = 3;
    constexpr qsizetype manySpaces = 32;
    qsizetype lines = 1;
    qsizetype blankLines = 0;
    qsizetype longestBlankLines = 0;
    qsizetype spaces = 0;
    qsizetype longestSpaces = 0;
    bool blank = true;
    for (const QChar character : text) {
        if (character == u'\n') {
            ++lines;
            blankLines = blank ? blankLines + 1 : 0;
            longestBlankLines = std::max(longestBlankLines, blankLines);
            blank = true;
            spaces = 0;
        } else if (character == u' ' || character == u'\t') {
            longestSpaces = std::max(longestSpaces, ++spaces);
        } else {
            blank = false;
            spaces = 0;
        }
    }
    QStringList gaps;
    if (longestBlankLines >= manyBlankLines)
        gaps.append(QStringLiteral("%1 blank lines in a row").arg(longestBlankLines));
    if (longestSpaces >= manySpaces)
        gaps.append(QStringLiteral("%1 spaces in a row").arg(longestSpaces));
    if (lines == 1 && text.size() <= shortText && gaps.isEmpty())
        return {};
    QString note = lines == 1
                       ? QStringLiteral("%1 characters.").arg(text.size())
                       : QStringLiteral("%1 lines, %2 characters.").arg(lines).arg(text.size());
    if (!gaps.isEmpty())
        note += QStringLiteral(" It has %1, so check what comes after them.")
                    .arg(gaps.join(QStringLiteral(" and ")));
    return note;
}

} // namespace faifocode
