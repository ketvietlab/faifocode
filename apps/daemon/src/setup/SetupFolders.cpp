#include "setup/SetupFolders.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumFolders = 32;
constexpr int maximumLinks = 40; // as many as a system follows

bool inside(const QString& root, const QString& path) {
    return path == root || path.startsWith(root + u'/');
}

void join(QStringList& into, const QStringList& more) {
    for (const QString& folder : more)
        if (!into.contains(folder))
            into.append(folder);
}

class Walk final {
  public:
    Walk(const WorktreePaths& paths, const QString& start) : paths_(paths) {
        found_.all.append(start);
        enter(found_.all);
    }

    CommandFolders follow(const QList<CommandWord>& words) {
        const bool unordered =
            std::any_of(words.cbegin(), words.cend(),
                        [](const CommandWord& word) { return word.mark == Mark::Unordered; });
        for (const CommandWord& word : words) {
            QStringList used;
            if (word.mark == Mark::Word)
                used = read(word);
            else
                pass(word.mark);
            found_.of.append(used);
            if (stopped())
                return found_;
        }
        if (unordered)
            reachAll(words);
        return found_;
    }

  private:
    using Mark = CommandWord::Mark;
    // The folders a shell can be in, as sets: after a command that worked and after one that
    // failed. A list is what && and || join.
    struct Shell {
        QStringList list;     // when the list started
        QStringList pipeline; // when the pipeline started
        QStringList run;      // the current command runs here
        QStringList local;    // and with -C, here
        QStringList worked;   // after the current command
        QStringList failed;
        QStringList before;     // from the commands before it in the list, when it does not run
        Mark joined{Mark::End}; // how it joins them
        bool piped{false};
        bool negated{false}; // ! cd a fails in a
        QString program;
    };

    [[nodiscard]] bool stopped() const { return !found_.outside.isEmpty() || found_.tooMany; }

    void enter(const QStringList& folders) {
        Shell shell;
        shell.list = folders;
        shells_.append(shell);
        command(shell.list, Mark::End, {});
    }
    void command(const QStringList& run, const Mark joined, const QStringList& before) {
        Shell& shell = shells_.last();
        shell.run = shell.pipeline = shell.local = shell.worked = shell.failed = run;
        shell.joined = joined;
        shell.before = before;
        shell.piped = false;
        shell.negated = false;
        shell.program.clear();
    }

    void pass(const Mark mark) {
        if (mark == Mark::Open) {
            enter(shells_.constLast().local);
            return;
        }
        if (mark == Mark::Close) {
            if (shells_.size() > 1)
                shells_.removeLast();
            return;
        }
        if (mark == Mark::Unordered)
            return;
        Shell& shell = shells_.last();
        if (mark == Mark::Pipe) {
            // Each command of a pipeline has a shell of its own.
            shell.piped = true;
            shell.run = shell.local = shell.pipeline;
            shell.program.clear();
            return;
        }
        QStringList worked = shell.piped ? shell.pipeline : shell.worked;
        const QStringList failed = shell.piped ? shell.pipeline : shell.failed;
        const QStringList before = shell.before;
        if (mark == Mark::Background) {
            command(shell.list, Mark::End, {});
            return;
        }
        QStringList stays = shell.joined == Mark::And ? before : QStringList();
        if (shell.joined == Mark::Or)
            join(worked, before);
        if (mark == Mark::And) {
            join(stays, failed);
            command(worked, Mark::And, stays);
        } else if (mark == Mark::Or) {
            // Whatever failed, a cd included, the next command may run where the list started.
            QStringList run = shell.list;
            join(run, worked);
            join(run, failed);
            join(run, stays);
            command(run, Mark::Or, worked);
        } else {
            // sh -e stops at the last command of a list, not at the ones before && in it.
            QStringList next = worked;
            join(next, stays);
            if (shells_.size() > 2 || goesOnAfterFailure_)
                join(next, failed);
            shell.list = next;
            command(next, Mark::End, {});
        }
    }

    QStringList read(const CommandWord& word) {
        Shell& shell = shells_.last();
        QStringList used = shell.local;
        if (word.directory) {
            if (word.moves) {
                QStringList failed;
                shell.worked = change(shell.run, word.text, &failed);
                shell.failed = failed;
                if (shell.negated) {
                    join(shell.worked, failed);
                    shell.failed = shell.worked;
                }
            } else {
                // make -C a -C b: b is below a; another tool may take b alone.
                used = shell.run;
                join(used, shell.local);
                shell.local = change(used, word.text, nullptr);
            }
            return used;
        }
        if (word.command) {
            shell.program = word.text;
            shell.negated = shell.negated || word.text == u"!";
            if (word.text == u"exit" || word.text == u"return") {
                shell.worked.clear();
                shell.failed.clear();
            }
        } else if (shell.program == u"set" && word.text.startsWith(u'+')) {
            goesOnAfterFailure_ = true;
        }
        return used;
    }

