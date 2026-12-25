#include "cloud/WorktreeBranches.h"

#include "cloud/WorktreeRepositories.h"
#include "runtime/WorktreeAddition.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumOutputBytes = 1024 * 1024;

struct GitRun {
    QByteArray output;
    bool ok{false};
};

// Git without prompts, pagers or colour, its output capped so a repository with a huge
// number of refs cannot grow it without bound. The environment is the read path's hardened
// one (no inherited GIT_DIR/GIT_WORK_TREE/GIT_INDEX_FILE), and fsmonitor is off. Hooks and
// filters still run for a checkout, as they would for `git worktree add` on this machine.
GitRun runGit(const QString& directory, const QStringList& arguments, const int timeoutMs,
              const ReadOnlyWorkspaceFiles::Downloads downloads =
                  ReadOnlyWorkspaceFiles::Downloads::Blocked) {
    GitRun result;
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        return result;
    QProcess process;
    process.setProcessEnvironment(ReadOnlyWorkspaceFiles::hardenedGitEnvironment(downloads));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setWorkingDirectory(directory);
    process.start(git, QStringList{QStringLiteral("-c"), QStringLiteral("color.ui=false"),
                                   QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false")} +
                           arguments);
    if (!process.waitForStarted(3000))
        return result;
    for (int elapsed = 0; elapsed < timeoutMs; elapsed += 100) {
        process.waitForFinished(100);
        result.output += process.readAll();
        if (result.output.size() > maximumOutputBytes)
            break;
        if (process.state() == QProcess::NotRunning) {
            result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
            return result;
        }
    }
    process.kill();
    process.waitForFinished(1000);
    return {};
}

} // namespace

QStringList repositoryCheckouts(const QString& repository) {
    QStringList checkouts;
    if (!QFileInfo(QDir(repository).filePath(QStringLiteral(".git"))).isDir())
        return checkouts;
    checkouts.append(repository);
    // Git lists each linked worktree under <repository>/.git/worktrees/<name>/gitdir, which
    // holds the path of the worktree's .git file.
    const QDir administration(QDir(repository).filePath(QStringLiteral(".git/worktrees")));
    for (const QString& name :
         administration.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        QFile gitdir(administration.filePath(name + QStringLiteral("/gitdir")));
        if (!gitdir.open(QIODevice::ReadOnly))
            continue;
        const QString dotGit = QString::fromUtf8(gitdir.readLine()).trimmed();
        if (!dotGit.endsWith(QStringLiteral("/.git")))
            continue;
        const QString worktree = QDir::cleanPath(dotGit.chopped(5));
        if (QFileInfo(worktree).isDir() && !checkouts.contains(worktree))
            checkouts.append(worktree);
    }
    return checkouts;
}

QString checkoutBranch(const QString& worktree) {
    QFile head(QDir(worktreeGitDirectory(worktree)).filePath(QStringLiteral("HEAD")));
    if (!head.open(QIODevice::ReadOnly))
        return {};
    const QString value = QString::fromUtf8(head.readLine()).trimmed();
    const QString prefix = QStringLiteral("ref: refs/heads/");
    return value.startsWith(prefix) ? value.mid(prefix.size()) : QString();
}

