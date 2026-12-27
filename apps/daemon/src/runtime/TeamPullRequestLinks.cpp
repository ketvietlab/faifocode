// SPDX-License-Identifier: MPL-2.0
// ADR 0118: finds the pull request of a task's branch, or says why none can be taken as it.
#include "runtime/TeamGit.h"
#include "runtime/TeamGitHubChecks.h"
#include "runtime/TeamPlanningPullRequest.h"
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/TeamPullRequests.h"
#include "teams/TeamCompletionPolicy.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <optional>
#include <utility>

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

namespace {

struct Place final {
    QString host;
    QString slug;
};

// Fits GitHub's limits on one query with room to spare.
constexpr int branchesPerRequest = 25;
constexpr int pullRequestsPerBranch = 20;

// `b<index>` is the open pull requests from the branch in the variable `h<index>`.
QString branchQuery(const qsizetype branches) {
    QString variables;
    QString fields;
    for (qsizetype index = 0; index < branches; ++index) {
        variables += QStringLiteral(",$h%1:String!").arg(index);
        fields += QStringLiteral("b%1:pullRequests(headRefName:$h%1,states:OPEN,first:%2){...f}")
                      .arg(index)
                      .arg(pullRequestsPerBranch);
    }
    return QStringLiteral("query($owner:String!,$name:String!%1){"
                          "repository(owner:$owner,name:$name){%2}}"
                          "fragment f on PullRequestConnection{pageInfo{hasNextPage} nodes{"
                          "url state headRefName headRefOid baseRefName headRepository{"
                          "nameWithOwner} headRepositoryOwner{login} baseRepository{"
                          "nameWithOwner}}}")
        .arg(variables, fields);
}

// The answer for one branch in the shape of `repos/<slug>/pulls?head=<owner>:<branch>`, so one
// parser reads both. That request matches the owner of the branch too: a fork's is not in it.
// Nothing when GitHub left some out.
std::optional<QList<PullRequest>> openOnes(const QString& host, const QString& owner,
                                           const QJsonObject& connection) {
    const auto entries = connection.value("nodes");
    if (!entries.isArray() ||
        connection.value("pageInfo").toObject().value("hasNextPage").toBool(true))
        return std::nullopt;
    QList<PullRequest> found;
    for (const auto& entry : entries.toArray()) {
        const auto node = entry.toObject();
        if (node.isEmpty())
            return std::nullopt;
        if (node.value("headRepositoryOwner")
                .toObject()
                .value("login")
                .toString()
                .compare(owner, Qt::CaseInsensitive) != 0)
            continue;
        const auto side = [&node](const char* repository, const char* ref) {
            return QJsonObject{
                {"ref", node.value(QLatin1String(ref))},
                {"repo",
                 QJsonObject{
                     {"full_name",
                      node.value(QLatin1String(repository)).toObject().value("nameWithOwner")}}}};
        };
        auto head = side("headRepository", "headRefName");
        head.insert("sha", node.value("headRefOid"));
        found.append(
            team_git::pullRequestFromApi(host, {{"html_url", node.value("url")},
                                                {"state", node.value("state").toString().toLower()},
                                                {"head", head},
                                                {"base", side("baseRepository", "baseRefName")}}));
    }
    return found;
}

// The open pull requests of the lookups, by task, of every repository that has more than one to
// look up. What an answer left out, or reported an error in, is asked by itself.
QHash<QString, QList<PullRequest>> batchedLinks(const QList<Lookup>& lookups,
                                                const QHash<QString, Place>& places,
                                                const QString& tool, const int timeoutMs,
                                                const std::atomic_bool* cancelled) {
    QMap<QString, QList<Lookup>> byRepository;
    for (const Lookup& lookup : lookups) {
        const Place place = places.value(lookup.directory);
        if (!lookup.branch.isEmpty() && !place.slug.isEmpty())
            byRepository[place.host + u'/' + place.slug].append(lookup);
    }
    QHash<QString, QList<PullRequest>> found;
    QElapsedTimer clock;
    clock.start();
    for (const auto& group : std::as_const(byRepository)) {
        const Place place = places.value(group.first().directory);
        const QString owner = place.slug.section(u'/', 0, 0);
        for (qsizetype start = 0; start < group.size(); start += branchesPerRequest) {
            const auto chunk = group.mid(start, branchesPerRequest);
            if (chunk.size() < 2)
                continue;
            QStringList fields{QStringLiteral("query=") + branchQuery(chunk.size()),
                               QStringLiteral("owner=") + owner,
                               QStringLiteral("name=") + place.slug.section(u'/', 1, 1)};
            for (qsizetype index = 0; index < chunk.size(); ++index)
                fields.append(QStringLiteral("h%1=%2").arg(index).arg(chunk.at(index).branch));
            const auto answer =
                QJsonDocument::fromJson(graphQl(tool, place.host, fields,
                                                timeoutMs - static_cast<int>(clock.elapsed()),
                                                cancelled))
                    .object();
            if (!answer.value("errors").toArray().isEmpty())
                continue;
            const auto repository = answer.value("data").toObject().value("repository").toObject();
            for (qsizetype index = 0; index < chunk.size(); ++index)
                if (const auto open =
                        openOnes(place.host, owner,
                                 repository.value(QStringLiteral("b%1").arg(index)).toObject()))
                    found.insert(chunk.at(index).taskId, *open);
        }
    }
    return found;
}

} // namespace

