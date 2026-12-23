#include "terminal/notice/CommandNotice.h"

#include <QList>
#include <QSettings>

#include <algorithm>
#include <array>
#include <utility>

namespace faifocode {
namespace {

constexpr auto modeKey = "terminal/commandNotice";
constexpr auto secondsKey = "terminal/commandNoticeSeconds";

constexpr std::array<std::pair<CommandNoticeSettings::Mode, const char*>, 3> modeNames{{
    {CommandNoticeSettings::Mode::Off, "off"},
    {CommandNoticeSettings::Mode::Badge, "badge"},
    {CommandNoticeSettings::Mode::Notify, "notify"},
}};

// Line breaks become spaces; controls and the characters that hide text or turn it around go.
QString oneLine(const QString& text) {
    QList<char32_t> plain;
    for (const uint character : text.toUcs4()) {
        const QChar::Category category = QChar::category(character);
        if (QChar::isSpace(character)) {
            if (!plain.isEmpty() && plain.constLast() != U' ')
                plain.append(U' ');
        } else if (category != QChar::Other_Control && category != QChar::Other_Format) {
            plain.append(character);
        }
        if (plain.size() > CommandNotice::maximumCommandLength) {
            plain.resize(CommandNotice::maximumCommandLength - 1);
            plain.append(U'\u2026');
            break;
        }
    }
    return QString::fromUcs4(plain.constData(), plain.size()).trimmed();
}

QString duration(const qint64 milliseconds) {
    const qint64 seconds = milliseconds / 1000;
    if (seconds < 60)
        return CommandNoticeStore::tr("%1 s").arg(seconds);
    if (seconds < 3600)
        return CommandNoticeStore::tr("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
    return CommandNoticeStore::tr("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60);
}

} // namespace

CommandNoticeSettings CommandNoticeSettings::normalized() const {
    CommandNoticeSettings valid = *this;
    valid.seconds = std::clamp(seconds, minimumSeconds, maximumSeconds);
    return valid;
}

CommandNoticeSettings CommandNoticeSettings::load(const QSettings& settings) {
    CommandNoticeSettings loaded;
    const QString mode = settings.value(QLatin1StringView(modeKey)).toString();
    for (const auto& [value, name] : modeNames)
        if (mode == QLatin1StringView(name))
            loaded.mode = value;
    bool valid = false;
    const int seconds = settings.value(QLatin1StringView(secondsKey)).toInt(&valid);
    if (valid)
        loaded.seconds = seconds;
    return loaded.normalized();
}

void CommandNoticeSettings::save(QSettings& settings) const {
    const CommandNoticeSettings valid = normalized();
    for (const auto& [value, name] : modeNames)
        if (value == valid.mode)
            settings.setValue(QLatin1StringView(modeKey), QLatin1StringView(name));
    settings.setValue(QLatin1StringView(secondsKey), valid.seconds);
}

CommandNoticeStore::CommandNoticeStore() : settings_(CommandNoticeSettings::load(QSettings())) {}

CommandNoticeStore& CommandNoticeStore::shared() {
    static CommandNoticeStore store;
    return store;
}

void CommandNoticeStore::setSettings(const CommandNoticeSettings& settings) {
    QSettings saved;
    settings.save(saved);
    reload();
}

void CommandNoticeStore::reload() {
    const CommandNoticeSettings before =
        std::exchange(settings_, CommandNoticeSettings::load(QSettings()));
    if (settings_ != before)
        emit changed();
}

qint64 commandMilliseconds(const TerminalCommand& command) {
    if (!command.startedAt.isValid() || !command.finishedAt.isValid())
        return 0;
    return std::max<qint64>(0, command.startedAt.msecsTo(command.finishedAt));
}

CommandNotice commandNotice(const TerminalCommand& command) {
    const QString time = duration(commandMilliseconds(command));
    CommandNotice notice;
    // Text that is not exact was read from the screen, where it can be output, or belongs to a
    // command the user kept out of the shell's history.
    if (command.commandIsExact)
        notice.command = oneLine(command.command);
    if (!command.exitCode) {
        notice.title = CommandNoticeStore::tr("Command finished");
        notice.result = CommandNoticeStore::tr("Ran for %1").arg(time);
        return notice;
    }
    notice.title = *command.exitCode == 0 ? CommandNoticeStore::tr("Command succeeded")
                                          : CommandNoticeStore::tr("Command failed");
    notice.result =
        CommandNoticeStore::tr("Exit code %1 after %2").arg(*command.exitCode).arg(time);
    return notice;
}

} // namespace faifocode
