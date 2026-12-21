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
    static const QStringList words{"if",      "then",  "else", "elif",  "do",   "while",  "until",
                                   "!",       "{",     "}",    "env",   "exec", "sudo",   "time",
                                   "command", "nohup", "nice", "xargs", "eval", "builtin"};
    return words.contains(word);
}

// After these the commands need not run once each, in the order they are written.
bool runsOutOfOrder(const QString& word) {
    static const QStringList words{"if",       "for", "while", "until", "case",  "select",
                                   "function", "{",   "eval",  "trap",  "pushd", "popd"};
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
        mark(Mark::Open);
        int depth = 0; // shells opened in this text
        bool backtick = false;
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
                    if (c == u'(' && state_.first && emptyParentheses(text, i))
                        mark(Mark::Unordered); // name() { …
                    if (c == u'(' || (c == u'`' && !backtick)) {
                        mark(Mark::Open);
                        ++depth;
                    } else if (c == u')' || c == u'`') {
                        if (depth > 0) {
                            mark(Mark::Close);
                            --depth;
                        }
                    } else if (c == u'&' || c == u'|') {
                        const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar();
                        if (next == c || (c == u'|' && next == u'&'))
                            ++i;
                        mark(c == u'&' ? (next == c ? Mark::And : Mark::Background)
                                       : (next == c ? Mark::Or : Mark::Pipe));
                    } else if (c != u'\n' || !goesOn()) {
                        mark(Mark::End);
                    }
                    if (c == u'`')
                        backtick = !backtick;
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
        for (; depth > 0; --depth)
            mark(Mark::Close);
        // A here-document's text can hold a lone quote: read what follows line by line as well.
        if (text.contains(u'\n') && (open || text.contains(QStringLiteral("<<")))) {
            mark(Mark::Unordered);
            for (const QString& line : text.split(u'\n'))
                read(line, true);
        }
        state_ = outer;
        mark(Mark::Close);
    }
    QList<CommandWord> words;

  private:
    using Mark = CommandWord::Mark;
    struct State {
        QString word;
        bool started{false};  // a word, maybe an empty one, is being read
        bool split{false};    // a quoted character of it would have ended it
        bool expanded{false}; // holds a variable or a pattern
        // What the next word is.
        bool program{false};
        bool any{false};   // the command has a word
        bool first{false}; // and it is only its program
        bool script{false};
        bool code{false};
        bool written{false};
        bool directory{false};
        bool module{false};
        QString running;
    };

    static bool isNumber(const QString& text) {
        bool number = false;
        text.toUInt(&number);
        return number;
    }
    static bool emptyParentheses(const QString& text, qsizetype open) {
        while (++open < text.size() && text.at(open).isSpace()) {
        }
        return open < text.size() && text.at(open) == u')';
    }
    // Whether a new line only continues what &&, || or | began.
    [[nodiscard]] bool goesOn() const {
        return !state_.any && !words.isEmpty() &&
               (words.constLast().mark == Mark::And || words.constLast().mark == Mark::Or ||
                words.constLast().mark == Mark::Pipe);
    }
    void mark(const Mark mark) {
        CommandWord word;
        word.mark = mark;
        words.append(std::move(word));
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
        const bool starts = state_.program;
        state_.any = true;
        state_.first = false;

        if (std::exchange(state_.written, false)) {
            add({text, false, false, true, false}, expanded);
        } else if (!name.isEmpty() && (text.startsWith(u'-') || (state_.program && isName(name)))) {
            // NAME=value before a program, or --option=value.
            CommandWord value{text.mid(equals + 1)};
            value.directory = movesTo(name) || name == u"CDPATH";
            add(std::move(value), expanded);
        } else if (text.startsWith(u'-') && text.size() > 1) {
            option(text);
        } else if (std::exchange(state_.directory, false)) {
            const bool moves = changesFolder();
            if (moves && text == u"-")
                mark(Mark::Unordered);
            else
                add({text, false, false, false, true, moves}, expanded);
        } else if (std::exchange(state_.module, false)) {
            // python -m a.b runs a/b.py or a/b/__main__.py when the folder has one.
            const QString path = QString(text).replace(u'.', u'/');
            add({path + QStringLiteral(".py")}, expanded);
            add({path + QStringLiteral("/__main__.py")}, expanded);
        } else if (state_.program) {
            if (runsOutOfOrder(text))
                mark(Mark::Unordered);
            if (!leadsToAProgram(text)) {
                state_.program = false;
                state_.first = true;
                state_.running = text.section(u'/', -1);
                state_.script = interprets(state_.running);
                state_.code = state_.running == u"trap";
                state_.directory = changesFolder();
            }
            add({text, true}, expanded);
        } else {
            add({text, code && !split, std::exchange(state_.script, false)}, expanded);
            if (!name.isEmpty())
                add({text.mid(equals + 1)}, expanded);
        }
        // What was quoted may be a command itself. It is shorter than the text it came from.
        if (split)
            read(text, code || starts);
    }

    [[nodiscard]] bool changesFolder() const {
        return state_.running == u"cd" || state_.running == u"pushd";
    }
    [[nodiscard]] bool movesTo(const QString& option) const {
        static const QStringList packages{"npm", "pnpm", "yarn", "bun"};
        return option == u"-C" || option == u"--directory" || option == u"--cwd" ||
               ((option == u"--prefix" || option == u"--dir") && packages.contains(state_.running));
    }
    void option(const QString& text) {
        if (changesFolder()) // cd -P x, cd -- x
            return;
        state_.directory = movesTo(text);
        if (text.startsWith(QStringLiteral("-C")) && text.size() > 2)
            add({text.mid(2), false, false, false, true}, false);
        // sh -c, sh -ec, node -e, python -c: code follows, not a script's name.
        const bool shell = state_.running.endsWith(QStringLiteral("sh"));
        const bool single = !text.startsWith(QStringLiteral("--"));
        if (state_.script && single &&
            (text.endsWith(u'c') || (!shell && (text.endsWith(u'e') || text == u"-p")))) {
            state_.script = false;
            state_.code = shell;
        } else if (state_.script && single && text.endsWith(u'm') &&
                   state_.running.startsWith(QStringLiteral("python"))) {
            state_.script = false;
            state_.module = true;
        }
    }
    // cd without a folder.
    void goHome() {
        if (state_.directory && state_.running == u"cd")
            add({QStringLiteral("~"), false, false, false, true, true}, false);
    }
    void add(CommandWord word, const bool expanded) {
        while (word.text.endsWith(u':') || word.text.endsWith(u','))
            word.text.chop(1);
        if (expanded || word.text.isEmpty() || word.text.size() > maximumWord ||
            word.text.contains(QStringLiteral("://")) ||
            (!word.directory && (word.text == u"." || word.text == u"..")))
            return;
        // The same word again counts: it may be used in another folder by then.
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
