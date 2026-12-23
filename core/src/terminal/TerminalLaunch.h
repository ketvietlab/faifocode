#pragma once

#include <QString>
#include <QStringList>

namespace faifocode {

// What a terminal starts besides the user's login shell; the defaults start that shell as it is.
struct TerminalLaunch final {
    // Run by the login shell, so the user's PATH and aliases apply. Empty starts the shell.
    QString command;
    // NAME=value entries added to the shell's environment, over the terminal's own.
    QStringList environment;

    bool operator==(const TerminalLaunch&) const = default;
};

} // namespace faifocode