QHash<QString, teams::PullRequestLink> findLinks(const QList<Lookup>& lookups,
                                                 const QString& program, const Limits limits,
                                                 const std::atomic_bool* cancelled) {
    QHash<QString, teams::PullRequestLink> links;
    const QString tool = program.isEmpty() ? findGh() : program;
    QHash<QString, Place> places;
    QElapsedTimer clock;
    clock.start();
    for (const Lookup& lookup : lookups) {
        if (clock.elapsed() >= limits.batchMs || (cancelled && cancelled->load()))
            return links;
        if (lookup.branch.isEmpty() || places.contains(lookup.directory))
            continue;
        const auto origin = pinnedRepository(lookup.directory);
        places.insert(lookup.directory, {.host = origin.value("host").toString(),
                                         .slug = origin.value("repository").toString()});
    }
    // At most half of the time that git left, so what the batch does not answer can still be asked.
    const int batchTime = static_cast<int>(
        std::min<qint64>(limits.requestMs, (limits.batchMs - clock.elapsed()) / 2));
    const auto batched = QFileInfo(tool).isExecutable()
                             ? batchedLinks(lookups, places, tool, batchTime, cancelled)
                             : QHash<QString, QList<PullRequest>>{};
    // Once the requests stop, only what the batch answered is still told.
    bool stopped = false;
    for (const Lookup& lookup : lookups) {
        if (cancelled && cancelled->load())
            break;
        if (lookup.branch.isEmpty())
            continue;
        const qint64 left = limits.batchMs - clock.elapsed();
        const auto known = batched.constFind(lookup.taskId);
        stopped = stopped || left <= 0;
        if (stopped && known == batched.cend())
            continue;
        const Place place = places.value(lookup.directory);
        const QString& host = place.host;
        const QString& slug = place.slug;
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
        const auto pick = [&](const QList<PullRequest>& found) {
            const auto link = pickLink(
                lookup,
                teams::completion::repositoryId(QStringLiteral("https://%1/%2").arg(host, slug)),
                found, [&lookup](const QString& commit) { return headPlace(lookup, commit); });
            if (!link.url.isEmpty() || !link.problem.isEmpty())
                links.insert(lookup.taskId, link);
        };
        if (known != batched.cend()) {
            pick(*known);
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
            // The network is likely gone: the rest waits for the next check.
            stopped = request.elapsed() >= limit;
            continue;
        }
        QList<PullRequest> found;
        for (const auto& entry : answer.array())
            found.append(team_git::pullRequestFromApi(host, entry.toObject()));
        pick(found);
    }
    return links;
}

} // namespace faifocode::daemon::team_pull_requests
