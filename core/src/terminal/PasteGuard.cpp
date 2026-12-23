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
    QString result = withUnixLineBreaks(text.left(previewCharacters));
    for (QChar& character : result) {
        if (!isControlCharacter(character))
            continue;
        const char16_t code = character.unicode();
        // The Unicode control pictures: U+2400 for NUL to U+241F, and U+2421 for DEL. C1 has none.
        character = code < 0x20    ? QChar(0x2400 + code)
                    : code == 0x7f ? QChar(0x2421)
                                   : QChar(0xfffd);
    }
    if (text.size() > previewCharacters)
        result.append(QChar(0x2026));
    else if (result.endsWith(QLatin1Char('\n')))
        result.chop(1); // It closes the last line; showing it would look like one line more.
    return result;
}

} // namespace paste_guard
} // namespace faifocode
