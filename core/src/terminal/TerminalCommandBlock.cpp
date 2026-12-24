#include "terminal/TerminalCommandBlock.h"

namespace faifocode::terminal_command {

QString status(const TerminalCommand& command) {
    if (command.isRunning())
        return QStringLiteral("Running");
    if (!command.exitCode)
        return QStringLiteral("Finished");
    return *command.exitCode == 0
               ? QStringLiteral("Succeeded")
               : QStringLiteral("Failed with exit code %1").arg(*command.exitCode);
}

QString duration(const qint64 milliseconds) {
    const qint64 seconds = milliseconds / 1000;
    if (seconds == 0)
        return QStringLiteral("%1 ms").arg(milliseconds);
    if (seconds < 60)
        return QStringLiteral("%1.%2 s").arg(seconds).arg(milliseconds % 1000 / 100);
    if (seconds < 3600)
        return QStringLiteral("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
    return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60);
}

QString displayText(const QString& text, const qsizetype maximumLength) {
    QString shown;
    for (const char32_t character : text.toUcs4()) {
        const QChar::Category category = QChar::category(character);
        if (character == U'\n' || character == U'\t' || category == QChar::Separator_Line ||
            category == QChar::Separator_Paragraph) {
            shown += QLatin1Char(' ');
        } else if (category != QChar::Other_Control && category != QChar::Other_Format) {
            const QString next = QString::fromUcs4(&character, 1);
            if (shown.size() + next.size() > maximumLength)
                return shown + QChar(0x2026);
            shown += next;
        }
    }
    return shown.trimmed();
}

} // namespace faifocode::terminal_command
