// SPDX-License-Identifier: MPL-2.0
// ADR 0118: finds the pull request of a task's branch, or says why none can be taken as it.
#include "runtime/TeamGit.h"
#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPlanningPullRequest.h"
#include "runtime/TeamPullRequests.h"
#include "teams/TeamCompletionPolicy.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace faifocode::daemon::team_pull_requests {
namespace {

using teams::planning::PullRequest;

HeadPlace headPlace(const Lookup& lookup, const QString& head) {
    static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-f]{40}\z)"));
    const QString tip =
        team_git::output(lookup.directory,
                         {"rev-parse", "--verify", "--quiet", "--end-of-options",
                          QStringLiteral("refs/heads/%1^{commit}").arg(lookup.branch)})
            .value_or(QString{})
            .trimmed();
    if (tip.isEmpty() || !sha.match(head).hasMatch())
        return HeadPlace::Unknown;
    if (head == tip)
        return HeadPlace::OnBranch;
    // Behind the branch: commits that are not pushed yet. Ahead of it: commits made elsewhere,
    // as when the host brought the branch up to date.
    const auto behind = team_git::isAncestor(lookup.directory, head, tip);
    const auto ahead = team_git::isAncestor(lookup.directory, tip, head);
    if (behind.value_or(false) || ahead.value_or(false))
        return HeadPlace::OnBranch;
    return behind && ahead ? HeadPlace::Elsewhere : HeadPlace::Unknown;
}

// Why this one is not linked; empty when it is the branch's pull request.
QString problemOf(const Lookup& lookup, const QString& repositoryId, const PullRequest& found,
                  const std::function<HeadPlace(const QString& head)>& place) {
    if (!teams::planning::fromBranch(found, repositoryId, lookup.branch))
        return QStringLiteral("%1 is not described as a pull request of this repository's origin. "
                              "If the repository was renamed or moved, update the origin URL.")
            .arg(found.url);
    if (lookup.integration.isEmpty() || found.baseBranch != lookup.integration)
        return QStringLiteral("%1 goes into %2, not into %3. Change its base branch.")
            .arg(found.url, found.baseBranch, lookup.integration);
    switch (place(found.head)) {
    case HeadPlace::OnBranch:
        return {};
    case HeadPlace::Elsewhere:
        return QStringLiteral("%1 has commits that are not those of branch %2 here. Push the "
                              "branch, or close the pull request if it is from other work.")
            .arg(found.url, lookup.branch);
    case HeadPlace::Unknown:
        break;
    }
    return QStringLiteral("The commit of %1 is not in this repository, so it could not be compared "
                          "with branch %2. Fetch it with git fetch.")
        .arg(found.url, lookup.branch);
}

} // namespace

teams::PullRequestLink pickLink(const Lookup& lookup, const QString& repositoryId,
                                const QList<PullRequest>& found,
                                const std::function<HeadPlace(const QString& head)>& place) {
    teams::PullRequestLink link{.branch = lookup.branch, .integration = lookup.integration};
    QStringList matching;
    QStringList problems;
    for (const PullRequest& entry : found) {
        if (entry.state != QStringLiteral("open") || entry.headBranch != lookup.branch)
            continue;
        // Anyone can open one from a fork whose branch has the same name.
        if (entry.repositoryId == repositoryId && !entry.headRepositoryId.isEmpty() &&
            entry.headRepositoryId != repositoryId)
            continue;
        if (const QString problem = problemOf(lookup, repositoryId, entry, place);
            !problem.isEmpty())
            problems.append(problem);
        else
            matching.append(entry.url);
    }
    // In one order, so the same reason is the same text at each check.
    matching.sort();
    problems.sort();
    if (matching.size() == 1)
        link.url = matching.first();
    else if (!matching.isEmpty())
        link.problem = QStringLiteral("More than one open pull request is from branch %1 into %2: "
                                      "%3. Close those that are not needed.")
                           .arg(lookup.branch, lookup.integration, matching.join(", "));
    else
        link.problem = problems.join(u' ');
    return link;
}

QHash<QString, teams::PullRequestLink> findLinks(const QList<Lookup>& lookups,
                                                 const QString& program, const Limits limits,
                                                 const std::atomic_bool* cancelled) {
    QHash<QString, teams::PullRequestLink> links;
    const QString tool = program.isEmpty() ? findGh() : program;
    if (tool.isEmpty())
        return links;
    QHash<QString, QJsonObject> origins;
    QElapsedTimer clock;
    clock.start();
    for (const Lookup& lookup : lookups) {
        const qint64 left = limits.batchMs - clock.elapsed();
        if (left <= 0 || (cancelled && cancelled->load()))
            break;
        if (lookup.branch.isEmpty())
            continue;
        if (!origins.contains(lookup.directory))
            origins.insert(lookup.directory, pinnedRepository(lookup.directory));
        const QJsonObject origin = origins.value(lookup.directory);
        const QString host = origin.value("host").toString();
        const QString slug = origin.value("repository").toString();
        if (slug.isEmpty())
            continue;
        // The host matches the owner of the branch too, so a fork's pull requests do not fill
        // the answer.
        const QString head = slug.section(u'/', 0, 0) + u':' + lookup.branch;
        const int limit = static_cast<int>(std::min<qint64>(limits.requestMs, left));
        QElapsedTimer request;
        request.start();
        const QJsonDocument answer =
            readGitHub(tool, host,
                       QStringLiteral("repos/%1/pulls?state=open&per_page=100&head=%2")
                           .arg(slug, QString::fromLatin1(QUrl::toPercentEncoding(head))),
                       limit, cancelled);
        if (cancelled && cancelled->load())
            break;
        if (!answer.isArray()) {
            links.insert(
                lookup.taskId,
                {.branch = lookup.branch, .integration = lookup.integration, .unanswered = true});
            if (request.elapsed() >= limit)
                break; // the network is likely gone: the rest waits for the next check
            continue;
        }
        QList<PullRequest> found;
        for (const auto& entry : answer.array())
            found.append(team_git::pullRequestFromApi(host, entry.toObject()));
        const auto link = pickLink(
            lookup,
            teams::completion::repositoryId(QStringLiteral("https://%1/%2").arg(host, slug)), found,
            [&lookup](const QString& commit) { return headPlace(lookup, commit); });
        if (!link.url.isEmpty() || !link.problem.isEmpty())
            links.insert(lookup.taskId, link);
    }
    return links;
}

} // namespace faifocode::daemon::team_pull_requests
