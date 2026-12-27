// SPDX-License-Identifier: MPL-2.0
#include "runtime/WorkspacePullRequests.h"

#include "runtime/TeamGit.h"
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"
#include "teams/TeamCompletionPolicy.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <optional>

namespace faifocode::daemon::workspace_pull_requests {
namespace {

constexpr qsizetype maxDiscoveryOutput = 128 * 1024;
constexpr qsizetype maxDiscoveryErrors = 4 * 1024;
constexpr int lookupMs = 5000;
constexpr int readMs = 12000;
// Marks a snapshot whose last full read did not get every review, conflict and comment: the ones it
// has are from an earlier read.
constexpr QLatin1String partialFacts("partial_facts");
// Set beside `partialFacts` when every pull request's state and checks were read all the same.
constexpr QLatin1String checksVerified("checks_verified");
// The linked pull requests a `stale` snapshot has no row of: they are not read, not gone.
constexpr QLatin1String unansweredLinks("unanswered");
// Why GitHub could not be asked, when the user can fix it on this machine.
constexpr QLatin1String unavailableReason("reason");
const auto ghMissing = QStringLiteral("gh_missing");
const auto ghSignedOut = QStringLiteral("gh_signed_out");
// The commit a conversation's checkout was at when it was read.
constexpr QLatin1String checkoutHead("head_commit");

bool validHead(const QString& head) {
    static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-f]{40}\z)"));
    return sha.match(head).hasMatch();
}

QString repoFromRoute(const QString& route) {
    const QUrl url(route);
    return url.host() == QStringLiteral("github.com") ? url.path().section(u'/', 1, 2).toLower()
                                                      : QString{};
}

QString rowKey(const QJsonObject& row) {
    return row.value("repository").toString().toLower() + u'#' +
           QString::number(row.value("number").toInteger());
}

QSet<QString> rowKeys(const QJsonArray& rows) {
    QSet<QString> keys;
    for (const auto& row : rows)
        keys.insert(rowKey(row.toObject()));
    return keys;
}

// What GitHub said of a pull request; null when it was not asked or gave no whole answer.
const teams::PullRequestFact* answerFor(const QHash<QString, teams::PullRequestFact>& facts,
                                        const QString& route) {
    auto found = facts.constFind(route);
    if (found == facts.cend())
        found = std::find_if(facts.cbegin(), facts.cend(), [&route](const auto& fact) {
            return TeamPullRequestStreams::route(fact.url) == route;
        });
    if (found == facts.cend() || route.isEmpty() || !found->error.isEmpty() ||
        found->state.isEmpty() || !validHead(found->headCommit) ||
        (found->cutShort && found->checkRollup.isEmpty()) ||
        TeamPullRequestStreams::route(found->url) != route)
        return nullptr;
    return &*found;
}

// The review, the comments or, while it is open, the conflict was not read. GitHub works a
// conflict out in the background and never does for a closed pull request.
bool lacksFacts(const QJsonObject& row) {
    return !row.contains("comment_times") ||
           (row.value("state") == QStringLiteral("open") && !row.contains("conflict"));
}

bool anyLacksFacts(const QJsonArray& rows) {
    return std::any_of(rows.cbegin(), rows.cend(),
                       [](const auto& row) { return lacksFacts(row.toObject()); });
}

// GitHub was asked for `row` before it was for `known`, so `known` stands.
bool isOutdated(const QJsonObject& row, const QJsonObject& known) {
    return known.value("read_at").toInteger() > row.value("read_at").toInteger();
}

// Whether `known` has a later reading of any of `rows`.
bool anyOutdated(const QJsonArray& rows, const QJsonArray& known) {
    return std::any_of(rows.cbegin(), rows.cend(), [&known](const auto& value) {
        const auto row = value.toObject();
        return std::any_of(known.cbegin(), known.cend(), [&row](const auto& other) {
            const auto before = other.toObject();
            return rowKey(before) == rowKey(row) && isOutdated(row, before);
        });
    });
}

QString linkKey(const Link& link) {
    const QString route = TeamPullRequestStreams::route(link.url);
    return route.isEmpty() ? link.url : route;
}

// The links `unread` tells of, as the snapshot names them.
template <typename Unread> QJsonArray namedLinks(const QList<Link>& links, Unread unread) {
    QJsonArray named;
    for (const auto& link : links) {
        const QString route = TeamPullRequestStreams::route(link.url);
        const QJsonObject entry{{"repository", repoFromRoute(route)},
                                {"number", QUrl(route).path().section(u'/', -1).toLongLong()}};
        if (!route.isEmpty() && unread(route, rowKey(entry)) && !named.contains(entry))
            named.append(entry);
    }
    return named;
}