    // `text` from each of `folders`. A shell keeps the name it changed to and the system the
    // folder that name leads to, so both count.
    QStringList change(const QStringList& folders, const QString& text, QStringList* failed) {
        QStringList next;
        for (const QString& folder : folders) {
            const QString name = paths_.named(folder, text);
            const auto direct = paths_.real(folder, text);
            const auto byName = paths_.real(QStringLiteral("."), name);
            if (name.isEmpty() || !direct || !byName || !paths_.holds(*direct) ||
                !paths_.holds(*byName)) {
                found_.outside = text;
                return {};
            }
            const QStringList places{name, paths_.relative(*direct), paths_.relative(*byName)};
            join(next, places);
            if (failed && !QFileInfo(*direct).isDir())
                join(*failed, {folder});
        }
        join(found_.all, next);
        found_.tooMany = found_.all.size() > maximumFolders;
        return next;
    }

    // Every order of the folders the command changes to, as far as they exist.
    void reachAll(const QList<CommandWord>& words) {
        QStringList texts;
        for (const CommandWord& word : words)
            if (word.directory && !texts.contains(word.text))
                texts.append(word.text);
        for (qsizetype i = 0; i < found_.all.size() && !stopped(); ++i) {
            for (const QString& text : std::as_const(texts)) {
                const QStringList known = found_.all;
                QStringList missing;
                change({known.at(i)}, text, &missing);
                if (!missing.isEmpty())
                    found_.all = known; // a folder that is not there leads nowhere further
                if (stopped())
                    return;
            }
        }
        for (qsizetype i = 0; i < words.size(); ++i)
            if (words.at(i).mark == Mark::Word)
                found_.of[i] = found_.all;
    }

    const WorktreePaths& paths_;
    CommandFolders found_;
    QList<Shell> shells_;
    bool goesOnAfterFailure_{false};
};
} // namespace

bool WorktreePaths::holds(const QString& path) const {
    if (!inside(worktree_.root, path))
        return false;
    const QString below = relative(path);
    return below.section(u'/', 0, 0).compare(u".git", Qt::CaseInsensitive) != 0 &&
           !inside(worktree_.gitDirectory, path) && !inside(worktree_.repository, path);
}

QString WorktreePaths::relative(const QString& path) const {
    return path == worktree_.root ? QStringLiteral(".") : path.sliced(worktree_.root.size() + 1);
}

QString WorktreePaths::named(const QString& folder, const QString& text) const {
    QString path = QDir::cleanPath(
        QDir::isAbsolutePath(text) ? text : worktree_.root + u'/' + folder + u'/' + text);
    // The same place written another way, such as /tmp and /private/tmp.
    if (QDir::isAbsolutePath(text) && !inside(worktree_.root, path))
        if (const QString real = QFileInfo(path).canonicalFilePath(); !real.isEmpty())
            path = real;
    return inside(worktree_.root, path) ? relative(path) : QString();
}

std::optional<QString> WorktreePaths::real(const QString& folder, const QString& text) const {
    const bool absolute = QDir::isAbsolutePath(text);
    QString place = absolute ? QStringLiteral("/") : worktree_.root;
    for (const QString& part : (absolute ? text : folder + u'/' + text).split(u'/')) {
        if (part.isEmpty() || part == u".")
            continue;
        if (part == u"..") {
            place = QFileInfo(place).path();
            continue;
        }
        const QFileInfo next(place.endsWith(u'/') ? place + part : place + u'/' + part);
        const QString found = next.canonicalFilePath();
        if (found.isEmpty() && next.isSymLink())
            return std::nullopt;
        place = found.isEmpty() ? next.filePath() : found;
    }
    return place;
}

QList<PathPlace> WorktreePaths::places(const QString& path,
                                       const std::function<bool(const QString&)>& follows) const {
    QList<PathPlace> found;
    QStringList rest = path.split(u'/');
    QString place = worktree_.root;
    bool named = false; // behind a link that is not followed only names are left
    for (int links = 0; !rest.isEmpty();) {
        const QString part = rest.takeFirst();
        if (part.isEmpty() || part == u".")
            continue;
        if (part == u"..") {
            place = place.section(u'/', 0, -2);
            continue;
        }
        const QString next = place + u'/' + part;
        const bool below = next != worktree_.root && inside(worktree_.root, next);
        const QFileInfo info(next);
        bool link = !named && info.isSymbolicLink();
        if (link && below && follows && !follows(relative(next))) {
            named = true;
            link = false;
        }
        if (below)
            found.append({relative(next), link});
        if (!link) {
            place = next;
            continue;
        }
        if (++links > maximumLinks)
            break;
        const QString target = info.readSymLink();
        if (QDir::isAbsolutePath(target))
            place.clear();
        rest = target.split(u'/') + rest;
    }
    return found;
}

QString WorktreePaths::settled(const QString& path) const {
    QString place = worktree_.root + u'/' + path;
    for (int links = 0; QFileInfo(place).isSymbolicLink();) {
        if (++links > maximumLinks)
            return {};
        const QString target = QFileInfo(place).readSymLink();
        place = QDir::isAbsolutePath(target) ? target : place.section(u'/', 0, -2) + u'/' + target;
    }
    const QFileInfo info(place);
    if (!info.exists())
        return {};
    return info.isDir() ? info.canonicalFilePath()
                        : QFileInfo(place.section(u'/', 0, -2) + u'/').canonicalFilePath() + u'/' +
                              place.section(u'/', -1);
}

CommandFolders foldersOf(const WorktreePaths& paths, const QString& start,
                         const QList<CommandWord>& words) {
    return Walk(paths, start).follow(words);
}

} // namespace faifocode::daemon::setup
