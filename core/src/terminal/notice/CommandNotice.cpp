#include "terminal/notice/CommandNotice.h"

#include "terminal/TerminalTitle.h"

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

// The command as a title shows it, ending in an ellipsis when it is cut.
QString shortCommand(const QString& command) {
    constexpr int limit = CommandNotice::maximumCommandLength;
    // Two more, because a cut inside a surrogate pair gives back one less.
    const QString text = terminalTitleText(command, limit + 2);
    return text.size() <= limit ? text : terminalTitleText(text, limit - 1) + QChar(0x2026);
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
        notice.command = shortCommand(command.command);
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
