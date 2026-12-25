#include "runtime/TeamPlanningPullRequest.h"

#include "ProcessEnvironment.h"
#include "runtime/TeamGit.h"
#include "teams/TeamCompletionPolicy.h"

#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace faifocode::daemon::team_git {
namespace {

using teams::planning::PullRequest;
namespace completion = teams::completion;

struct Repository final {
    QString host;
    QString owner;
    QString name;

    QString path() const { return QStringLiteral("repos/%1/%2/pulls").arg(owner, name); }
    QString origin() const { return QStringLiteral("https://%1/%2/%3").arg(host, owner, name); }
};

PullRequest failure(const QString& error) { return {.error = error}; }

std::optional<Repository> pinnedOrigin(const teams::Team& team,
                                       const teams::planning::Round& round) {
    auto origin =
        output(team.repository, {"remote", "get-url", "origin"}).value_or(QString{}).trimmed();
    const auto push = output(team.repository, {"remote", "get-url", "--push", "--all", "origin"})
                          .value_or(QString{})
                          .trimmed();
    if (round.repositoryId.isEmpty() || completion::repositoryId(origin) != round.repositoryId ||
        completion::repositoryId(push) != round.repositoryId || push.contains(u'\n'))
        return std::nullopt;
    if (origin.startsWith("git@") && !origin.contains("://"))
        origin = QStringLiteral("ssh://") + origin.replace(u':', u'/');
    const QUrl url(origin);
    if (!url.password().isEmpty())
        return std::nullopt;
    const auto parts = url.path().split(u'/', Qt::SkipEmptyParts);
    if (parts.size() != 2)
        return std::nullopt;
    auto name = parts.at(1);
    if (name.endsWith(".git"))
        name.chop(4);
    return Repository{url.host(), parts.at(0), name};
}

QString number(const Repository& repo, const QString& link) {
    const auto expected = repo.origin() + QStringLiteral("/pull/");
    if (!link.startsWith(expected, Qt::CaseInsensitive))
        return {};
    const auto suffix = link.mid(expected.size());
    static const QRegularExpression digits(QStringLiteral("\\A[1-9][0-9]{0,15}\\z"));
    return digits.match(suffix).hasMatch() ? suffix : QString{};
}

std::optional<QJsonDocument> api(const Repository& repo, const QString& method,
                                 const QString& endpoint, const QStringList& parameters = {}) {
    auto executable = QStandardPaths::findExecutable(QStringLiteral("gh"));
    if (executable.isEmpty())
        executable = QStandardPaths::findExecutable(
            QStringLiteral("gh"), {"/opt/homebrew/bin", "/usr/local/bin", "/usr/bin"});
    if (executable.isEmpty())
        return std::nullopt;
    auto environment = tool_locations::processEnvironment();
    environment.remove(QStringLiteral("GH_REPO"));
    environment.insert(QStringLiteral("GH_PROMPT_DISABLED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GH_NO_UPDATE_NOTIFIER"), QStringLiteral("1"));
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(executable,
                  QStringList{"api", "--hostname", repo.host, "--method", method, endpoint} +
                      parameters);
    if (!process.waitForFinished(20000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return std::nullopt;
    const auto bytes = process.readAllStandardOutput();
    if (bytes.size() > 512 * 1024)
        return std::nullopt;
    const auto document = QJsonDocument::fromJson(bytes);
    return document.isNull() ? std::nullopt : std::optional(document);
}

PullRequest facts(const Repository& repo, const QJsonObject& json) {
    auto fact = pullRequestFromApi(repo.host, json);
    return number(repo, fact.url).isEmpty()
               ? failure(
                     QStringLiteral("The host did not return the pinned Planning pull request."))
               : fact;
}

PullRequest read(const Repository& repo, const QString& pr) {
    const auto id = number(repo, pr);
    if (id.isEmpty())
        return failure(
            QStringLiteral("The Planning pull request is outside the pinned repository."));
    const auto answer = api(repo, "GET", repo.path() + '/' + id);
    return answer && answer->isObject()
               ? facts(repo, answer->object())
               : failure(QStringLiteral("Could not read the Planning pull request."));
}

} // namespace

PullRequest pullRequestFromApi(const QString& host, const QJsonObject& json) {
    const auto base = json.value("base").toObject();
    const auto head = json.value("head").toObject();
    const auto repositoryId = [&host](const QJsonObject& side) {
        const auto slug = side.value("repo").toObject().value("full_name").toString();
        return completion::repositoryId(QStringLiteral("https://%1/%2").arg(host, slug));
    };
    const bool merged = json.value("merged").isBool() && json.value("merged").toBool();
    return {.url = json.value("html_url").toString(),
            .repositoryId = repositoryId(base),
            .headRepositoryId = repositoryId(head),
            .baseBranch = base.value("ref").toString(),
            .headBranch = head.value("ref").toString(),
            .head = head.value("sha").toString(),
            .state = merged ? QStringLiteral("merged") : json.value("state").toString(),
            .mergeCommit = merged ? json.value("merge_commit_sha").toString() : QString{}};
}

PullRequest publishPlanningPullRequest(const teams::Team& team,
                                       const teams::planning::Round& round) {
    const auto repo = pinnedOrigin(team, round);
    const auto artifact = planningArtifact(team, round);
    if (!repo || artifact.commit.isEmpty() || artifact.commit != round.commit)
        return failure(
            QStringLiteral("The repository or Planning commit changed before publication."));
    const auto branch = round.branch(team.id);
    if (!output(round.worktree,
                {"--no-replace-objects", "push", "--no-verify", "--no-mirror", "--no-follow-tags",
                 "--recurse-submodules=no", "origin", round.commit + ":refs/heads/" + branch}))
        return failure(
            QStringLiteral("Could not publish the exact Planning head. Try again online."));
    if (!round.pullRequest.isEmpty())
        return read(*repo, round.pullRequest);
    const auto found = api(*repo, "GET", repo->path(),
                           {"-f", "state=open", "-f", "head=" + repo->owner + ':' + branch, "-f",
                            "base=" + round.integrationBranch, "-f", "per_page=2"});
    if (!found || !found->isArray() || found->array().size() > 1)
        return failure(QStringLiteral("Could not identify the open pull request for this round."));
    if (!found->array().isEmpty())
        return facts(*repo, found->array().first().toObject());
    const auto opened =
        api(*repo, "POST", repo->path(),
            {"-f", "title=Plan team work (round " + QString::number(round.number) + ')', "-f",
             "head=" + branch, "-f", "base=" + round.integrationBranch, "-f",
             "body=Planning artifact: `" + round.path() + "`."});
    return opened && opened->isObject()
               ? facts(*repo, opened->object())
               : failure(QStringLiteral("Could not open the Planning pull request. Retry."));
}

PullRequest readPlanningMergePreflight(const teams::Team& team,
                                       const teams::planning::Round& round) {
    const auto repo = pinnedOrigin(team, round);
    if (!repo || !teams::planning::approved(round))
        return failure(QStringLiteral("The Planning origin or approval changed."));
    if (round.pullRequest.isEmpty())
        return publishPlanningPullRequest(team, round);
    const auto current = read(*repo, round.pullRequest);
    // A revised draft may reuse the round's open PR after the owner locks it again.
    if (round.mergeBlock.isEmpty() && current.state == "open" && current.head != round.commit &&
        current.baseBranch == round.integrationBranch &&
        teams::planning::matchesPullRequest(round, team.id, current))
        return publishPlanningPullRequest(team, round);
    return current;
}

PullRequest submitPlanningMerge(const teams::Team& team, const teams::planning::Round& round,
                                const PullRequest& verified) {
    if (!teams::planning::matches(round, team.id, verified) || verified.state != "open")
        return verified;
    const auto repo = pinnedOrigin(team, round);
    if (!repo || !teams::planning::approved(round))
        return failure(QStringLiteral("The Planning origin or approval changed."));
    // The worker may have queued behind other Git operations after local authorization.
    const auto current = read(*repo, round.pullRequest);
    if (!teams::planning::matches(round, team.id, current) || current.state != "open")
        return current;
    // GitHub fences the head, not the base. The second read detects a visible target change,
    // but neither read prevents a retarget between them or undoes an incorrect host merge.
    const auto id = number(*repo, round.pullRequest);
    const auto receipt =
        api(*repo, "PUT", repo->path() + '/' + id + "/merge", {"-f", "sha=" + round.commit});
    auto after = read(*repo, round.pullRequest);
    after.mergeRequested = true;
    if (after.state != "merged") {
        after.error =
            receipt && receipt->object().value("merged").toBool()
                ? QStringLiteral("The host reported a merge, but the fresh PR read did not confirm "
                                 "it. Check the PR before retrying.")
                : QStringLiteral("The merge request did not produce a verified merge. Check the "
                                 "PR and retry.");
    }
    return after;
}

} // namespace faifocode::daemon::team_git
