#pragma once

#include <QList>
#include <QString>

// The words of a shell command that can name a file, read the way a shell reads them. Nothing is
// run or expanded: a path built from a variable or a pattern is not followed.
namespace faifocode::daemon::setup {

struct CommandWord final {
    QString text;          // unquoted; "$PWD" reads as "." and "$HOME" as "~"
    bool command{false};   // the program a command starts
    bool script{false};    // what an interpreter is given to run: sh x, python x, . x
    bool written{false};   // only written, by a redirection
    bool directory{false}; // where later relative paths start: cd x, make -C x
    bool operator==(const CommandWord&) const = default;
};

// In order. Text inside quotes is also read as a command of its own, for sh -c and the like.
[[nodiscard]] QList<CommandWord> commandWords(const QString& command);

} // namespace faifocode::daemon::setup
