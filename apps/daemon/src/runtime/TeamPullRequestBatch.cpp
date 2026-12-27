// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamPullRequestBatch.h"

#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QSet>

#include <optional>

namespace faifocode::daemon::team_pull_requests {
namespace {

constexpr int batchSize = 50;
constexpr qsizetype maxAnswer = 4 * 1024 * 1024;

bool hasMore(const QJsonObject& connection) {
    return connection.value(QStringLiteral("pageInfo"))
        .toObject()
        .value(QStringLiteral("hasNextPage"))
        .toBool();
}

// The latest opinion of each reviewer decides where the branch requires no review: GitHub
// leaves reviewDecision empty there.
QString reviewState(const QJsonObject& node) {
    QString decision = node.value(QStringLiteral("reviewDecision")).toString();
    if (decision.isEmpty()) {
        for (const auto& value : node.value(QStringLiteral("latestOpinionatedReviews"))
                                     .toObject()
                                     .value(QStringLiteral("nodes"))
                                     .toArray()) {
            const QString state = value.toObject().value(QStringLiteral("state")).toString();
            if (state == QStringLiteral("CHANGES_REQUESTED") ||
                (state == QStringLiteral("APPROVED") && decision.isEmpty()))
                decision = state;
        }
    }
    return decision == QStringLiteral("CHANGES_REQUESTED") || decision == QStringLiteral("APPROVED")
               ? decision.toLower()
               : QString{};
}

std::optional<QStringList> commentTimes(const QJsonObject& node) {
    const auto unread = [&node](const char* field) {
        return !node.value(QLatin1String(field))
                    .toObject()
                    .value(QStringLiteral("nodes"))
                    .isArray();
    };
    if (unread("comments") || (node.contains(QStringLiteral("reviews")) && unread("reviews")))
        return std::nullopt;
    QStringList times;
    for (const auto* field : {"comments", "reviews"}) {
        for (const auto& value :
             node.value(QLatin1String(field)).toObject().value(QStringLiteral("nodes")).toArray()) {
            const auto comment = value.toObject();
            const auto at = QDateTime::fromString(
                comment.value(QStringLiteral("createdAt")).toString(), Qt::ISODate);
            // The account's own comments are the agents' own work, not news.
            if (at.isValid() && !comment.value(QStringLiteral("viewerDidAuthor")).toBool(true))
                times.append(at.toUTC().toString(Qt::ISODate));
        }
    }
    times.sort();
    return times;
}

// The runs behind the check suites of the head commit, in the words `actions/runs` uses.
std::optional<QJsonArray> runStates(const QJsonObject& commit) {
    const auto suites = commit.value(QStringLiteral("checkSuites")).toObject();
    if (!suites.value(QStringLiteral("nodes")).isArray() || hasMore(suites))
        return std::nullopt;
    QJsonArray states;
    for (const auto& value : suites.value(QStringLiteral("nodes")).toArray()) {
        const auto suite = value.toObject();
        const auto run = suite.value(QStringLiteral("workflowRun")).toObject();
        if (run.isEmpty())
            continue; // another app's checks
        const auto updated =
            QDateTime::fromString(run.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
        states.append(QJsonObject{
            {"run_id", QString::number(run.value(QStringLiteral("databaseId")).toInteger())},
            {"status", suite.value(QStringLiteral("status")).toString().toLower()},
            {"conclusion", suite.value(QStringLiteral("conclusion")).toString().toLower()},
            {"updated_at", updated.toUTC().toString(Qt::ISODateWithMs)}});
    }
    return states;
}

// What GitHub reported as failed inside an answer that still has data.
struct Failures final {
    bool all{false};
    QSet<QString> pullRequests;
    QSet<QString> checks;
    QSet<QString> notes;
};

Failures failures(const QJsonArray& errors) {
    // Shown beside a pull request; the reader keeps what it knew of these.
    static const QSet<QString> notes{"reviewDecision", "latestOpinionatedReviews", "comments",
                                     "reviews"};
    Failures failed;
    for (const auto& error : errors) {
        const auto path = error.toObject().value(QStringLiteral("path")).toArray();
        const QString alias = path.at(1).toString();
        const QString field = path.at(2).toString();
        if (alias.isEmpty())
            failed.all = true;
        else if (field == QStringLiteral("commits"))
            failed.checks.insert(alias);
        else if (notes.contains(field))
            failed.notes.insert(alias);
        else if (field != QStringLiteral("mergeable")) // then null: a conflict that is not known
            failed.pullRequests.insert(alias);
    }
    return failed;
}

} // namespace

QByteArray graphQl(const QString& program, const QString& host, const QStringList& fields,
                   const int timeoutMs, const std::atomic_bool* cancelled) {
    if (timeoutMs <= 0 || (cancelled && cancelled->load()))
        return {};
    QStringList arguments{QStringLiteral("api"), QStringLiteral("graphql"),
                          QStringLiteral("--hostname"), host};
    for (const auto& field : fields)
        arguments << QStringLiteral("-f") << field;
    QProcess process;
    process.setProcessEnvironment(ghEnvironment());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, arguments);
    QElapsedTimer clock;
    clock.start();
    QByteArray body;
    while (process.state() != QProcess::NotRunning && clock.elapsed() < timeoutMs &&
           !(cancelled && cancelled->load()) && body.size() <= maxAnswer) {
        process.waitForReadyRead(100);
        body += process.readAllStandardOutput();
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    body += process.readAllStandardOutput();
    return process.exitStatus() == QProcess::NormalExit && body.size() <= maxAnswer ? body
                                                                                    : QByteArray{};
}

QString batchQuery(const QList<qint64>& numbers) {
    QString fields;
    for (qsizetype index = 0; index < numbers.size(); ++index)
        fields +=
            QStringLiteral("p%1:pullRequest(number:%2){...f}").arg(index).arg(numbers.at(index));
    return QStringLiteral(
               "query($owner:String!,$name:String!){repository(owner:$owner,name:$name){%1}}"
               "fragment f on PullRequest{url state title isDraft headRefOid headRefName "
               "baseRefName isCrossRepository mergeCommit{oid} commits(last:1){nodes{commit{"
               "statusCheckRollup{contexts(first:100){pageInfo{hasNextPage} nodes{__typename "
               "...on CheckRun{status conclusion} ...on StatusContext{state}}}} "
               "checkSuites(first:100){pageInfo{hasNextPage} nodes{status conclusion "
               "workflowRun{databaseId updatedAt}}}}}} reviewDecision mergeable "
               "latestOpinionatedReviews(last:20){nodes{state}} "
               "comments(last:30){nodes{createdAt viewerDidAuthor}} "
               "reviews(last:30,states:[COMMENTED]){nodes{createdAt viewerDidAuthor}}}")
        .arg(fields);
}

QHash<QString, teams::PullRequestFact> parseBatch(const QByteArray& json, const QStringList& urls) {
    QHash<QString, teams::PullRequestFact> facts;
    const auto answer = QJsonDocument::fromJson(json).object();
    const auto repository = answer.value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("repository"))
                                .toObject();
    const auto failed = failures(answer.value(QStringLiteral("errors")).toArray());
    if (failed.all)
        return facts;
    for (qsizetype index = 0; index < urls.size(); ++index) {
        const QString alias = QStringLiteral("p%1").arg(index);
        auto node = repository.value(alias).toObject();
        if (node.isEmpty() || failed.pullRequests.contains(alias))
            continue;
        // The same shape `gh pr view --json ...,statusCheckRollup` gives, so one parser reads both.
        const auto commits = node.take(QStringLiteral("commits"))
                                 .toObject()
                                 .value(QStringLiteral("nodes"))
                                 .toArray();
        const auto commit =
            commits.isEmpty()
                ? QJsonObject{}
                : commits.last().toObject().value(QStringLiteral("commit")).toObject();
        const auto contexts = commit.value(QStringLiteral("statusCheckRollup"))
                                  .toObject()
                                  .value(QStringLiteral("contexts"))
                                  .toObject();
        const bool wholeChecks = !commit.isEmpty() && !failed.checks.contains(alias);
        // `gh pr view` goes through every page; this answer has the first one only.
        if (wholeChecks && !hasMore(contexts))
            node.insert(QStringLiteral("statusCheckRollup"),
                        contexts.value(QStringLiteral("nodes")).toArray());
        auto fact = parse(QJsonDocument(node).toJson(QJsonDocument::Compact));
        if (const QString mergeable = node.value(QStringLiteral("mergeable")).toString();
            mergeable == QStringLiteral("CONFLICTING") || mergeable == QStringLiteral("MERGEABLE"))
            fact.conflict = mergeable == QStringLiteral("CONFLICTING");
        // Without the times a reader takes neither them nor the review as read.
        if (!failed.notes.contains(alias)) {
            fact.commentTimes = commentTimes(node);
            fact.review = reviewState(node);
        }
        if (wholeChecks)
            fact.runStates = runStates(commit);
        if (fact.error.isEmpty() && TeamPullRequestStreams::route(fact.url) ==
                                        TeamPullRequestStreams::route(urls.at(index)))
            facts.insert(urls.at(index), std::move(fact));
    }
    return facts;
}

QHash<QString, teams::PullRequestFact> askBatch(const QStringList& urls, const QString& program,
                                                const int timeoutMs,
                                                const std::atomic_bool* cancelled) {
    const QString tool = program.isEmpty() ? findGh() : program;
    QHash<QString, teams::PullRequestFact> facts;
    if (tool.isEmpty())
        return facts;
    // github.com/<owner>/<name>/pull/<number>, grouped by repository in a stable order.
    QMap<QString, QStringList> byRepository;
    for (const auto& url : urls) {
        const QString route = TeamPullRequestStreams::route(url);
        if (!route.isEmpty())
            byRepository[route.section(u'/', 3, 4)].append(url);
    }
    QElapsedTimer clock;
    clock.start();
    for (auto it = byRepository.cbegin(); it != byRepository.cend(); ++it) {
        const QString owner = it.key().section(u'/', 0, 0);
        const QString name = it.key().section(u'/', 1, 1);
        for (qsizetype start = 0; start < it->size(); start += batchSize) {
            const auto chunk = it->mid(start, batchSize);
            QList<qint64> numbers;
            for (const auto& url : chunk)
                numbers.append(TeamPullRequestStreams::route(url).section(u'/', -1).toLongLong());
            const auto answer =
                graphQl(tool, QStringLiteral("github.com"),
                        {QStringLiteral("query=") + batchQuery(numbers),
                         QStringLiteral("owner=") + owner, QStringLiteral("name=") + name},
                        timeoutMs - int(clock.elapsed()), cancelled);
            facts.insert(parseBatch(answer, chunk));
        }
    }
    return facts;
}

} // namespace faifocode::daemon::team_pull_requests
