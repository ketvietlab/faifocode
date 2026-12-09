#include "runtime/TeamGit.h"

#include <QRegularExpression>

namespace faifocode::daemon::team_git {
namespace {

constexpr qsizetype maximumPlanBytes = 64 * 1024;

bool objectId(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    return pattern.match(value).hasMatch();
}

PlanningArtifact failure(const QString& message) { return {.error = message}; }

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
    if (!objectId(commit) || commit == round.baseCommit ||
        !output(round.worktree,
                {"--no-replace-objects", "merge-base", "--is-ancestor", round.baseCommit, commit}))
        return failure(QStringLiteral("Commit the Planning artifact on the registered base."));
    const QString path = round.path();
    const auto delta =
        output(round.worktree, {"--no-replace-objects", "diff-tree", "-r", "--no-commit-id",
                                "--no-ext-diff", "--no-renames", "--ignore-submodules=none",
                                "--name-only", "-z", round.baseCommit, commit, "--"});
    if (!delta || *delta != path + QChar::Null)
        return failure(
            QStringLiteral("The Planning branch may change only its Markdown artifact."));
    const auto blob =
        output(round.worktree, {"--no-replace-objects", "ls-tree", "-r", "-z", commit, "--", path});
    const QString treeRow = blob.value_or(QString{});
    const QString prefix = QStringLiteral("100644 blob ");
    const auto tab = treeRow.indexOf(u'\t');
    const auto oid = treeRow.mid(prefix.size(), tab - prefix.size());
    if (!treeRow.startsWith(prefix) || !objectId(oid) || treeRow.mid(tab + 1) != path + QChar::Null)
        return failure(QStringLiteral("The Planning artifact must be a regular Markdown file."));
    bool sizeOk = false;
    const auto size = output(round.worktree, {"--no-replace-objects", "cat-file", "-s", oid})
                          .value_or(QString{})
                          .trimmed()
                          .toLongLong(&sizeOk);
    if (!sizeOk || size <= 0 || size > maximumPlanBytes)
        return failure(QStringLiteral("Supply nonempty Planning Markdown no longer than 64 KiB."));
    const auto data = output(round.worktree, {"--no-replace-objects", "cat-file", "blob", oid});
    if (!data || data->toUtf8().size() != size)
        return failure(QStringLiteral("The Planning Markdown could not be read as UTF-8."));
    if (const auto error = planningMarkdownError(*data); !error.isEmpty())
        return failure(error);
    return {.commit = commit};
}

} // namespace faifocode::daemon::team_git