QString headOf(const QString& checkout) {
    const auto head = team_git::output(checkout, {"rev-parse", "--verify", "HEAD"});
    return head && validHead(head->trimmed()) ? head->trimmed() : QString{};
}

// A checkout that could not be read is still at a commit, and rows of another one are not its own.
QJsonObject withoutRows(const QString& freshness, const QString& head) {
    QJsonObject snapshot{{"freshness", freshness}};
    if (!head.isEmpty())
        snapshot.insert(checkoutHead, head);
    return snapshot;
}

QString ciState(const teams::PullRequestFact& fact, qint64 number) {
    static const QSet<QString> failedConclusions{"failure",         "cancelled", "timed_out",
                                                 "action_required", "stale",     "startup_failure"};
    bool workflowFailed = false;
    for (const auto& entry : fact.workflowRuns) {
        const auto run = entry.toObject();
        if (run.value("head_commit").toString() != fact.headCommit ||
            run.value("pull_request_number").toInteger(-1) != number)
            continue;
        if (run.value("status").toString() != QStringLiteral("completed"))
            return QStringLiteral("running");
        workflowFailed |= failedConclusions.contains(run.value("conclusion").toString());
    }
    const auto& counts = fact.checkRollup;
    if (workflowFailed || counts.value("failed").toInt() || counts.value("cancelled").toInt())
        return QStringLiteral("failed");
    if (counts.value("pending").toInt())
        return QStringLiteral("running");
    if (counts.value("succeeded").toInt() && !counts.value("unknown").toInt())
        return QStringLiteral("passed");
    return QStringLiteral("unknown");
}

// gh exits with 4 when nobody is signed in; a token GitHub refuses is an ordinary error (401).
bool saysSignedOut(const int exitCode, const QByteArray& errors) {
    return exitCode == 4 || errors.contains("HTTP 401") || errors.contains("gh auth login");
}

// This machine has no GitHub CLI at all: the one named, or any that can be found.
bool lacksGh(const QString& program) {
    return program.isEmpty() ? team_pull_requests::findGh().isEmpty() : !QFileInfo::exists(program);
}

std::optional<QList<Link>> discover(const QString& checkout, const std::atomic_bool* cancelled,
                                    const QString& program, QString* reason) {
    const auto origin = team_pull_requests::pinnedRepository(checkout);
    const QString repo = origin.value("repository").toString();
    if (origin.value("host").toString() != QStringLiteral("github.com") || repo.isEmpty())
        return std::nullopt;
    const auto branch = team_git::output(checkout, {"symbolic-ref", "--quiet", "--short", "HEAD"});
    const auto head = team_git::output(checkout, {"rev-parse", "--verify", "HEAD"});
    if (!branch || !head || !validHead(head->trimmed()))
        return std::nullopt;
    if (lacksGh(program)) {
        *reason = ghMissing;
        return std::nullopt;
    }
    if (cancelled && cancelled->load())
        return std::nullopt;
    const QString tool = program.isEmpty() ? team_pull_requests::findGh() : program;
    QProcess process;
    process.setWorkingDirectory(checkout);
    process.setProcessEnvironment(team_pull_requests::ghEnvironment());
    process.start(tool, {"pr", "list", "--repo", QStringLiteral("github.com/") + repo, "--head",
                         branch->trimmed(), "--state", "all", "--limit", "25", "--json",
                         "url,headRefName,headRefOid,baseRefName,isCrossRepository"});
    QElapsedTimer clock;
    clock.start();
    QByteArray output;
    QByteArray errors;
    const auto readErrors = [&process, &errors] {
        errors += process.readAllStandardError().left(maxDiscoveryErrors - errors.size());
    };
    while (process.state() != QProcess::NotRunning && clock.elapsed() < lookupMs &&
           !(cancelled && cancelled->load())) {
        process.waitForFinished(100);
        output += process.readAllStandardOutput();
        readErrors();
        if (output.size() > maxDiscoveryOutput)
            break;
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
        return std::nullopt;
    }
    output += process.readAllStandardOutput();
    readErrors();
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() != 0 &&
        saysSignedOut(process.exitCode(), errors))
        *reason = ghSignedOut;
    if (output.size() > maxDiscoveryOutput || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return std::nullopt;
    const auto document = QJsonDocument::fromJson(output);
    if (!document.isArray())
        return std::nullopt;
    const QString repositoryId =
        teams::completion::repositoryId(QStringLiteral("https://github.com/") + repo);
    QList<Link> links;
    for (const auto& entry : document.array()) {
        const auto info = entry.toObject();
        const QString route = TeamPullRequestStreams::route(info.value("url").toString());
        const QString base = info.value("baseRefName").toString();
        const QString source = teams::completion::repositoryId(route);
        const bool fork = info.value("isCrossRepository").toBool(true);
        const teams::planning::PullRequest found{.url = route,
                                                 .repositoryId = source,
                                                 .headRepositoryId = fork ? QString{} : source,
                                                 .headBranch =
                                                     info.value("headRefName").toString()};
        if (base.isEmpty() || info.value("headRefOid").toString() != head->trimmed() ||
            !teams::planning::fromBranch(found, repositoryId, branch->trimmed()))
            continue;
        links.append({route, checkout, branch->trimmed(), base, {}, head->trimmed()});
    }
    return links;
}

} // namespace

