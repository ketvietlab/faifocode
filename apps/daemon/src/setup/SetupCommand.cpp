#include "setup/SetupCommand.h"

#include <QRegularExpression>
#include <QStringList>

#include <utility>

namespace faifocode::daemon::setup {
namespace {
constexpr qsizetype maximumWord = 4096; // as long as a path can be

bool separates(const QChar c) { return c.isSpace() || QStringView(u";|&()<>`").contains(c); }

// Words that a program follows.
bool leadsToAProgram(const QString& word) {
    static const QStringList words{"if",    "then", "else",    "elif",  "do",   "while",
                                   "until", "!",    "{",       "}",     "env",  "exec",
                                   "sudo",  "time", "command", "nohup", "nice", "xargs"};
    return words.contains(word);
}

// Programs whose first argument is a script to run.
bool interprets(const QString& program) {
    static const QStringList programs{"sh",   "bash", "dash", "zsh",  "ksh",  ".",   "source",
                                      "node", "deno", "bun",  "ruby", "perl", "php", "osascript"};
    return programs.contains(program) || program.startsWith(QStringLiteral("python"));
}

bool isName(const QStringView text) {
    static const QRegularExpression name(QStringLiteral("\\A[A-Za-z_][A-Za-z0-9_]*\\z"));
    return name.matchView(text).hasMatch();
}

class Reader final {
  public:
    void read(const QString& text, const bool startsCommand) {
        const State outer = std::exchange(state_, State{});
        state_.program = startsCommand;
        bool open = false; // a quote that never closed
        for (qsizetype i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (c == u'\'') {
                state_.started = true;
                for (++i; i < text.size() && text.at(i) != u'\''; ++i)
                    protect(text.at(i));
                open = open || i >= text.size();
            } else if (c == u'"') {
                state_.started = true;
                for (++i; i < text.size() && text.at(i) != u'"'; ++i) {
                    if (text.at(i) == u'\\' && i + 1 < text.size() &&
                        QStringView(u"\"\\$`\n").contains(text.at(i + 1))) {
                        if (text.at(++i) != u'\n')
                            protect(text.at(i));
                    } else {
                        state_.expanded = state_.expanded || text.at(i) == u'$';
                        protect(text.at(i));
                    }
                }
                open = open || i >= text.size();
            } else if (c == u'\\') {
                if (++i < text.size() && text.at(i) != u'\n') {
                    state_.started = true;
                    protect(text.at(i));
                }
            } else if (c == u'#' && !state_.started) {
                while (i + 1 < text.size() && text.at(i + 1) != u'\n')
                    ++i;
            } else if (c == u'>' || (c == u'&' && i + 1 < text.size() && text.at(i + 1) == u'>')) {
                if (isNumber(state_.word)) { // 2>file
                    state_.word.clear();
                    state_.started = false;
                }
                end();
                while (i + 1 < text.size() && QStringView(u">|&").contains(text.at(i + 1)))
                    ++i;
                state_.written = true;
            } else if (separates(c)) {
                end();
                if (c == u'\n' || QStringView(u";|&()`").contains(c)) {
                    goHome();
                    state_ = State{};
                    state_.program = true;
                }
            } else {
                state_.expanded = state_.expanded || c == u'$' || c == u'*' || c == u'?';
                state_.started = true;
                state_.word += c;
            }
        }
        end();
        goHome();
        // A here-document's text can hold a lone quote: read what follows line by line as well.
        if (text.contains(u'\n') && (open || text.contains(QStringLiteral("<<"))))
            for (const QString& line : text.split(u'\n'))
                read(line, true);
        state_ = outer;
    }
    QList<CommandWord> words;

  private:
    struct State {
        QString word;
        bool started{false};  // a word, maybe an empty one, is being read
        bool split{false};    // a quoted character of it would have ended it
        bool expanded{false}; // holds a variable or a pattern
        // What the next word is.
        bool program{false};
        bool script{false};
        bool code{false};
        bool written{false};
        bool directory{false};
        QString running;
    };

