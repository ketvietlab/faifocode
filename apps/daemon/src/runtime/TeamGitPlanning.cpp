#include "runtime/TeamGit.h"
#include "runtime/WorktreeAddition.h"

#include "ProcessEnvironment.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace faifocode::daemon::team_git {
namespace {

constexpr qsizetype maximumPlanBytes = 64 * 1024;

bool objectId(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    return pattern.match(value).hasMatch();
}

PlanningArtifact failure(const QString& message) { return {.error = message}; }

QString singleParent(const QString& worktree, const QString& commit) {
    // Read the object's own headers. A local graft must not hide a parent that push will send.
    const auto raw = output(worktree, {"--no-replace-objects", "cat-file", "commit", commit});
    if (!raw)
        return {};
    const auto separator = raw->indexOf(QStringLiteral("\n\n"));
    if (separator < 0)
        return {};
    QString parent;
    for (const auto& line : raw->left(separator).split(u'\n')) {
        if (!line.startsWith(QStringLiteral("parent ")))
            continue;
        const auto oid = line.mid(7);
        if (!parent.isEmpty() || !objectId(oid))
            return {};
        parent = oid;
    }
    return parent;
}

// The temporary index limits the new commit to an explicit blob, without reading filters,
// staging the user's changes, or opening a caller-selected worktree path for writing.
std::optional<QString> planningGit(const QString& path, const QString& scratch,
                                   const QStringList& command, const QByteArray& input = {},
                                   const bool isolatedIndex = true) {
    auto env = tool_locations::processEnvironment();
    for (const auto& name : env.keys())
        if (name.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            env.remove(name);
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    if (isolatedIndex)
        env.insert(QStringLiteral("GIT_INDEX_FILE"), QDir(scratch).filePath("index"));
    QProcess process;
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(path);
    process.start(QStringLiteral("git"),
                  QStringList{"--no-replace-objects", "-c", "core.hooksPath=" + scratch, "-c",
                              "commit.gpgSign=false", "-c", "user.name=FaifoCode Planning", "-c",
                              "user.email=planning@users.noreply.github.com"} +
                      command);
    if (!process.waitForStarted(2000))
        return std::nullopt;
    if (!input.isEmpty() && process.write(input) != input.size())
        return std::nullopt;
    process.closeWriteChannel();
    if (!process.waitForFinished(10000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return std::nullopt;
    return QString::fromUtf8(process.readAllStandardOutput());
}

bool plainPath(const QString& root, const QString& path) {
    const auto pieces = path.split(u'/');
    QDir parent(root);
    for (qsizetype index = 0; index < pieces.size(); ++index) {
        const auto& piece = pieces.at(index);
        if (piece.isEmpty() || piece == "." || piece == "..")
            return false;
        const QFileInfo entry(parent.filePath(piece));
        if (entry.isSymLink() || entry.isJunction() ||
            (entry.exists() && !(index + 1 == pieces.size() ? entry.isFile() : entry.isDir())))
            return false;
        parent = QDir(entry.absoluteFilePath());
    }
    return true;
}

} // namespace

QString planningMarkdownError(const QString& markdown) {
    if (markdown.trimmed().isEmpty() || markdown.toUtf8().size() > maximumPlanBytes)
        return QStringLiteral("Supply nonempty Planning Markdown no longer than 64 KiB.");
    for (const QChar character : markdown) {
        if (character == QChar::ReplacementCharacter ||
            (character.category() == QChar::Other_Control && character != u'\n' &&
             character != u'\t' && character != u'\r'))
            return QStringLiteral("Planning Markdown must be UTF-8 text.");
    }
    static const QRegularExpression sensitive(
        QStringLiteral(
            R"(/(?:Users|home|Volumes|private/var)/|[A-Z]:[\\/]Users[\\/]|)"
            R"(\b(?:gh[pousr]_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,}|sk-(?:proj-)?[A-Za-z0-9_-]{20,})\b|)"
            R"(-----BEGIN [A-Z ]*PRIVATE KEY-----|[\w+.-]+://[^/\s]+:[^/\s]+@|)"
            R"(^#{1,6}[ \t]+(?:conversation|user|provider|agent) transcript\b|)"
            R"(^\*\*(?:You|User|Codex|Claude|Cursor|Assistant):\*\*)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    if (sensitive.match(markdown).hasMatch())
        return QStringLiteral("Remove credentials, machine-specific paths and transcript excerpts "
                              "from the Planning artifact.");
    return {};
}

PlanningArtifact planningArtifact(const teams::Team& team, const teams::planning::Round& round) {
    if (!isPlanningCheckout(team, round, round.worktree) || !objectId(round.baseCommit))
        return failure(QStringLiteral("The Planning checkout is not registered for this round."));
    const auto head =
        output(round.worktree, {"--no-replace-objects", "rev-parse", "--verify", "HEAD"});
    const QString commit = head.value_or(QString{}).trimmed();
    if (!objectId(commit) || commit == round.baseCommit)
        return failure(QStringLiteral("Commit the Planning artifact on the registered base."));
    const QString path = round.path();
    // Publication sends the whole reachable history, not just the final tree.
    for (auto child = commit; child != round.baseCommit;) {
        const auto parent = singleParent(round.worktree, child);
        if (parent.isEmpty())
            return failure(QStringLiteral("Planning commits must form a single-parent chain."));
        const auto delta =
            output(round.worktree, {"--no-replace-objects", "diff-tree", "-r", "--no-commit-id",
                                    "--no-ext-diff", "--no-renames", "--ignore-submodules=none",
                                    "--name-only", "-z", parent, child, "--"});
        if (!delta || *delta != path + QChar::Null)
            return failure(
                QStringLiteral("Each Planning commit may change only its Markdown artifact."));
        if (!readPlanningMarkdown(round.worktree, round, child))
            return failure(
                QStringLiteral("Each plan revision must be a clean, regular UTF-8 artifact."));
        child = parent;
    }
    return {.commit = commit};
}

std::optional<QString> readPlanningMarkdown(const QString& repository,
                                            const teams::planning::Round& round,
                                            const QString& commit) {
    if (!objectId(commit))
        return std::nullopt;
    const auto path = round.path();
    const auto blob = output(repository, {"--no-replace-objects", "ls-tree", "--full-tree", "-r",
                                          "-z", commit, "--", path});
    const QString treeRow = blob.value_or(QString{});
    const QString prefix = QStringLiteral("100644 blob ");
    const auto tab = treeRow.indexOf(u'\t');
    const auto oid = treeRow.mid(prefix.size(), tab - prefix.size());
    if (!treeRow.startsWith(prefix) || !objectId(oid) || treeRow.mid(tab + 1) != path + QChar::Null)
        return std::nullopt;
    bool sizeOk = false;
    const auto size = output(repository, {"--no-replace-objects", "cat-file", "-s", oid})
                          .value_or(QString{})
                          .trimmed()
                          .toLongLong(&sizeOk);
    if (!sizeOk || size <= 0 || size > maximumPlanBytes)
        return std::nullopt;
    const auto data = output(repository, {"--no-replace-objects", "cat-file", "blob", oid});
    if (!data || data->toUtf8().size() != size)
        return std::nullopt;
    return planningMarkdownError(*data).isEmpty() ? data : std::nullopt;
}

PlanningArtifact writePlanningArtifact(const teams::Team& team, const teams::planning::Round& round,
                                       const QString& markdown) {
    if (const auto error = planningMarkdownError(markdown); !error.isEmpty())
        return failure(error);
    const auto& worktree = round.worktree;
    const auto path = round.path();
    if (!isPlanningCheckout(team, round, worktree) || !plainPath(worktree, path))
        return failure(QStringLiteral("The registered Planning artifact path is not safe."));
    const auto status = inspect(
        worktree, {"status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none"},
        git_inspection::Filters::KeptForCleanCheck);
    if (!status || !status->isEmpty())
        return failure(
            QStringLiteral("The Planning checkout is not clean. Existing work was kept."));
    const auto head = output(worktree, {"--no-replace-objects", "rev-parse", "--verify", "HEAD"})
                          .value_or(QString{})
                          .trimmed();
    const auto expected = round.commit.isEmpty() ? round.baseCommit : round.commit;
    if (!objectId(head) || !objectId(expected))
        return failure(QStringLiteral("The Planning checkout has no verified base or head."));
    if (head != expected) {
        // An interrupted write may already have produced the desired, single-file child commit.
        const auto parent = singleParent(worktree, head);
        const auto data = inspect(worktree, {"--no-replace-objects", "show", head + ':' + path});
        if (parent == expected && data && *data == markdown &&
            planningArtifact(team, round).commit == head)
            return {.commit = head};
        return failure(QStringLiteral("The Planning head changed. Existing work was kept."));
    }
    if (head != round.baseCommit && planningArtifact(team, round).commit != head)
        return failure(
            QStringLiteral("The existing Planning commit no longer matches its artifact."));
    QTemporaryDir scratch;
    if (!scratch.isValid())
        return failure(QStringLiteral("Could not create a temporary Planning Git index."));
    const RepositoryWrite write(worktree);
    const auto git = [&](const QStringList& command, const QByteArray& data = {}) {
        return planningGit(worktree, scratch.path(), command, data);
    };
    const auto blob = git({"hash-object", "-w", "--stdin", "--no-filters"}, markdown.toUtf8())
                          .value_or(QString{})
                          .trimmed();
    if (!objectId(blob) || !git({"read-tree", head}) ||
        !git({"update-index", "--add", "--cacheinfo", "100644," + blob + ',' + path}))
        return failure(QStringLiteral("Git could not prepare the Planning artifact index."));
    const auto tree = git({"write-tree"}).value_or(QString{}).trimmed();
    const auto oldTree =
        git({"rev-parse", "--verify", head + "^{tree}"}).value_or(QString{}).trimmed();
    if (!objectId(tree) || !objectId(oldTree))
        return failure(QStringLiteral("Git could not prepare the Planning artifact tree."));
    if (tree == oldTree)
        return {.commit = head};
    const auto commit =
        git({"commit-tree", tree, "-p", head, "-m", "Update team Planning artifact"})
            .value_or(QString{})
            .trimmed();
    if (!objectId(commit) || !isPlanningCheckout(team, round, worktree) ||
        !plainPath(worktree, path) ||
        output(worktree, {"rev-parse", "--verify", "HEAD"}).value_or(QString{}).trimmed() != head ||
        !planningGit(worktree, scratch.path(),
                     {"merge", "--ff-only", "--no-autostash", "--no-overwrite-ignore", "--no-edit",
                      "--", commit},
                     {}, false))
        return failure(QStringLiteral("The Planning branch could not be advanced safely."));
    return planningArtifact(team, round);
}

} // namespace faifocode::daemon::team_git