QStringList scopeKey(const QString& checkout, const QList<Link>& links) {
    QStringList parts{checkout};
    for (const auto& link : links)
        parts.append({link.url, link.repository, link.branch, link.base, link.taskId});
    return parts;
}

QList<Link> teamLinks(const teams::Team& team) {
    QList<Link> links;
    for (const auto& task : team.tasks) {
        if (task.pullRequest.trimmed().isEmpty())
            continue;
        const auto context = teams::taskScope(team, task);
        links.append({task.pullRequest.trimmed(),
                      context.repository,
                      task.branch,
                      context.integrationBranch,
                      task.id,
                      {}});
    }
    return links;
}

QList<Link> pinLinks(const QList<Link>& links) {
    QHash<QString, QString> repositories;
    QList<Link> pinned;
    for (const auto& link : links) {
        const QString route = TeamPullRequestStreams::route(link.url);
        const auto repo = repoFromRoute(route);
        if (repo.isEmpty() || link.branch.isEmpty() || link.base.isEmpty())
            continue;
        if (!repositories.contains(link.repository)) {
            const auto origin = team_pull_requests::pinnedRepository(link.repository);
            repositories.insert(link.repository, origin.value("host").toString() == "github.com"
                                                     ? origin.value("repository").toString()
                                                     : QString{});
        }
        if (repositories.value(link.repository) != repo)
            continue;
        auto canonical = link;
        canonical.url = route;
        pinned.append(std::move(canonical));
    }
    return pinned;
}

QJsonObject read(const QString& checkout, QList<Link> links, const std::atomic_bool* cancelled,
                 const QString& program, team_pull_requests::WorkflowRunMemory* runs) {
    if (!checkout.isEmpty()) {
        QString reason;
        const auto discovered = discover(checkout, cancelled, program, &reason);
        if (!discovered) {
            auto snapshot = withoutRows(QStringLiteral("unavailable"), headOf(checkout));
            if (!reason.isEmpty())
                snapshot.insert(unavailableReason, reason);
            return snapshot;
        }
        links = *discovered;
    }

    const auto readAt = QDateTime::currentDateTimeUtc();
    QStringList urls;
    team_pull_requests::MonitoredBranches expectations;
    const auto pinned = pinLinks(links);
    for (const auto& link : pinned) {
        if (!expectations.contains(link.url))
            urls.append(link.url);
        expectations.insert(link.url, {.branch = link.branch, .integration = link.base});
    }

    // A team can have dozens of pull requests: read them in one request per repository, and
    // only what that left out one by one. A conversation has one or two, read with their runs.
    // The review, the conflict and the comments come from the batch alone.
    QHash<QString, teams::PullRequestFact> facts;
    if (checkout.isEmpty()) {
        QElapsedTimer clock;
        clock.start();
        facts = team_pull_requests::askBatch(urls, program, readMs, cancelled);
        urls.removeIf([&facts](const QString& url) {
            const auto fact = facts.constFind(url);
            return fact != facts.cend() && !fact->checkRollup.isEmpty();
        });
        if (!urls.isEmpty())
            facts.insert(team_pull_requests::askEach(
                checkout, urls, facts, program,
                {.requestMs = lookupMs,
                 .batchMs = int(std::max<qint64>(0, readMs - clock.elapsed()))},
                cancelled, expectations, runs));
    } else if (!urls.isEmpty()) {
        facts = team_pull_requests::ask(checkout, urls, program,
                                        {.requestMs = lookupMs, .batchMs = readMs}, cancelled,
                                        expectations, runs);
    }
    const QString head = checkout.isEmpty() ? QString{} : headOf(checkout);
    if (!checkout.isEmpty() && !links.isEmpty()) {
        const auto branch =
            team_git::output(checkout, {"symbolic-ref", "--quiet", "--short", "HEAD"});
        if (!branch || head != links.front().pinnedHead ||
            branch->trimmed() != links.front().branch)
            return withoutRows(QStringLiteral("loading"), head);
    }
    const auto rows = project(pinned, facts, readAt);
    QSet<QString> expected;
    for (const auto& link : links)
        expected.insert(linkKey(link));
    const bool missing = rows.size() < expected.size();
    // The checks were read but the review, the conflict or the comments were not: what is known
    // of those is from an earlier read.
    const bool partial = anyLacksFacts(rows);
    QJsonObject snapshot{{"rows", rows}, {"freshness", missing || partial ? "stale" : "current"}};
    if (partial)
        snapshot.insert(partialFacts, true);
    if (partial && !missing)
        snapshot.insert(checksVerified, true);
    if (!head.isEmpty())
        snapshot.insert(checkoutHead, head);
    if (missing && lacksGh(program))
        snapshot.insert(unavailableReason, ghMissing);
    // A checkout's link that was answered and has no row ended: it no longer matches. A team's
    // is recorded on a task and stays linked.
    if (missing) {
        const auto read = rowKeys(rows);
        snapshot.insert(unansweredLinks,
                        namedLinks(links, [&](const QString& route, const QString& key) {
                            return checkout.isEmpty() ? !read.contains(key)
                                                      : answerFor(facts, route) == nullptr;
                        }));
    }
    return snapshot;
}

