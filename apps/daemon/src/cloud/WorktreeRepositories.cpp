#include "cloud/WorktreeRepositories.h"

#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

namespace faifocode::daemon {
namespace {

// Git resolves a relative link from the folder that holds it, wherever a symbolic link to that
// folder is. What it names may be gone, so only the folder is looked up. An absolute link is
// returned as written.
QString linkedPath(const QString& folder, const QString& link) {
    if (QFileInfo(link).isAbsolute())
        return link;
    const QString real = QFileInfo(folder).canonicalFilePath();
    return QDir::cleanPath(QDir(real.isEmpty() ? folder : real).absoluteFilePath(link));
}

} // namespace

QString worktreeGitDirectory(const QString& worktree) {
    const QFileInfo dotGit(QDir(worktree).filePath(QStringLiteral(".git")));
    if (dotGit.isDir())
        return dotGit.absoluteFilePath();
    if (!dotGit.isFile())
        return {};
    QFile marker(dotGit.absoluteFilePath());
    if (!marker.open(QIODevice::ReadOnly))
        return {};
    const QString value = QString::fromUtf8(marker.readLine()).trimmed();
    if (!value.startsWith(QStringLiteral("gitdir: ")))
        return {};
    return linkedPath(worktree, value.mid(8).trimmed());
}

QString linkedCheckout(const QString& administration) {
    QFile gitdir(QDir(administration).filePath(QStringLiteral("gitdir")));
    if (!gitdir.open(QIODevice::ReadOnly))
        return {};
    const QString dotGit = QString::fromUtf8(gitdir.readLine()).trimmed();
    if (!dotGit.endsWith(QStringLiteral("/.git")))
        return {};
    return QDir::cleanPath(linkedPath(administration, dotGit).chopped(5));
}

QString worktreeCommonDirectory(const QString& worktree) {
    const QString gitDirectory = worktreeGitDirectory(worktree);
    if (gitDirectory.isEmpty())
        return {};
    // A linked checkout's Git directory names the shared one in its commondir file.
    QString common = gitDirectory;
    QFile marker(QDir(gitDirectory).filePath(QStringLiteral("commondir")));
    if (marker.open(QIODevice::ReadOnly)) {
        const QString value = QString::fromUtf8(marker.readLine()).trimmed();
        if (!value.isEmpty())
            common = QFileInfo(value).isAbsolute() ? value : QDir(gitDirectory).filePath(value);
    }
    return QFileInfo(common).canonicalFilePath();
}

QString worktreeRepository(const QString& worktree) {
    const QString gitDirectory = worktreeGitDirectory(worktree);
    const qsizetype linked = gitDirectory.indexOf(QStringLiteral("/.git/worktrees/"));
    return linked > 0 ? gitDirectory.left(linked) : worktree;
}

namespace {

// A deleted worktree has no canonical path of its own; its parent usually still does, which
// matters where the parent is reached through a link, such as /tmp on macOS.
QString comparablePath(const QString& path) {
    const QFileInfo info(path);
    if (const QString canonical = info.canonicalFilePath(); !canonical.isEmpty())
        return canonical;
    const QString parent = QFileInfo(info.absolutePath()).canonicalFilePath();
    return QDir::cleanPath(parent.isEmpty() ? info.absoluteFilePath()
                                            : QDir(parent).filePath(info.fileName()));
}

} // namespace

QHash<QString, QString> resolveWorktreeRepositories(LocalJournal& journal) {
    QHash<QString, QString> repositories = journal.worktreeRepositories();
    QSet<QString> known;
    QStringList unresolved;
    for (auto it = repositories.begin(); it != repositories.end(); ++it) {
        const QString worktree = comparablePath(it.key());
        // Relative links used to be saved as <worktree>/../<repository>, which leads nowhere once
        // the worktree is deleted. The worktree's path had no symbolic links in it.
        if (it.value().contains(QStringLiteral("/../"))) {
            const QString repository = QDir::cleanPath(it.value());
            if (journal.rememberWorktreeRepository(it.key(), repository))
                it.value() = repository;
        }
        if (QFileInfo(worktree).isDir()) {
            const QString repository = worktreeRepository(worktree);
            known.insert(repository);
            if (repository == worktree)
                continue;
            if (it.value() != repository &&
                journal.rememberWorktreeRepository(it.key(), repository))
                it.value() = repository;
        } else if (it.value().isEmpty()) {
            unresolved.append(it.key());
        } else {
            known.insert(it.value());
        }
    }
    if (unresolved.isEmpty())
        return repositories;
    // Git lists each linked worktree under <repository>/.git/worktrees/<name>/gitdir,
    // which holds the path of the worktree's .git file, until the entry is pruned.
    QHash<QString, QString> registered;
    for (const QString& repository : std::as_const(known)) {
        const QDir administration(QDir(repository).filePath(QStringLiteral(".git/worktrees")));
        for (const QString& name : administration.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString worktree = linkedCheckout(administration.filePath(name));
            if (!worktree.isEmpty())
                registered.insert(worktree, repository);
        }
    }
    for (const QString& worktree : std::as_const(unresolved)) {
        const QString path = comparablePath(worktree);
        QString repository = registered.value(path);
        // Once pruned, only the name is left. The desktop creates a worktree beside its
        // repository as <repository>-<branch>, so the longest such sibling checkout is taken.
        // Only the names before each '-' are looked up: listing the parent ran on every
        // heartbeat for every deleted worktree, and a temporary folder holding tens of
        // thousands of entries blocked the daemon for seconds each time.
        if (repository.isEmpty()) {
            const QFileInfo info(path);
            const QDir parent(info.absolutePath());
            const QString fileName = info.fileName();
            for (qsizetype dash = fileName.lastIndexOf(QLatin1Char('-')); dash > 0;
                 dash = fileName.lastIndexOf(QLatin1Char('-'), dash - 1)) {
                const QString sibling = fileName.left(dash);
                if (!sibling.startsWith(QLatin1Char('.')) &&
                    QFileInfo(parent.filePath(sibling + QStringLiteral("/.git"))).isDir()) {
                    repository = parent.filePath(sibling);
                    break;
                }
            }
        }
        if (!repository.isEmpty() && journal.rememberWorktreeRepository(worktree, repository))
            repositories.insert(worktree, repository);
    }
    return repositories;
}

} // namespace faifocode::daemon
