#pragma once

#include <QList>
#include <QString>

// The words of a shell command that can name a file, read the way a shell reads them. Nothing is
// run or expanded: a path built from a variable or a pattern is not followed.
namespace faifocode::daemon::setup {

struct CommandWord final {
    // What stands between the words, for following the folder each one is used in.
    enum class Mark {
        Word,
        Open,       // a shell of its own starts: ( $( ` and the text of sh -c
        Close,      // and ends: the folder is again what it was before
        And,        // &&
        Or,         // ||
        Pipe,       // |
        Background, // &
        End,        // ; or a new line
        Unordered,  // a loop, a condition, a function, cd - and the like: any order is possible
    };
    QString text;          // unquoted; "$PWD" reads as "." and "$HOME" as "~"
    bool command{false};   // the program a command starts
    bool script{false};    // what an interpreter is given to run: sh x, python x, . x
    bool written{false};   // only written, by a redirection
    bool directory{false}; // where later relative paths start: cd x, make -C x
    bool moves{false};     // a directory the shell itself changes to: cd x, not make -C x
    bool manifest{false};  // the package.json of a folder node runs: its "main" runs as well
    // A folder, a written path, a program or a script built from a variable, a pattern or another
    // command's output: where it leads is only known once it runs.
    bool unknown{false};
    Mark mark{Mark::Word};
    bool operator==(const CommandWord&) const = default;
};

// In order. Text inside quotes is also read as a command of its own, for sh -c and the like.
[[nodiscard]] QList<CommandWord> commandWords(const QString& command);

} // namespace faifocode::daemon::setup
