#pragma once

#include "terminal/TerminalCommandLog.h"

#include <QString>

#include <functional>

namespace faifocode {

// A command and what it printed, read when it was asked for. All of it is program output, which may
// be forged: show it as plain text, and send it anywhere only when the user chose to.
struct TerminalCommandBlock final {
    TerminalCommand command;
    // The rows of output without the last line break. See TerminalCommand::outputIsComplete.
    QString output;
};

// Something the host of a terminal can do with a command, as an item of the command's menu. `run`
// is called only after the user chose the item.
struct TerminalCommandAction final {
    QString text;
    std::function<void(const TerminalCommandBlock&)> run;
};

namespace terminal_command {

// "Running", "Succeeded", "Failed with exit code 2" or "Finished".
[[nodiscard]] QString status(const TerminalCommand& command);
[[nodiscard]] QString duration(qint64 milliseconds);
// The text on one line for display: no control or invisible formatting characters, and an ellipsis
// after `maximumLength`.
[[nodiscard]] QString displayText(const QString& text, qsizetype maximumLength);

} // namespace terminal_command
} // namespace faifocode
