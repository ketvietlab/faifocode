#include "terminal/PasteGuard.h"

#include <QSettings>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>

namespace faifocode {
namespace {

constexpr auto askKey = "terminal/askBeforeRiskyPaste";
constexpr auto lineLimitKey = "terminal/pasteLineLimit";

// A preview longer than this is slow to lay out and nobody reads it.
constexpr qsizetype previewCharacters = 20000;

bool isLineBreak(const QChar character) {
    return character == QLatin1Char('\n') || character == QLatin1Char('\r');
}

bool isControlCharacter(const QChar character) {
    // Other_Control is C0, DEL and C1.
    return character.category() == QChar::Other_Control && !isLineBreak(character) &&
           character != QLatin1Char('\t');
}

char32_t codepointAt(const QString& text, const qsizetype index) {
    const QChar first = text.at(index);
    if (first.isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate())
        return QChar::surrogateToUcs4(first, text.at(index + 1));
    return first.unicode();
}

// The code point that ends just before `index`, and where it starts. 0 at the start of the text.
char32_t codepointBefore(const QString& text, qsizetype& index) {
    if (index <= 0)
        return 0;
    --index;
    if (index > 0 && text.at(index).isLowSurrogate() && text.at(index - 1).isHighSurrogate())
        --index;
    return codepointAt(text, index);
}

bool isMark(const char32_t character) {
    const QChar::Category category = QChar::category(character);
    return category == QChar::Mark_NonSpacing || category == QChar::Mark_SpacingCombining;
}

// Scripts whose spelling uses the zero width joiner or non-joiner.
bool isWrittenWithJoiners(const char32_t character) {
    switch (QChar::script(character)) {
    case QChar::Script_Arabic:
    case QChar::Script_Syriac:
    case QChar::Script_Nko:
    case QChar::Script_Adlam:
    case QChar::Script_Mandaic:
    case QChar::Script_HanifiRohingya:
    case QChar::Script_Mongolian:
    case QChar::Script_Devanagari:
    case QChar::Script_Bengali:
    case QChar::Script_Gurmukhi:
    case QChar::Script_Gujarati:
    case QChar::Script_Oriya:
    case QChar::Script_Tamil:
    case QChar::Script_Telugu:
    case QChar::Script_Kannada:
    case QChar::Script_Malayalam:
    case QChar::Script_Sinhala:
    case QChar::Script_Myanmar:
    case QChar::Script_Khmer:
    case QChar::Script_Tibetan:
    case QChar::Script_Balinese:
    case QChar::Script_Javanese:
    case QChar::Script_Sundanese:
        return true;
    default:
        return false;
    }
}

bool isPicture(const char32_t character) {
    const QChar::Category category = QChar::category(character);
    return character >= 0x2000 &&
           (category == QChar::Symbol_Other || category == QChar::Symbol_Modifier);
}

bool isExpectedJoiner(const QString& text, const qsizetype index, const char32_t joiner) {
    qsizetype at = index;
    char32_t before = codepointBefore(text, at);
    // Vowel signs belong to no script of their own; the letter under them says which it is.
    for (int marks = 0; marks < 8 && isMark(before); ++marks) {
        if (isWrittenWithJoiners(before))
            return true;
        if (before == 0xfe0f)
            break;
        before = codepointBefore(text, at);
    }
    if (QChar::isLetter(before))
        return isWrittenWithJoiners(before);
    // An emoji made of several: a person, a joiner and a laptop.
    if (joiner != 0x200d || index + 1 >= text.size())
        return false;
    if (before == 0xfe0f)
        before = codepointBefore(text, at);
    return isPicture(before) && isPicture(codepointAt(text, index + 1));
}

bool isTag(const char32_t character) {
    return (character >= 0xe0030 && character <= 0xe0039) ||
           (character >= 0xe0061 && character <= 0xe007a);
}

// The flags of regions such as Scotland: a black flag, up to six tags and the cancel tag. Tags
// anywhere else can carry a whole unseen text.
bool isInFlag(const QString& text, const qsizetype index) {
    constexpr int longest = 6;
    qsizetype start = index;
    char32_t before = codepointBefore(text, start);
    int tags = 0;
    for (; tags < longest && isTag(before); ++tags)
        before = codepointBefore(text, start);
    if (before != 0x1f3f4)
        return false;
    for (qsizetype end = index; tags <= longest && end < text.size(); end += 2, ++tags) {
        const char32_t character = codepointAt(text, end);
        if (character == 0xe007f)
            return tags > 0;
        if (!isTag(character))
            return false;
    }
    return false;
}

// Format characters and the line separators that the program may treat unlike they look.
bool isHidden(const QString& text, const qsizetype index) {
    const char32_t character = codepointAt(text, index);
    const QChar::Category category = QChar::category(character);
    if (category == QChar::Separator_Line || category == QChar::Separator_Paragraph)
        return true;
    if (category != QChar::Other_Format)
        return false;
    // Signs that stand before a number and are drawn.
    if ((character >= 0x0600 && character <= 0x0605) || character == 0x06dd ||
        character == 0x070f || character == 0x0890 || character == 0x0891 || character == 0x08e2 ||
        character == 0x110bd || character == 0x110cd)
        return false;
    if (character == 0x200c || character == 0x200d)
        return !isExpectedJoiner(text, index, character);
    if (isTag(character) || character == 0xe007f)
        return !isInFlag(text, index);
    return true;
}

qsizetype codepointLength(const QString& text, const qsizetype index) {
    return codepointAt(text, index) > 0xffff ? 2 : 1;
}

// Where the preview ends, never inside a surrogate pair.
qsizetype previewEnd(const QString& text) {
    if (text.size() <= previewCharacters)
        return text.size();
    return text.at(previewCharacters - 1).isHighSurrogate() ? previewCharacters - 1
                                                            : previewCharacters;
}

QString withUnixLineBreaks(QString text) {
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text;
}

int lineCount(const QString& text) {
    if (text.isEmpty())
        return 0;
    // A break at the very end closes the last line instead of starting another.
    int lines = isLineBreak(text.back()) ? 0 : 1;
    for (qsizetype index = 0; index < text.size(); ++index) {
        const bool pair = text.at(index) == QLatin1Char('\r') && index + 1 < text.size() &&
                          text.at(index + 1) == QLatin1Char('\n');
        if (isLineBreak(text.at(index)) && !pair)
            ++lines;
    }
    return lines;
}

} // namespace

PasteGuardSettings PasteGuardSettings::normalized() const {
    PasteGuardSettings value = *this;
    value.lineLimit = qBound(minimumLineLimit, value.lineLimit, maximumLineLimit);
    return value;
}

PasteGuardSettings PasteGuardSettings::load() {
    const QSettings settings;
    return load(settings);
}

PasteGuardSettings PasteGuardSettings::load(const QSettings& settings) {
    PasteGuardSettings value;
    value.ask = settings.value(QLatin1StringView(askKey), value.ask).toBool();
    bool valid = false;
    const int limit = settings.value(QLatin1StringView(lineLimitKey)).toInt(&valid);
    if (valid)
        value.lineLimit = limit;
    return value.normalized();
}

void PasteGuardSettings::save() const {
    QSettings settings;
    save(settings);
}

void PasteGuardSettings::save(QSettings& settings) const {
    const PasteGuardSettings value = normalized();
    settings.setValue(QLatin1StringView(askKey), value.ask);
    settings.setValue(QLatin1StringView(lineLimitKey), value.lineLimit);
}

namespace paste_guard {

PasteReview review(const QString& text, const bool bracketedPaste, const int lineLimit) {
    PasteReview result;
    result.lines = lineCount(text);
    result.controlCharacters =
        static_cast<int>(std::count_if(text.cbegin(), text.cend(), isControlCharacter));
    for (qsizetype index = 0; index < text.size(); index += codepointLength(text, index))
        if (isHidden(text, index))
            ++result.hiddenCharacters;
    result.unshownCharacters =
        std::count_if(text.cbegin() + previewEnd(text), text.cend(),
                      [](const QChar unit) { return !unit.isLowSurrogate(); });
    result.runsLines = !bracketedPaste && hasLineBreak(text);
    result.exceededLimit = result.lines > lineLimit ? lineLimit : 0;
    return result;
}

QString withoutControlCharacters(const QString& text) {
    QString result = text;
    result.removeIf(isControlCharacter);
    return result;
}

QString asOneLine(const QString& text) {
    QStringList parts;
    for (const QString& line : withUnixLineBreaks(text).split(QLatin1Char('\n'))) {
        QString part = line.trimmed();
        // `command \` continues on the next line. Without the break the backslash would escape
        // the joining space. A path such as `C:\dir\` has no space before it and stays.
        if (part == QLatin1String("\\"))
            part.clear();
        else if (part.endsWith(QLatin1String(" \\")) || part.endsWith(QLatin1String("\t\\")))
            part = part.chopped(1).trimmed();
        if (!part.isEmpty())
            parts.append(part);
    }
    return parts.join(QLatin1Char(' '));
}

bool hasLineBreak(const QString& text) {
    return std::any_of(text.cbegin(), text.cend(), isLineBreak);
}

QString preview(const QString& text) {
    const qsizetype end = previewEnd(text);
    QString result;
    result.reserve(end);
    for (qsizetype index = 0; index < end; index += codepointLength(text, index)) {
        const QChar unit = text.at(index);
        const char16_t code = unit.unicode();
        if (isHidden(text, index))
            result += QStringLiteral("\\u{%1}").arg(
                QString::number(uint(codepointAt(text, index)), 16).toUpper());
        else if (!isControlCharacter(unit))
            result += QStringView(text).sliced(index, codepointLength(text, index));
        // The Unicode control pictures: U+2400 for NUL to U+241F, and U+2421 for DEL. C1 has none.
        else
            result += code < 0x20    ? QChar(0x2400 + code)
                      : code == 0x7f ? QChar(0x2421)
                                     : QChar(0xfffd);
    }
    result = withUnixLineBreaks(result);
    if (end < text.size())
        result.append(QChar(0x2026));
    else if (result.endsWith(QLatin1Char('\n')))
        result.chop(1); // It closes the last line; showing it would look like one line more.
    return result;
}

} // namespace paste_guard
} // namespace faifocode
