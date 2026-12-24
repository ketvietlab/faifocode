#pragma once

#include "terminal/TerminalLaunch.h"

#include <QByteArray>
#include <QByteArrayList>
#include <QString>

#include <utility>
#include <vector>

namespace faifocode {

// How to start a login shell. ShellIntegration adds a script that makes the shell mark its prompts,
// commands and directory (OSC 133 and OSC 7), without changing the user's files.
struct ShellStart final {
    QByteArrayList arguments;                                   // With argument zero first
    std::vector<std::pair<QByteArray, QByteArray>> environment; // Set in this order
    bool integrated{false};                                     // Whether a script is loaded
};

// The setting terminal/shellIntegration, on by default.
[[nodiscard]] bool shellIntegrationEnabled();

// The start of the login shell `shellPath` with what `launch` asks for. The script goes to the
// shell the user will type in: the login shell, or the zsh, bash or fish that the launch's command
// names with no more than -l and -i. Any other command runs unchanged. So does everything without
// `integrated`, for a shell without a script, and when the scripts cannot be written.
// `zdotdir` is the ZDOTDIR the shell would have had, which its own startup files get back.
[[nodiscard]] ShellStart shellStartFor(const QString& shellPath, const TerminalLaunch& launch,
                                       bool integrated, const QByteArray& zdotdir = {});

} // namespace faifocode
