#pragma once

#include <QFlags>
#include <QString>

#include <optional>

namespace faifocode {

// What a tab's title may show besides the user's own text, in this order.
enum class TerminalTitlePart {
    ProgramTitle = 1,  // What the running program set, or the folder when it set nothing.
    WorkingFolder = 2, // The folder's name.
    ActiveProcess = 4, // The program of the running command.
    Arguments = 8,     // The rest of that command.
    Dimensions = 16,   // Columns × rows.
};
Q_DECLARE_FLAGS(TerminalTitleParts, TerminalTitlePart)
Q_DECLARE_OPERATORS_FOR_FLAGS(TerminalTitleParts)

// How the user named a tab (#610). It is all a saved window layout has to keep.
struct TerminalTitleSettings final {
    // Stands in for the title a program sets, whatever that program does later. Empty: none.
    QString customTitle;
    TerminalTitleParts parts{TerminalTitlePart::ProgramTitle};

    // Whether the user named the tab or changed its parts, so that no other label replaces them.
    [[nodiscard]] bool isChosen() const;

    bool operator==(const TerminalTitleSettings&) const = default;
};

// What a title is made from. The program's title and the command are untrusted text.
struct TerminalTitleSource final {
    QString programTitle;
    QString folderName;
    // The command line the shell reported as running (#602). Empty when none runs, or when the
    // shell does not report commands: the parts that need it are then left out.
    QString runningCommand;
    int columns{0};
    int rows{0};
    std::optional<int> exitCode; // Set once the shell has ended.
    bool ended{false};           // It ended and nobody can say how, on another machine.
};

// Text that is safe to draw: spaces in place of control characters and line breaks, and none of the
// characters that hide text or change its direction. Every space stays, for a path.
[[nodiscard]] QString terminalDrawableText(const QString& text);
// The same in one short line: single spaces, and at most `limit` characters.
[[nodiscard]] QString terminalTitleText(const QString& text, int limit = 120);
[[nodiscard]] QString terminalTitle(const TerminalTitleSettings& settings,
                                    const TerminalTitleSource& source);

} // namespace faifocode