RepositoryBranches readRepositoryBranches(const QString& repository) {
    RepositoryBranches branches;
    const GitRun run = runGit(repository,
                              {QStringLiteral("for-each-ref"), QStringLiteral("--sort=refname"),
                               QStringLiteral("--format=%(refname)%09%(symref)"),
                               QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")},
                              10'000);
    if (!run.ok)
        return branches;
    for (const QByteArray& line : run.output.split('\n')) {
        const QList<QByteArray> fields = line.split('\t');
        // `origin/HEAD` is a symbolic ref, not a branch to start from.
        if (fields.size() != 2 || !fields.at(1).isEmpty())
            continue;
        const QString ref = QString::fromUtf8(fields.at(0));
        if (ref.startsWith(QStringLiteral("refs/heads/")))
            branches.local.append(ref.mid(11));
        else if (ref.startsWith(QStringLiteral("refs/remotes/")))
            branches.remote.append(ref.mid(13));
    }
    branches.ok = true;
    return branches;
}

bool validNewBranchName(const QString& name) {
    static const QRegularExpression forbidden(
        QStringLiteral(R"([\x00-\x20\x7f~^:?*\[\\]|\.\.|@\{|//|^[-/.]|[/.]$|\.lock$|\.lock/|/\.)"));
    return !name.isEmpty() && name.size() <= 200 && name != QStringLiteral("@") &&
           !forbidden.match(name).hasMatch();
}

int baseRecordMilliseconds(const QDeadlineTimer answerBy) {
    constexpr int mostMs = 5'000;
    // runGit waits up to 3 s for Git to start and 1 s for it to stop.
    constexpr int startAndStopMs = 4'000;
    return answerBy.isForever()
               ? mostMs
               : int(std::clamp<qint64>(answerBy.remainingTime() - startAndStopMs, 0, mostMs));
}

QString newWorktreePath(const QString& repository, const QString& branch) {
    QString directory = branch.trimmed();
    directory.replace(QLatin1Char('/'), QLatin1Char('-'));
    directory.replace(QLatin1Char('\\'), QLatin1Char('-'));
    const QFileInfo primary(QDir::cleanPath(repository));
    return QDir::cleanPath(
        primary.dir().filePath(primary.fileName() + QLatin1Char('-') + directory));
}

namespace {

// The commit a branch or `HEAD` is at now, or nothing when Git has to be given the name: with these
// settings the new branch tracks a local one, which a commit alone does not say.
QString commitToStartFrom(const QString& checkout, const QString& ref) {
    const GitRun tracking =
        runGit(checkout,
               {QStringLiteral("config"), QStringLiteral("--default"), QStringLiteral("true"),
                QStringLiteral("--get"), QStringLiteral("branch.autoSetupMerge")},
               5'000);
    const QByteArray setting = tracking.output.trimmed().toLower();
    if (!tracking.ok || setting == "always" || setting == "inherit")
        return {};
    const GitRun read = runGit(checkout,
                               {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("--quiet"), ref + QStringLiteral("^{commit}")},
                               5'000);
    static const QRegularExpression commit(
        QRegularExpression::anchoredPattern(QStringLiteral("[0-9a-f]{40}|[0-9a-f]{64}")));
    const QString value = QString::fromLatin1(read.output).trimmed();
    return read.ok && commit.match(value).hasMatch() ? value : QString();
}

// Both ways to name a base end here: `baseRef` turns the listed branches into the ref to start
// from, or into nothing when the base is not one of them.
template <typename BaseRef>
AddedWorktree cutWorktree(const QString& repository, const QString& checkout, const QString& branch,
                          const BaseRef& baseRefOf,
                          const QDeadlineTimer answerBy = QDeadlineTimer(QDeadlineTimer::Forever),
                          const std::function<void()>& baseRead = {}) {
    AddedWorktree added;
    if (!validNewBranchName(branch)) {
        added.errorCode = QStringLiteral("invalid_branch_name");
        added.message = QStringLiteral("The branch name is not valid.");
        return added;
    }
    const RepositoryBranches branches = readRepositoryBranches(repository);
    if (!branches.ok) {
        added.errorCode = QStringLiteral("worktree_create_failed");
        added.message = QStringLiteral("Could not read the repository's branches.");
        return added;
    }
    if (branches.local.contains(branch)) {
        added.errorCode = QStringLiteral("branch_exists");
        added.message = QStringLiteral("A branch with this name already exists.");
        return added;
    }
    // The base is a listed name, so it cannot smuggle an option or a revision expression.
    const QString baseRef = baseRefOf(branches);
    if (baseRef.isEmpty()) {
        added.errorCode = QStringLiteral("base_branch_not_found");
        added.message = QStringLiteral("The branch to start from no longer exists.");
        return added;
    }
    const QString target = newWorktreePath(repository, branch);
    if (QFileInfo::exists(target)) {
        added.errorCode = QStringLiteral("worktree_exists");
        added.message = QStringLiteral("A folder for this worktree already exists.");
        return added;
    }
    QString start = baseRef;
    if (baseRead) {
        // A commit moves no remote-tracking branch, so those keep their name.
        const bool remote = baseRef.startsWith(QStringLiteral("refs/remotes/"));
        const QString commit = remote ? QString() : commitToStartFrom(checkout, baseRef);
        if (!commit.isEmpty())
            start = commit;
        if (remote || !commit.isEmpty())
            baseRead();
    }
    const QDeadlineTimer startBy =
        answerBy.isForever()
            ? answerBy
            : QDeadlineTimer(std::max<qint64>(answerBy.remainingTime() - worktreeAdditionMs, 0));
    // A fetch holds the repository for as long as it runs. Both waits end at `startBy`.
    const RepositoryWrite write(checkout, int(startBy.remainingTime()));
    const WorktreeAddition addition(checkout, startBy);
    if (!write.held() || !addition.held() || startBy.hasExpired()) {
        added.errorCode = QStringLiteral("git_expired");
        added.message = QStringLiteral("Too little time was left to create the worktree on this "
                                       "machine, so nothing was created. Try again.");
        return added;
    }
    const GitRun run = runGit(checkout,
                              {QStringLiteral("worktree"), QStringLiteral("add"),
                               QStringLiteral("-b"), branch, QStringLiteral("--"), target, start},
                              30'000, ReadOnlyWorkspaceFiles::Downloads::Allowed);
    if (!run.ok || !QFileInfo(target).isDir()) {
        added.errorCode = QStringLiteral("worktree_create_failed");
        const QString output = QString::fromLocal8Bit(run.output).trimmed();
        added.message = output.isEmpty() ? QStringLiteral("Git could not create the worktree.")
                                         : output.left(500);
        return added;
    }
    // The branch that was chosen, which the worktree's setup is read from (setup::baseRefs).
    if (const int recordMs = baseRecordMilliseconds(answerBy); recordMs > 0)
        (void)runGit(repository,
                     {QStringLiteral("config"), QStringLiteral("--local"),
                      QStringLiteral("branch.%1.faifocode-base").arg(branch), baseRef},
                     recordMs);
    added.path = QFileInfo(target).canonicalFilePath();
    return added;
}

} // namespace

AddedWorktree addWorktree(const QString& repository, const QString& branch, const QString& base) {
    return cutWorktree(repository, repository, branch, [&base](const RepositoryBranches& branches) {
        if (branches.local.contains(base))
            return QStringLiteral("refs/heads/") + base;
        if (branches.remote.contains(base))
            return QStringLiteral("refs/remotes/") + base;
        return QString();
    });
}

AddedWorktree addWorktreeFromRef(const QString& repository, const QString& checkout,
                                 const QString& branch, const QString& ref,
                                 const QDeadlineTimer answerBy,
                                 const std::function<void()>& baseRead) {
    return cutWorktree(
        repository, checkout, branch,
        [&ref](const RepositoryBranches& branches) {
            const QString heads = QStringLiteral("refs/heads/");
            const QString remotes = QStringLiteral("refs/remotes/");
            const bool listed =
                ref == QStringLiteral("HEAD") ||
                (ref.startsWith(heads) && branches.local.contains(ref.mid(heads.size()))) ||
                (ref.startsWith(remotes) && branches.remote.contains(ref.mid(remotes.size())));
            return listed ? ref : QString();
        },
        answerBy, baseRead);
}

} // namespace faifocode::daemon
