#pragma once

#include <QByteArray>
#include <QByteArrayList>
#include <QString>

#include <utility>
#include <vector>

namespace faifocode {

// How to start a login shell. ShellIntegration adds a script to it that makes the shell mark its
// prompts, commands and directory (OSC 133 and OSC 7), without changing the user's files.
struct ShellStart final {
    QByteArrayList arguments; // With argument zero first
    std::vector<std::pair<QByteArray, QByteArray>> environment;
};

// The setting terminal/shellIntegration, on by default.
[[nodiscard]] bool shellIntegrationEnabled();

// The start of `shellPath`. Without `integrated`, for a shell without a script, and when the
// scripts cannot be written, it is the plain interactive login shell.
[[nodiscard]] ShellStart shellStartFor(const QString& shellPath, bool integrated);

} // namespace faifocode
