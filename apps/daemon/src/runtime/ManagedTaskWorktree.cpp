#include "runtime/ManagedTaskWorktree.h"
#include "runtime/TeamGit.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace faifocode::daemon::agent_worktree {
namespace {
std::optional<QString> git(const QString& directory, const QStringList& arguments) {
    auto answer = team_git::output(directory, arguments);
    if (answer)
        *answer = answer->trimmed();
    return answer;
}
} // namespace

QString slug(const QString& title) {
    static const QRegularExpression separators(QStringLiteral("[^a-z0-9]+"));
    auto text = title.toLower().replace(separators, QStringLiteral("-"));
    text = text.left(40);
    while (text.startsWith(QLatin1Char('-')))
        text.remove(0, 1);
    while (text.endsWith(QLatin1Char('-')))
        text.chop(1);
    return text.isEmpty() ? QStringLiteral("job") : text;
}

Created create(const QString& checkout, const QString& title, const QString& taskId) {
    const QString repository = team_git::repositoryOf(checkout);
    if (repository.isEmpty() || !QFileInfo(repository).isDir())
        return {.error = QStringLiteral("The job's directory is not in a Git repository.")};
    const auto base = git(checkout, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                     QStringLiteral("HEAD^{commit}")});
    if (!base || base->isEmpty())
        return {.error = QStringLiteral("The owner's checkout has no commit to branch from.")};
    const QString name = slug(title) + QLatin1Char('-') + taskId.left(8);
    const QString branch = QStringLiteral("agent/") + name;
    const QFileInfo root(repository);
    const QString path = root.dir().filePath(root.fileName() + QStringLiteral("-agent-") + name);
    const QFileInfo destination(path);
    if (destination.exists() || destination.isSymLink())
        return {.error = QStringLiteral("The worktree path %1 already exists.").arg(path)};
    const auto taken = team_git::branchTaken(repository, branch);
    if (!taken)
        return {.error = QStringLiteral("Existing Git branches could not be checked.")};
    if (*taken)
        return {.error = QStringLiteral("The branch %1 already exists.").arg(branch)};
    if (!git(repository, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"),
                          branch, QStringLiteral("--"), path, *base}))
        return {.error = QStringLiteral("git could not create the worktree %1.").arg(path)};
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return {.worktree = {{QStringLiteral("path"), canonical.isEmpty() ? path : canonical},
                         {QStringLiteral("branch"), branch},
                         {QStringLiteral("base_commit"), *base},
                         {QStringLiteral("repository"), repository}}};
}

Settled settle(const QJsonObject& worktree) {
    const QString path = worktree.value(QStringLiteral("path")).toString();
    const QString branch = worktree.value(QStringLiteral("branch")).toString();
    const QString base = worktree.value(QStringLiteral("base_commit")).toString();
    const QString repository = worktree.value(QStringLiteral("repository")).toString();
    if (path.isEmpty() || !QFileInfo(path).isDir())
        return {.removed = true};
    const auto head = git(path, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                 QStringLiteral("HEAD^{commit}")});
    const auto status = team_git::inspect(path,
                                          {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                           QStringLiteral("--untracked-files=all")},
                                          git_inspection::Filters::KeptForCleanCheck);
    const QJsonObject kept{{QStringLiteral("path"), path},
                           {QStringLiteral("branch"), branch},
                           {QStringLiteral("head_commit"), head.value_or(QString{})}};
    // Anything git cannot read is kept: removing it could lose work.
    if (!head || !status || !status->isEmpty() || *head != base || repository.isEmpty())
        return {.kept = kept};
    if (!git(repository,
             {QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--"), path}))
        return {.kept = kept};
    // The branch goes only while it still names the base: nothing was committed on it.
    const auto tip =
        git(repository, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                         QStringLiteral("--quiet"), QStringLiteral("refs/heads/") + branch});
    if (tip && *tip == base)
        (void)git(repository,
                  {QStringLiteral("branch"), QStringLiteral("-D"), QStringLiteral("--"), branch});
    return {.removed = true};
}

} // namespace faifocode::daemon::agent_worktree