QJsonArray project(const QList<Link>& pinned, const QHash<QString, teams::PullRequestFact>& facts,
                   const QDateTime& readAt) {
    QMultiHash<QString, Link> linked;
    for (const auto& link : pinned)
        linked.insert(TeamPullRequestStreams::route(link.url), link);
    auto routes = linked.uniqueKeys();
    routes.sort();
    QJsonArray rows;
    for (const auto& route : routes) {
        const auto* answer = answerFor(facts, route);
        if (answer == nullptr)
            continue;
        const auto& fact = *answer;
        QStringList matchedTasks;
        bool matches = false;
        for (const auto& link : linked.values(route)) {
            if (link.branch != fact.headBranch || link.base != fact.baseBranch ||
                (!link.pinnedHead.isEmpty() && link.pinnedHead != fact.headCommit))
                continue;
            matches = true;
            if (!link.taskId.isEmpty())
                matchedTasks.append(link.taskId);
        }
        if (!matches)
            continue;
        matchedTasks.sort();
        matchedTasks.removeDuplicates();
        QJsonArray tasks;
        for (const auto& task : matchedTasks)
            tasks.append(task);
        const auto number = QUrl(route).path().section(u'/', -1).toLongLong();
        QJsonObject row{{"repository", repoFromRoute(route)},
                        {"number", number},
                        {"title", fact.title},
                        {"state", fact.state},
                        {"draft", fact.draft},
                        {"head_commit", fact.headCommit},
                        {"ci", ciState(fact, number)},
                        {"tasks", tasks},
                        {"read_at", readAt.toMSecsSinceEpoch()}};
        // A field that is missing was not read; an empty review was read and has no decision.
        if (fact.commentTimes) {
            row.insert("review", fact.review);
            row.insert("comment_times", QJsonArray::fromStringList(*fact.commentTimes));
        }
        if (fact.conflict)
            row.insert("conflict", *fact.conflict);
        rows.append(row);
    }
    return rows;
}

QJsonArray keepKnown(const QJsonArray& previous, QJsonArray rows) {
    QHash<QString, QJsonObject> known;
    for (const auto& value : previous)
        known.insert(rowKey(value.toObject()), value.toObject());
    for (auto&& value : rows) {
        auto row = value.toObject();
        const auto before = known.constFind(rowKey(row));
        if (before == known.cend())
            continue;
        if (isOutdated(row, *before)) {
            value = *before;
            continue;
        }
        const bool sameHead = before->value("head_commit") == row.value("head_commit");
        for (const auto* field : {"review", "conflict", "comment_times"})
            if (!row.contains(QLatin1String(field)) && before->contains(QLatin1String(field)) &&
                (sameHead || field == QLatin1String("comment_times")))
                row.insert(QLatin1String(field), before->value(QLatin1String(field)));
        value = row;
    }
    return rows;
}

