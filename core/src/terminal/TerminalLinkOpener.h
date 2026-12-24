#pragma once

#include "terminal/TerminalLinkFinder.h"

#include <QString>

namespace faifocode {

// The target as the card shows it and Copy Link copies it. An address is fully encoded, so a
// look-alike letter in a host name shows as xn--.
[[nodiscard]] QString readableTarget(const TerminalLink& link);
[[nodiscard]] QString refusalText(TerminalLinkRefusal refusal);

// How a file from terminal output opens outside the editor. The default application of a program,
// a script or a launcher would run it.
enum class TerminalFileOpening {
    DefaultApplication,
    TextEditor, // The default text editor, for a script; macOS only.
    Refused,
};
[[nodiscard]] TerminalFileOpening openingForTerminalFile(const QString& path);

// Both hand over a target that TerminalLinkPolicy allowed, and return what to tell the user, which
// is empty when it opened.
[[nodiscard]] QString openTerminalAddress(const QUrl& url);
[[nodiscard]] QString openTerminalFile(const QString& path);

} // namespace faifocode
