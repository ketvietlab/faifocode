#pragma once

#include "terminal/TerminalCommandLog.h"

#include <QObject>
#include <QString>

class QSettings;

namespace faifocode {

// What the user wants to know about a pane they are not looking at.
struct CommandNoticeSettings final {
    enum class Mode { Off, Badge, Notify };
    static constexpr int minimumSeconds = 1;
    static constexpr int maximumSeconds = 3600;

    Mode mode{Mode::Notify};
    // A command that ran for less says nothing. The bell has no threshold.
    int seconds{10};

    [[nodiscard]] CommandNoticeSettings normalized() const;
    [[nodiscard]] static CommandNoticeSettings load(const QSettings& settings);
    void save(QSettings& settings) const;

    bool operator==(const CommandNoticeSettings&) const = default;
};

// The application's settings, read once and kept: marks and bells are program output and may come
// thousands of times a second.
class CommandNoticeStore final : public QObject {
    Q_OBJECT

  public:
    [[nodiscard]] static CommandNoticeStore& shared();

    [[nodiscard]] const CommandNoticeSettings& settings() const noexcept { return settings_; }
    void setSettings(const CommandNoticeSettings& settings);
    // Reads the saved values again.
    void reload();

  signals:
    void changed();

  private:
    CommandNoticeStore();

    CommandNoticeSettings settings_;
};

// The words of a system notification. `command` came from the terminal, where any program can
// write it: it is plain text for a reader, on one line and bounded.
struct CommandNotice final {
    static constexpr int maximumCommandLength = 120;

    QString title;   // "Command failed"
    QString command; // Empty when the shell did not name it.
    QString result;  // "Exit code 2 after 1 min 12 s"
};

// How long it ran; 0 when that is not known, such as for a command that ended unseen.
[[nodiscard]] qint64 commandMilliseconds(const TerminalCommand& command);
[[nodiscard]] CommandNotice commandNotice(const TerminalCommand& command);

} // namespace faifocode
