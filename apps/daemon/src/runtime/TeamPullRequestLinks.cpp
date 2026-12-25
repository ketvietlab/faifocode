// SPDX-License-Identifier: MPL-2.0
// ADR 0118: finds the pull request of a task's branch, or says why none can be taken as it.
#include "runtime/TeamGit.h"
#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPlanningPullRequest.h"
#include "runtime/TeamPullRequests.h"
#include "teams/TeamCompletionPolicy.h"

#include <QElapsedTimer>
#include <QFileInfo>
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

// What GitHub leaves out of an answer decides nothing: such a one may be the branch's.
bool isIncomplete(const PullRequest& found) {
    return !found.error.isEmpty() || found.url.isEmpty() || found.state.isEmpty() ||
           found.headBranch.isEmpty() || found.baseBranch.isEmpty() ||
           found.repositoryId.isEmpty() || found.headRepositoryId.isEmpty();
}

// Why this one is not linked; empty when it is the branch's pull request. `undecided` is set when
// it may be the branch's, so no other one can be taken as it either.
QString problemOf(const Lookup& lookup, const QString& repositoryId, const PullRequest& found,
                  const std::function<HeadPlace(const QString& head)>& place, bool* undecided) {
    *undecided = true;
    if (isIncomplete(found))
        return QStringLiteral("GitHub described %1 without its repository or its branches, so it "
                              "could not be compared with branch %2. Look at it there.")
            .arg(found.url.isEmpty() ? QStringLiteral("a pull request") : found.url, lookup.branch);
    if (!teams::planning::fromBranch(found, repositoryId, lookup.branch))
        return QStringLiteral("%1 is not described as a pull request of this repository's origin. "
                              "If the repository was renamed or moved, update the origin URL.")
            .arg(found.url);
    if (lookup.integration.isEmpty() || found.baseBranch != lookup.integration) {
        *undecided = false;
        return QStringLiteral("%1 goes into %2, not into %3. Change its base branch.")
            .arg(found.url, found.baseBranch, lookup.integration);
    }
    switch (place(found.head)) {
    case HeadPlace::OnBranch:
        *undecided = false;
        return {};
    case HeadPlace::Elsewhere:
        *undecided = false;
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

// What is known before GitHub is asked: the checkout and the branches the answer is for.
teams::PullRequestLink linkFor(const Lookup& lookup) {
    return {
        .repository = lookup.directory, .branch = lookup.branch, .integration = lookup.integration};
}

// Why no host can be asked about this repository.
teams::PullRequestLink withoutOrigin(const Lookup& lookup) {
    auto link = linkFor(lookup);
    const auto origin =
        team_git::output(lookup.directory, {"config", "--get-all", "remote.origin.url"});
    if (origin && !origin->trimmed().isEmpty()) {
        link.problem = QStringLiteral("The origin of the repository is not the https or ssh "
                                      "address of a repository on GitHub, so pull requests are "
                                      "not found. Set it to that address, without an SSH alias.");
    } else if (team_git::completionOrigin(lookup.directory)) {
        link.problem = QStringLiteral("The repository has no remote called origin, so pull "
                                      "requests are not found.");
        link.quiet = true;
    } else {
        link.unanswered = true;
    }
    return link;
}

} // namespace

teams::PullRequestLink pickLink(const Lookup& lookup, const QString& repositoryId,
                                const QList<PullRequest>& found,
                                const std::function<HeadPlace(const QString& head)>& place) {
    teams::PullRequestLink link = linkFor(lookup);
    link.repositoryId = repositoryId;
    QStringList matching;
    QStringList problems;
    QStringList open;
    for (const PullRequest& entry : found) {
        if ((!entry.state.isEmpty() && entry.state != QStringLiteral("open")) ||
            (!entry.headBranch.isEmpty() && entry.headBranch != lookup.branch))
            continue;
        // Anyone can open one from a fork whose branch has the same name.
        if (entry.repositoryId == repositoryId && !entry.headRepositoryId.isEmpty() &&
            entry.headRepositoryId != repositoryId)
            continue;
        bool undecided = false;
        const QString problem = problemOf(lookup, repositoryId, entry, place, &undecided);
        if (problem.isEmpty())
            matching.append(entry.url);
        else
            problems.append(problem);
        if (undecided)
            open.append(problem);
    }
    // In one order, so the same reason is the same text at each check.
    matching.sort();
    problems.sort();
    open.sort();
    if (!matching.isEmpty() && !open.isEmpty())
        link.problem = QStringLiteral("%1 may be the one of branch %2, but another cannot be told "
                                      "apart from it. %3")
                           .arg(matching.join(", "), lookup.branch, open.join(u' '));
    else if (matching.size() == 1)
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
        if (slug.isEmpty()) {
            links.insert(lookup.taskId, withoutOrigin(lookup));
            continue;
        }
        if (!QFileInfo(tool).isExecutable()) {
            auto link = linkFor(lookup);
            link.problem = QStringLiteral("The GitHub command line tool (gh) is not installed, so "
                                          "pull requests are not found. Install it and sign in.");
            links.insert(lookup.taskId, link);
            continue;
        }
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
            auto link = linkFor(lookup);
            link.unanswered = true;
            links.insert(lookup.taskId, link);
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
