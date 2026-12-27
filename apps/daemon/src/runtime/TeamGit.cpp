// ADR 0114: the questions a team asks git. Nothing here reads the session runtime.
#include "runtime/TeamGit.h"

#include "ProcessEnvironment.h"
#include "runtime/WorktreeAddition.h"
#include "teams/TeamBranchNames.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>

namespace faifocode::daemon::team_git {
namespace {

QProcessEnvironment gitEnvironment() {
    auto environment = tool_locations::processEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return environment;
}

// Whether the command changes the repository's refs, configuration, worktrees or a checkout.
bool writes(const QStringList& arguments) {
    const QString command = arguments.value(0);
    const QString action = arguments.value(1);
    return command == QStringLiteral("merge") || command == QStringLiteral("reset") ||
           (command == QStringLiteral("branch") && action != QStringLiteral("--show-current")) ||
           (command == QStringLiteral("config") && action == QStringLiteral("--local")) ||
           (command == QStringLiteral("worktree") && action != QStringLiteral("list"));
}

} // namespace

std::optional<QString> output(const QString& directory, const QStringList& arguments) {
    if (directory.isEmpty())
        return std::nullopt;
    // Before git starts, so its time limit does not include the wait.
    std::optional<RepositoryWrite> write;
    if (writes(arguments))
        write.emplace(directory);
    std::optional<WorktreeAddition> addition;
    if (arguments.startsWith(QStringLiteral("worktree")) &&
        arguments.value(1) == QStringLiteral("add"))
        addition.emplace(directory);
    QProcess process;
    process.setWorkingDirectory(directory);
    process.setProcessEnvironment(gitEnvironment());
    process.start(QStringLiteral("git"),
                  QStringList{QStringLiteral("--no-optional-locks")} + arguments);
    if (!process.waitForFinished(15000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return std::nullopt;
    return QString::fromUtf8(process.readAllStandardOutput());
}

std::optional<QString> inspect(const QString& directory, const QStringList& arguments,
                               const git_inspection::Filters filters) {
    if (directory.isEmpty())
        return std::nullopt;
    const auto command = git_inspection::prepare(QStringLiteral("git"), directory, gitEnvironment(),
                                                 arguments, filters);
    return command ? output(directory, *command) : std::nullopt;
}

QString repositoryOf(const QString& worktreePath) {
    QProcess process;
    process.setWorkingDirectory(worktreePath);
    process.setProcessEnvironment(gitEnvironment());
    process.start(QStringLiteral("git"),
                  {QStringLiteral("--no-optional-locks"), QStringLiteral("rev-parse"),
                   QStringLiteral("--path-format=absolute"), QStringLiteral("--git-common-dir")});
    if (!process.waitForFinished(5000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return {};
    const QFileInfo common(QString::fromUtf8(process.readAllStandardOutput()).trimmed());
    // The main worktree holds the common ".git"; a bare repository is its own key.
    return common.fileName() == QStringLiteral(".git")
               ? QFileInfo(common.absolutePath()).canonicalFilePath()
               : common.canonicalFilePath();
}

QString taskCommit(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    if (task.branch.isEmpty())
        return {};
    // The branch itself, not a worktree's HEAD: a worktree can be detached or on another
    // branch, and the branch can move without it.
    return output(team.repository, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                    QStringLiteral("--quiet"), QStringLiteral("--end-of-options"),
                                    QStringLiteral("refs/heads/%1^{commit}").arg(task.branch)})
        .value_or(QString{})
        .trimmed();
}

// Exit 0: an ancestor; 1: not one; anything else: git could not tell.
std::optional<bool> isAncestor(const QString& repository, const QString& commit,
                               const QString& of) {
    QProcess process;
    process.setWorkingDirectory(repository);
    process.start(QStringLiteral("git"),
                  {QStringLiteral("--no-optional-locks"), QStringLiteral("merge-base"),
                   QStringLiteral("--is-ancestor"), QStringLiteral("--end-of-options"), commit,
                   of});
    if (!process.waitForFinished(15000) || process.exitStatus() != QProcess::NormalExit)
        return std::nullopt;
    if (process.exitCode() == 0 || process.exitCode() == 1)
        return process.exitCode() == 0;
    return std::nullopt;
}

namespace {

QString remoteIntegration(const teams::Team& team) {
    return QStringLiteral("refs/remotes/origin/%1").arg(team.integrationBranch);
}

// When each repository's integration branch was last fetched, by anything in this daemon.
struct FetchTimes final {
    QMutex mutex;
    QHash<QString, IntegrationFreshness> byBranch;
};

FetchTimes& fetchTimes() {
    static FetchTimes times;
    return times;
}

QString fetchKey(const QString& repository, const QString& branch) {
    return repository + u'\n' + branch;
}

IntegrationFetch runFetch(const teams::Team& team) {
    if (team.integrationBranch.isEmpty())
        return IntegrationFetch::noOrigin;
    const auto remotes = output(team.repository, {"remote"});
    if (!remotes)
        return IntegrationFetch::failed;
    if (!remotes->split(u'\n').contains(QStringLiteral("origin")))
        return IntegrationFetch::noOrigin;
    QProcess process;
    process.setWorkingDirectory(team.repository);
    QProcessEnvironment environment = tool_locations::processEnvironment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    // An ssh remote asks for no passphrase and no host key: it fails at once instead.
    // GIT_SSH_COMMAND outranks the repository's core.sshCommand, so the command the user
    // configured (often `ssh -i <key>` for a second account) is kept and only made
    // non-interactive. Without it, the fetch authenticated with the default key and the host
    // answered as if the repository did not exist.
    if (!environment.contains(QStringLiteral("GIT_SSH_COMMAND"))) {
        const QString configured =
            output(team.repository, {QStringLiteral("config"), QStringLiteral("core.sshCommand")})
                .value_or(QString{})
                .trimmed();
        if (!configured.isEmpty() || !environment.contains(QStringLiteral("GIT_SSH")))
            environment.insert(QStringLiteral("GIT_SSH_COMMAND"),
                               (configured.isEmpty() ? QStringLiteral("ssh") : configured) +
                                   QStringLiteral(" -o BatchMode=yes"));
    }
    process.setProcessEnvironment(environment);
    const RepositoryWrite write(team.repository);
    process.start(
        QStringLiteral("git"),
        {QStringLiteral("fetch"), QStringLiteral("--quiet"), QStringLiteral("--no-tags"),
         QStringLiteral("--no-write-fetch-head"), QStringLiteral("origin"),
         QStringLiteral("+refs/heads/%1:%2").arg(team.integrationBranch, remoteIntegration(team))});
    if (!process.waitForFinished(20000)) {
        process.kill();
        process.waitForFinished(1000);
        return IntegrationFetch::failed;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0
               ? IntegrationFetch::fetched
               : IntegrationFetch::failed;
}

} // namespace

IntegrationFetch fetchIntegration(const teams::Team& team) {
    const auto started = QDateTime::currentDateTimeUtc();
    const auto result = runFetch(team);
    auto& times = fetchTimes();
    const QMutexLocker lock(&times.mutex);
    auto& freshness = times.byBranch[fetchKey(team.repository, team.integrationBranch)];
    freshness.begun = started;
    freshness.attempted = QDateTime::currentDateTimeUtc();
    freshness.failed = result == IntegrationFetch::failed;
    // What origin gains while git runs may be missing: the fetch vouches for its start.
    if (!freshness.failed)
        freshness.current = started;
    return result;
}

bool recentlyFetched(const QDateTime& time) {
    const qint64 age = time.isValid() ? time.msecsTo(QDateTime::currentDateTimeUtc()) : -1;
    return age >= 0 && age <= preparationLastsMs;
}

IntegrationFreshness integrationFreshness(const QString& repository, const QString& branch) {
    auto& times = fetchTimes();
    const QMutexLocker lock(&times.mutex);
    return times.byBranch.value(fetchKey(repository, branch));
}

namespace {

// The merge observer uses the last fetched ref when offline.
void refreshMergeObservation(const teams::Team& team) {
    static QMutex mutex;
    static QHash<QString, QDateTime> fetched;
    const QString key = team.repository + u'\n' + team.integrationBranch;
    {
        const QMutexLocker lock(&mutex);
        const auto last = fetched.constFind(key);
        if (last != fetched.cend() && last->secsTo(QDateTime::currentDateTimeUtc()) < 60)
            return;
        fetched.insert(key, QDateTime::currentDateTimeUtc());
    }
    (void)fetchIntegration(team);
}

} // namespace

std::optional<bool> isMerged(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    if (team.integrationBranch.isEmpty() || task.branch.isEmpty())
        return std::nullopt;
    const auto local = isAncestor(team.repository, task.branch, team.integrationBranch);
    if (local && *local)
        return true;
    // Merged on the remote while the local branch lags (ADR 0118).
    if (output(team.repository, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                 QStringLiteral("--quiet"), remoteIntegration(team)})) {
        const auto remote = isAncestor(team.repository, task.branch, remoteIntegration(team));
        if (remote)
            return *remote;
    }
    return local;
}

std::optional<bool> branchExists(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    if (task.branch.isEmpty())
        return false;
    if (team.repository.isEmpty())
        return std::nullopt;
    QProcess process;
    process.setWorkingDirectory(team.repository);
    process.start(QStringLiteral("git"),
                  {QStringLiteral("--no-optional-locks"), QStringLiteral("show-ref"),
                   QStringLiteral("--verify"), QStringLiteral("--quiet"),
                   QStringLiteral("refs/heads/%1").arg(task.branch)});
    if (!process.waitForFinished(15000) || process.exitStatus() != QProcess::NormalExit)
        return std::nullopt;
    // 0: there; 1: git answered and there is no such branch; anything else: git failed.
    if (process.exitCode() == 0 || process.exitCode() == 1)
        return process.exitCode() == 0;
    return std::nullopt;
}

std::optional<teams::TaskDiff> taskDiff(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    const QString directory = task.worktree.isEmpty() ? team.repository : task.worktree;
    // T-38: a branch still at its base has nothing to show; the review reads the work where
    // the hand to review named it, never another commit the worktree has checked out.
    // A deleted branch has nothing to show either.
    if (const QString tip = taskCommit(team, task);
        (!tip.isEmpty() && tip == task.baseCommit) ||
        (tip.isEmpty() && branchExists(team, task) == std::optional<bool>(false)))
        return teams::TaskDiff{.diff = {}, .files = {}, .outsideBranch = true};
    // Freeze both sides so the patch and file list use the same merge base, even if a
    // fetch or another Git client moves a ref while we are reading them.
    QString base = task.baseCommit;
    if (!team.integrationBranch.isEmpty()) {
        const auto remote = output(
            directory, {"rev-parse", "--verify", "--quiet", remoteIntegration(team) + "^{commit}"});
        base = remote ? remote->trimmed() : QStringLiteral("refs/heads/") + team.integrationBranch;
    }
    const QString reviewed =
        task.headCommit.isEmpty() ? QStringLiteral("refs/heads/") + task.branch : task.headCommit;
    const auto head = output(directory, {"rev-parse", "--verify", "--end-of-options", reviewed});
    if (!head)
        return std::nullopt;
    const auto mergeBase = output(directory, {"merge-base", "--", base, head->trimmed()});
    if (!mergeBase)
        return std::nullopt;
    const QString range = QStringLiteral("%1..%2").arg(mergeBase->trimmed(), head->trimmed());
    const auto diff = inspect(directory, {QStringLiteral("diff"), QStringLiteral("--no-color"),
                                          QStringLiteral("--no-ext-diff"),
                                          QStringLiteral("--end-of-options"), range});
    const auto names =
        inspect(directory, {QStringLiteral("diff"), QStringLiteral("--name-only"),
                            QStringLiteral("-z"), QStringLiteral("--end-of-options"), range});
    if (!diff || !names)
        return std::nullopt;
    return teams::TaskDiff{.diff = *diff,
                           .files = names->split(QChar(u'\0'), Qt::SkipEmptyParts),
                           .outsideBranch = false};
}

teams::RepositoryCheck checkRepository(const QString& path, const QString& integrationBranch) {
    const auto refuse = [](const QString& error) {
        return teams::RepositoryCheck{.repository = {}, .error = error};
    };
    if (!QDir::isAbsolutePath(path))
        return refuse(QStringLiteral("Give the repository's full path, not %1.").arg(path));
    const QFileInfo folder(QDir::cleanPath(path));
    if (!folder.isDir())
        return refuse(QStringLiteral("%1 is not a folder on this computer.").arg(path));
    const QString canonical = folder.canonicalFilePath();
    const QString main = repositoryOf(canonical);
    if (main.isEmpty())
        return refuse(QStringLiteral("%1 is not a Git repository.").arg(path));
    if (main != canonical)
        return refuse(QStringLiteral("%1 is inside the repository %2 or is one of its worktrees. "
                                     "Choose its main checkout, %2.")
                          .arg(path, main));
    if (integrationBranch.isEmpty())
        return {.repository = main, .error = {}};
    if (!output(main,
                {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin")}))
        return refuse(QStringLiteral("%1 has no remote named origin.").arg(main));
    if (!output(main, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                       QStringLiteral("--quiet"), QStringLiteral("--end-of-options"),
                       QStringLiteral("refs/remotes/origin/%1^{commit}").arg(integrationBranch)}))
        return refuse(QStringLiteral("origin has no branch %1 in %2. Fetch it (git fetch origin "
                                     "%1) or name another integration branch.")
                          .arg(integrationBranch, main));
    return {.repository = main, .error = {}};
}

std::optional<bool> branchTaken(const QString& repository, const QString& branch) {
    if (repository.isEmpty() || branch.isEmpty())
        return std::nullopt;
    // One listing answers both the name and the folder clash git would refuse (`feat` against
    // `feat/x-t1`).
    const auto names = branchNames(repository);
    if (!names)
        return std::nullopt;
    return teams::branch_names::clashesWithAny(branch, *names);
}

std::optional<QSet<QString>> branchNames(const QString& repository) {
    if (repository.isEmpty())
        return std::nullopt;
    const auto listed =
        output(repository, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname)"),
                            QStringLiteral("refs/heads/"), QStringLiteral("refs/remotes/origin/")});
    if (!listed)
        return std::nullopt;
    QSet<QString> names;
    for (const QString& ref : listed->split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        for (const QString prefix :
             {QStringLiteral("refs/heads/"), QStringLiteral("refs/remotes/origin/")})
            if (ref.startsWith(prefix))
                names.insert(ref.mid(prefix.size()));
    }
    return names;
}

QString taskIntegrationTip(const teams::Team& team, QString* ref) {
    const auto resolve = [&](const QString& candidate) {
        const auto commit = inspect(team.repository, {"rev-parse", "--verify", "--end-of-options",
                                                      candidate + "^{commit}"})
                                .value_or(QString{})
                                .trimmed();
        if (ref && !commit.isEmpty())
            *ref = candidate;
        return commit;
    };
    if (team.integrationBranch.isEmpty())
        return resolve("HEAD");
    const auto remote = resolve(remoteIntegration(team));
    return remote.isEmpty() ? resolve(team.integrationBranch) : remote;
}

// ADR 0114, open point 1: a worktree beside the repository, as the worktrees of ADR 0111 are,
// from the integration branch. T-93 (ADR 0123 §9): `<repository>-<type>-<slug>-t<n>` on
// `<type>/<slug>-t<n>`; a task from before keeps `<repository>-team-<id>-t-<n>` on
// `team/<id>/t-<n>`.
teams::WorktreeAnswer createWorktree(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    const QFileInfo source(team.repository);
    const QString root = source.canonicalFilePath();
    if (!source.isAbsolute() || !source.isDir() || root.isEmpty() || repositoryOf(root) != root)
        return {.worktree = std::nullopt,
                .error = QStringLiteral("An existing main repository checkout is required.")};
    QString baseRef;
    QString base = teams::TeamCoordinator::sddTaskCheckoutBase(whole, task);
    const auto approved = teams::TeamCoordinator::sddTaskRevision(whole, task);
    if (base.isEmpty()) {
        base = taskIntegrationTip(team, &baseRef);
        if (base.isEmpty())
            return {.error = QStringLiteral("The integration branch %1 does not exist in %2.")
                                 .arg(team.integrationBranch.isEmpty() ? QStringLiteral("HEAD")
                                                                       : team.integrationBranch,
                                      team.repository)};
        if (!approved.isEmpty()) {
            if (isAncestor(root, base, approved) == std::optional(true)) {
                base = approved;
                baseRef = approved;
            } else if (isAncestor(root, approved, base) != std::optional(true))
                return {.error = QStringLiteral(
                            "The task base does not contain the approved spec snapshot.")};
        }
    } else if (isAncestor(root, approved, base) != std::optional(true)) {
        return {.error = QStringLiteral("The verified task checkout commit is unavailable.")};
    }
    const QString branch = teams::branch_names::plannedBranch(team.id, task);
    const QFileInfo repository(root);
    const QString name =
        teams::branch_names::plannedWorktreeName(repository.fileName(), team.id, task);
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) ||
        name.contains(QChar(u'\0')))
        return {.worktree = std::nullopt, .error = QStringLiteral("Invalid worktree name.")};
    const QString path = repository.dir().filePath(name);
    const QFileInfo destination(path);
    if (destination.exists() || destination.isSymLink())
        return {.worktree = std::nullopt,
                .error = QStringLiteral("The worktree path %1 already exists.").arg(path)};
    // Made since the task was named: the leader renames it (team_task_update branch_slug).
    const auto taken = branchTaken(root, branch);
    if (!taken)
        return {.worktree = std::nullopt,
                .error = QStringLiteral("Existing Git branches could not be checked.")};
    if (*taken)
        return {.worktree = std::nullopt,
                .error = QStringLiteral("The branch %1 already exists in %2: rename the task's "
                                        "branch with team_task_update (branch_slug).")
                             .arg(branch, team.repository)};
    if (!output(root, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"),
                       branch, QStringLiteral("--"), path, base}))
        return {
            .worktree = std::nullopt,
            .error =
                QStringLiteral("git could not create the worktree %1 on %2.").arg(path, branch)};
    // The branch the worktree starts from, which its setup is read from (setup::baseRefs). One
    // that starts from a detached HEAD has none.
    const QString ref =
        output(root, {QStringLiteral("rev-parse"), QStringLiteral("--symbolic-full-name"), baseRef})
            .value_or(QString{})
            .trimmed();
    if (ref.startsWith(QStringLiteral("refs/heads/")) ||
        ref.startsWith(QStringLiteral("refs/remotes/")))
        (void)output(root, {QStringLiteral("config"), QStringLiteral("--local"),
                            QStringLiteral("branch.%1.faifocode-base").arg(branch), ref});
    return {.worktree = teams::TaskWorktree{.branch = branch,
                                            .worktree = QFileInfo(path).canonicalFilePath(),
                                            .baseCommit = base,
                                            .repository = root,
                                            .integrationBranch = team.integrationBranch},
            .error = {}};
}

std::optional<bool> hasUncommittedWork(const QString& worktree) {
    const auto status = inspect(worktree, {QStringLiteral("status"), QStringLiteral("--porcelain")},
                                git_inspection::Filters::KeptForCleanCheck);
    if (!status)
        return std::nullopt;
    return !status->trimmed().isEmpty();
}

std::optional<QString> completionOrigin(const QString& repository) {
    if (repository.isEmpty())
        return QString{};
    QProcess process;
    auto environment = tool_locations::processEnvironment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    process.setProcessEnvironment(environment);
    process.start(QStringLiteral("git"),
                  {QStringLiteral("--no-replace-objects"), QStringLiteral("-C"), repository,
                   QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin")});
    if (!process.waitForStarted(1000) || !process.waitForFinished(1000)) {
        process.kill(); // Only this bounded, read-only child; never a runtime or peer.
        process.waitForFinished(1000);
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit)
        return std::nullopt;
    // 0: there; 2: git read the repository and it has no such remote; anything else, as for a
    // repository whose disk is away: git failed, which says nothing about the origin.
    if (process.exitCode() == 2)
        return QString{};
    if (process.exitCode() != 0)
        return std::nullopt;
    const QByteArray output = process.readAllStandardOutput();
    if (output.size() > 4096)
        return QString{};
    return teams::completion::repositoryId(QString::fromUtf8(output).trimmed());
}

std::optional<QString> ownHead(const teams::Team& whole, const teams::Task& task) {
    // T-90: the task's repository and integration branch, when it has its own.
    const teams::Team team = teams::taskScope(whole, task);
    // A deleted or never made branch has no work of its own; only a git that cannot answer
    // is not known, and the caller says to try again.
    const auto exists = branchExists(team, task);
    if (!exists)
        return std::nullopt;
    if (!*exists)
        return QString{};
    const auto tip =
        output(team.repository, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                 QStringLiteral("--end-of-options"),
                                 QStringLiteral("refs/heads/%1^{commit}").arg(task.branch)});
    if (!tip || tip->trimmed().isEmpty())
        return std::nullopt;
    const QString head = tip->trimmed();
    // T-38: a branch still at its base has no work of its own.
    if (head == task.baseCommit)
        return QString{};
    // Moved to a commit that does not come after its base, as another task's.
    if (!task.baseCommit.isEmpty()) {
        const auto after = isAncestor(team.repository, task.baseCommit, head);
        if (!after)
            return std::nullopt;
        if (!*after)
            return QString{};
    }
    // Already in the integration branch: nothing on it is the task's to hand in.
    if (!team.integrationBranch.isEmpty()) {
        const auto contained = isAncestor(team.repository, head, team.integrationBranch);
        if (!contained)
            return std::nullopt;
        if (*contained)
            return QString{};
    }
    return head;
}

teams::HandoffFacts handoff(const teams::Team& team, const teams::Task& task) {
    const auto head = ownHead(team, task);
    return {.worktree = task.worktree,
            .branch = task.branch,
            .dirty = hasUncommittedWork(task.worktree),
            .head = head.value_or(QString{}),
            .headRead = head.has_value()};
}

QHash<QString, teams::TaskFacts> facts(const teams::Team& team, const QList<teams::Task>& tasks,
                                       const teams::TaskQuestion question) {
    QHash<QString, teams::TaskFacts> answers;
    // T-90: each repository and integration branch the tasks work in is fetched once.
    QSet<QString> fetched;
    for (const teams::Task& task : tasks) {
        const teams::Team scope = teams::taskScope(team, task);
        if (question == teams::TaskQuestion::Merge && !scope.integrationBranch.isEmpty()) {
            const QString key = scope.repository + u'\n' + scope.integrationBranch;
            if (!fetched.contains(key)) {
                fetched.insert(key);
                refreshMergeObservation(scope);
            }
        }
        answers.insert(task.id, teams::TaskFacts{.head = taskCommit(scope, task),
                                                 .merged = isMerged(scope, task)});
    }
    return answers;
}

} // namespace faifocode::daemon::team_git