    static bool isNumber(const QString& text) {
        bool number = false;
        text.toUInt(&number);
        return number;
    }
    void protect(const QChar c) {
        state_.split = state_.split || separates(c) || QStringView(u"'\"\\").contains(c);
        state_.word += c;
    }

    void end() {
        if (!state_.started)
            return;
        const QString text = std::exchange(state_.word, {});
        const bool split = std::exchange(state_.split, false);
        const bool expanded = std::exchange(state_.expanded, false);
        state_.started = false;
        const bool code = std::exchange(state_.code, false);
        const qsizetype equals = text.indexOf(u'=');
        const QString name = equals > 0 ? text.left(equals) : QString();

        if (std::exchange(state_.written, false)) {
            add({text, false, false, true, false}, expanded);
        } else if (!name.isEmpty() && (text.startsWith(u'-') || (state_.program && isName(name)))) {
            // NAME=value before a program, or --option=value.
            CommandWord value{text.mid(equals + 1)};
            value.directory = movesTo(name);
            add(std::move(value), expanded);
        } else if (text.startsWith(u'-') && text.size() > 1) {
            option(text);
        } else if (std::exchange(state_.directory, false)) {
            add({text, false, false, false, true}, expanded);
        } else if (state_.program) {
            if (!leadsToAProgram(text)) {
                state_.program = false;
                state_.running = text.section(u'/', -1);
                state_.script = interprets(state_.running);
                state_.code = state_.running == u"eval";
                state_.directory = state_.running == u"cd" || state_.running == u"pushd";
            }
            add({text, true}, expanded);
        } else {
            add({text, code && !split, std::exchange(state_.script, false)}, expanded);
            if (!name.isEmpty())
                add({text.mid(equals + 1)}, expanded);
        }
        // What was quoted may be a command itself. It is shorter than the text it came from.
        if (split)
            read(text, code);
    }

    [[nodiscard]] bool movesTo(const QString& option) const {
        static const QStringList packages{"npm", "pnpm", "yarn", "bun"};
        return option == u"-C" || option == u"--directory" || option == u"--cwd" ||
               ((option == u"--prefix" || option == u"--dir") && packages.contains(state_.running));
    }
    void option(const QString& text) {
        state_.directory = movesTo(text);
        if (text.startsWith(QStringLiteral("-C")) && text.size() > 2)
            add({text.mid(2), false, false, false, true}, false);
        // sh -c, sh -ec, node -e, python -c: code follows, not a script's name.
        const bool shell = state_.running.endsWith(QStringLiteral("sh"));
        if (state_.script && (shell ? !text.startsWith(QStringLiteral("--")) && text.endsWith(u'c')
                                    : text == u"-c" || text == u"-e" || text == u"-p")) {
            state_.script = false;
            state_.code = shell;
        }
    }
    // cd without a folder.
    void goHome() {
        if (state_.directory && state_.running == u"cd")
            add({QStringLiteral("~"), false, false, false, true}, false);
    }
    void add(CommandWord word, const bool expanded) {
        while (word.text.endsWith(u':') || word.text.endsWith(u','))
            word.text.chop(1);
        if (expanded || word.text.isEmpty() || word.text.size() > maximumWord ||
            word.text.contains(QStringLiteral("://")) ||
            (!word.directory && (word.text == u"." || word.text == u"..")))
            return;
        if (!words.contains(word))
            words.append(std::move(word));
    }

    State state_;
};
} // namespace

QList<CommandWord> commandWords(const QString& command) {
    static const QRegularExpression here(
        QStringLiteral("\\$PWD\\b|\\$\\{PWD\\}|\\$\\(pwd\\)|`pwd`"));
    static const QRegularExpression home(QStringLiteral("\\$HOME\\b|\\$\\{HOME\\}"));
    Reader reader;
    reader.read(
        QString(command).replace(here, QStringLiteral(".")).replace(home, QStringLiteral("~")),
        true);
    return reader.words;
}

} // namespace faifocode::daemon::setup
