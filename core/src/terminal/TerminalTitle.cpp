#include "terminal/TerminalTitle.h"

#include <QRegularExpression>
#include <QStringList>

namespace faifocode {
namespace {

struct Command final {
    QString program;
    QString arguments;
};

// Variables set for one command (TOKEN=… deploy) are left out: they are not its name, and they
// often hold secrets.
Command splitCommand(const QString& line) {
    static const QRegularExpression assignment(QStringLiteral(
        R"(^[A-Za-z_][A-Za-z0-9_]*=(?:'[^']*'|"(?:[^"\\]|\\.)*"|\\.|[^\s'"\\])*(?:\s+|$))"));
    QString rest = line.trimmed();
    for (auto match = assignment.match(rest); match.hasMatch(); match = assignment.match(rest))
        rest.remove(0, match.capturedLength());
    const qsizetype space = rest.indexOf(QLatin1Char(' '));
    const QString program = space < 0 ? rest : rest.left(space);
    return {program.mid(program.lastIndexOf(QLatin1Char('/')) + 1),
            space < 0 ? QString() : rest.mid(space + 1).trimmed()};
}

} // namespace

bool TerminalTitleSettings::isChosen() const {
    return parts != TerminalTitleSettings().parts || !terminalTitleText(customTitle).isEmpty();
}

QString terminalDrawableText(const QString& text) {
    QString drawable;
    drawable.reserve(text.size());
    for (const char32_t character : text.toUcs4()) {
        const QChar::Category category = QChar::category(character);
        if (QChar::isSpace(character) || category == QChar::Other_Control)
            drawable.append(QLatin1Char(' '));
        else if (category != QChar::Other_Format)
            drawable.append(QChar::fromUcs4(character));
    }
    return drawable;
}

QString terminalTitleText(const QString& text, const int limit) {
    // Anything past this cannot survive the limit in practice, and a program can send a lot.
    QString line = terminalDrawableText(text.left(limit * 8)).simplified().left(limit);
    if (!line.isEmpty() && line.back().isHighSurrogate())
        line.chop(1);
    return line;
}

QString terminalTitle(const TerminalTitleSettings& settings, const TerminalTitleSource& source) {
    QStringList shown;
    const auto add = [&shown](const QString& text) {
        if (!text.isEmpty() && !shown.contains(text))
            shown.append(text);
    };
    const QString folder = terminalTitleText(source.folderName);
    const auto has = [&settings](const TerminalTitlePart part) {
        return settings.parts.testFlag(part);
    };

    add(terminalTitleText(settings.customTitle));
    if (source.exitCode.has_value()) {
        add(QStringLiteral("Exited (%1)").arg(*source.exitCode));
    } else if (source.ended) {
        add(QStringLiteral("Ended"));
    } else {
        if (shown.isEmpty() && has(TerminalTitlePart::ProgramTitle)) {
            const QString program = terminalTitleText(source.programTitle);
            add(program.isEmpty() ? folder : program);
        }
        if (has(TerminalTitlePart::WorkingFolder))
            add(folder);
        const Command command = splitCommand(terminalTitleText(source.runningCommand, 400));
        QStringList running;
        if (has(TerminalTitlePart::ActiveProcess) && !command.program.isEmpty())
            running.append(command.program);
        if (has(TerminalTitlePart::Arguments) && !command.arguments.isEmpty())
            running.append(command.arguments);
        add(terminalTitleText(running.join(QLatin1Char(' ')), 80));
        if (has(TerminalTitlePart::Dimensions) && source.columns > 0 && source.rows > 0)
            add(QStringLiteral("%1 × %2").arg(source.columns).arg(source.rows));
    }
    return shown.isEmpty() ? folder : shown.join(QStringLiteral(" — "));
}

} // namespace faifocode