QJsonArray mergeRows(const QJsonArray& previous, const QJsonArray& updates) {
    QMap<QString, QJsonObject> combined;
    const auto known = keepKnown(previous, updates);
    for (const auto* rows : {&previous, &known})
        for (const auto& value : *rows)
            combined.insert(rowKey(value.toObject()), value.toObject());
    QJsonArray result;
    for (const auto& row : combined)
        result.append(row);
    return result;
}

QJsonObject settleRead(const QJsonObject& previous, QJsonObject result) {
    const auto before = previous.value("rows").toArray();
    const QString head = result.value(checkoutHead).toString();
    QJsonArray known;
    for (const auto& row : before)
        if (head.isEmpty() || row.toObject().value("head_commit") == head)
            known.append(row);

    if (!result.contains("rows")) {
        if (!previous.contains("rows"))
            return result;
        // What the last read verified still holds, also that there was no pull request.
        result.insert("rows", known);
        result.insert(unansweredLinks, previous.value(unansweredLinks).toArray());
        if (!known.isEmpty()) {
            result.insert("freshness", "stale");
            result.insert(partialFacts, true);
        }
        return result;
    }

    const auto unanswered = rowKeys(result.value(unansweredLinks).toArray());
    QJsonArray kept;
    for (const auto& row : std::as_const(known))
        if (unanswered.contains(rowKey(row.toObject())))
            kept.append(row);
    if (!kept.isEmpty())
        result.insert(partialFacts, true);
    const auto rows = mergeRows(kept, keepKnown(before, result.value("rows").toArray()));
    result.insert("rows", rows);
    if (result.contains(unansweredLinks)) {
        const auto shown = rowKeys(rows);
        QJsonArray left;
        for (const auto& link : result.value(unansweredLinks).toArray())
            if (!shown.contains(rowKey(link.toObject())))
                left.append(link);
        result.insert(unansweredLinks, left);
    }
    return result;
}

QJsonObject mergeTeamMonitor(const QJsonObject& snapshot, const QList<Link>& links,
                             const QStringList& queried, const QJsonArray& rows) {
    QSet<QString> expected;
    QSet<QString> requested;
    for (const auto& link : links) {
        const QString key = linkKey(link);
        expected.insert(key);
        if (queried.contains(link.url))
            requested.insert(key);
    }
    if (requested.isEmpty())
        return snapshot;

    // A pull request the monitor read by itself has its checks alone. The review, the conflict and
    // the comments are verified only when a read got them, and the first two only for the commit
    // it read. An answer without a row of the pull request got none of them, and neither did one
    // whose row gives way to a later reading: that reading may hold facts of an earlier one.
    const auto before = snapshot.value("rows").toArray();
    const auto merged = mergeRows(before, rows);
    const bool unread = !snapshot.contains("rows");
    const bool unverified = unread || snapshot.value(partialFacts).toBool();
    const bool partial =
        anyLacksFacts(merged) || (unverified && (anyLacksFacts(rows) || anyOutdated(rows, before)));
    const bool answered = rows.size() == requested.size();
    if (answered && requested == expected && !partial)
        return {{"rows", keepKnown(before, rows)}, {"freshness", "current"}};

    auto result = snapshot;
    result.insert("rows", merged);
    if (!rows.isEmpty()) // GitHub answered, so gh works again.
        result.remove(unavailableReason);
    const auto shown = rowKeys(merged);
    const auto left = namedLinks(
        links, [&shown](const QString&, const QString& key) { return !shown.contains(key); });
    if (left.isEmpty())
        result.remove(unansweredLinks);
    else
        result.insert(unansweredLinks, left);
    if (!answered || unread) {
        result.insert("freshness", "stale");
        result.remove(checksVerified);
    }
    if (partial) {
        result.insert("freshness", "stale");
        result.insert(partialFacts, true);
        // The checks of the ones it did not ask about were verified before it, or are not.
        if (answered && (requested == expected || snapshot.value("freshness") == "current"))
            result.insert(checksVerified, true);
    }
    return result;
}

bool sameFacts(const QJsonObject& first, const QJsonObject& second) {
    const auto undated = [](QJsonObject snapshot) {
        auto rows = snapshot.value("rows").toArray();
        for (auto&& value : rows) {
            auto row = value.toObject();
            row.remove("read_at");
            value = row;
        }
        if (snapshot.contains("rows"))
            snapshot.insert("rows", rows);
        return snapshot;
    };
    return undated(first) == undated(second);
}

} // namespace faifocode::daemon::workspace_pull_requests
