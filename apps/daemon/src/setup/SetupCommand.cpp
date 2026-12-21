#include "setup/SetupCommand.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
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

bool isPython(const QString& program) { return program.startsWith(QStringLiteral("python")); }

// Programs whose first argument is a script to run.
bool interprets(const QString& program) {
    static const QStringList programs{"sh",   "bash", "dash", "zsh",  "ksh",  ".",   "source",
                                      "node", "deno", "bun",  "ruby", "perl", "php", "osascript"};
    return programs.contains(program) || isPython(program);
}

bool isName(const QStringView text) {
    static const QRegularExpression name(QStringLiteral("\\A[A-Za-z_][A-Za-z0-9_]*\\z"));
    return name.matchView(text).hasMatch();
}

bool isModule(const QString& text) {
    const QStringList parts = text.split(u'.');
    return std::all_of(parts.cbegin(), parts.cend(),
                       [](const QString& part) { return isName(part); });
}

// What an interpreter runs when it is given a folder, or a name without its ending.
QStringList shorterNames(const QString& program, const QString& script) {
    QString name = script;
    while (name.size() > 1 && name.endsWith(u'/')) // node ./tools/
        name.chop(1);
    if (name.startsWith(QStringLiteral("./")))
        name = name.sliced(2);
    if (name.isEmpty()) // node ./
        name = QStringLiteral(".");
    if (isPython(program))
        return {name + QStringLiteral("/__main__.py")};
    if (program == u"node" || program == u"bun")
        return name == u"."
                   ? QStringList{QStringLiteral("./package.json"), QStringLiteral("./index.js")}
                   : QStringList{name + QStringLiteral(".js"),
                                 name + QStringLiteral("/package.json"),
                                 name + QStringLiteral("/index.js")};
    return {};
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
        bool module{false};  // the word after -m
        bool modules{false}; // python runs a module, and may be given others to run
        bool value{false};   // an option's own, such as -W ignore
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
        if (name == u"PYTHONPATH")
            for (const QString& folder : text.mid(equals + 1).split(u':', Qt::SkipEmptyParts))
                if (!folder.contains(u'$') && !modulePaths_.contains(folder))
                    modulePaths_.append(folder);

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
        } else if (std::exchange(state_.value, false)) {
            add({text}, expanded);
        } else if (std::exchange(state_.module, false)) {
            addModule(text, expanded);
            if (!isPython(state_.running))
                add({text}, expanded);
            state_.modules = true;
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
            const bool script = std::exchange(state_.script, false);
            add({text, code && !split, script}, expanded);
            if (script)
                for (const QString& found : shorterNames(state_.running, text)) {
                    CommandWord shorter{found};
                    shorter.manifest = found.endsWith(QStringLiteral("/package.json"));
                    add(std::move(shorter), expanded);
                }
            if (state_.modules && text.contains(u'.')) // python -m unittest a.b
                addModule(text, expanded);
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
        if (state_.script && isPython(state_.running)) {
            pythonOption(text);
            return;
        }
        // Another tool that starts python: coverage run -m x, uv run python -m x.
        state_.module = text == u"-m" && !state_.script;
        // sh -c, sh -ec, node -e: code follows, not a script's name.
        const bool shell = state_.running.endsWith(QStringLiteral("sh"));
        const bool single = !text.startsWith(QStringLiteral("--"));
        if (state_.script && single &&
            (text.endsWith(u'c') || (!shell && (text.endsWith(u'e') || text == u"-p")))) {
            state_.script = false;
            state_.code = shell;
        }
    }
    // Letters can stand together, and the last takes the rest of the word: -Im x, -mx, -Wignore.
    void pythonOption(const QString& text) {
        if (text.startsWith(QStringLiteral("--")))
            return;
        for (qsizetype i = 1; i < text.size(); ++i) {
            const QChar letter = text.at(i);
            if (!QStringView(u"cmWX").contains(letter))
                continue;
            const QString rest = text.sliced(i + 1);
            if (letter == u'm' || letter == u'c')
                state_.script = false;
            if (letter == u'm' && !rest.isEmpty())
                addModule(rest, false);
            state_.modules = letter == u'm';
            state_.module = letter == u'm' && rest.isEmpty();
            state_.value = letter != u'm' && rest.isEmpty();
            return;
        }
    }
    // python -m a.b runs a/__init__.py, then a/b.py, or a/b/__init__.py and a/b/__main__.py. It
    // looks in the folder it is in and in PYTHONPATH.
    void addModule(const QString& text, const bool expanded) {
        if (!isModule(text))
            return;
        const QStringList parts = text.split(u'.');
        for (const QString& folder : QStringList{QString()} + modulePaths_) {
            const QString start = folder.isEmpty() ? QString() : folder + u'/';
            for (qsizetype i = 1; i <= parts.size(); ++i)
                add({start + parts.first(i).join(u'/') + QStringLiteral("/__init__.py")}, expanded);
            add({start + parts.join(u'/') + QStringLiteral(".py")}, expanded);
            add({start + parts.join(u'/') + QStringLiteral("/__main__.py")}, expanded);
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
        if (expanded && (word.directory || word.written || word.command || word.script)) {
            word.unknown = true;
            words.append(std::move(word));
            return;
        }
        if (expanded || word.text.isEmpty() || word.text.size() > maximumWord ||
            word.text.contains(QStringLiteral("://")) ||
            (!word.directory && (word.text == u"." || word.text == u"..")))
            return;
        // The same word again counts: it may be used in another folder by then.
        words.append(std::move(word));
    }

    State state_;
    QStringList modulePaths_; // PYTHONPATH, wherever the text sets it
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
