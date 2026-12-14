// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamPullRequestBatch.h"

#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>

namespace faifocode::daemon::team_pull_requests {
namespace {

constexpr int batchSize = 50;
constexpr qsizetype maxAnswer = 4 * 1024 * 1024;

// Bytes of a `gh api` answer, also when GitHub reported errors for some aliases: gh exits
// non-zero then, but the data for the others is still in the answer.
QByteArray runGh(const QString& program, const QStringList& arguments, const int timeoutMs,
                 const std::atomic_bool* cancelled) {
    if (timeoutMs <= 0 || (cancelled && cancelled->load()))
        return {};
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

} // namespace

QString batchQuery(const QList<qint64>& numbers) {
    QString fields;
    for (qsizetype index = 0; index < numbers.size(); ++index)
        fields +=
            QStringLiteral("p%1:pullRequest(number:%2){...f}").arg(index).arg(numbers.at(index));
    return QStringLiteral(
               "query($owner:String!,$name:String!){repository(owner:$owner,name:$name){%1}}"
               "fragment f on PullRequest{url state title isDraft headRefOid headRefName "
               "baseRefName mergeCommit{oid} commits(last:1){nodes{commit{statusCheckRollup{"
               "contexts(first:100){nodes{__typename ...on CheckRun{status conclusion} "
               "...on StatusContext{state}}}}}}}}")
        .arg(fields);
}

QHash<QString, teams::PullRequestFact> parseBatch(const QByteArray& json, const QStringList& urls) {
    QHash<QString, teams::PullRequestFact> facts;
    const auto repository = QJsonDocument::fromJson(json)
                                .object()
                                .value(QStringLiteral("data"))
                                .toObject()
                                .value(QStringLiteral("repository"))
                                .toObject();
    for (qsizetype index = 0; index < urls.size(); ++index) {
        auto node = repository.value(QStringLiteral("p%1").arg(index)).toObject();
        if (node.isEmpty())
            continue;
        // The same shape `gh pr view --json ...,statusCheckRollup` gives, so one parser reads both.
        const auto commits = node.take(QStringLiteral("commits"))
                                 .toObject()
                                 .value(QStringLiteral("nodes"))
                                 .toArray();
        const auto rollup = commits.isEmpty() ? QJsonObject{}
                                              : commits.last()
                                                    .toObject()
                                                    .value(QStringLiteral("commit"))
                                                    .toObject()
                                                    .value(QStringLiteral("statusCheckRollup"))
                                                    .toObject();
        node.insert(QStringLiteral("statusCheckRollup"), rollup.value(QStringLiteral("contexts"))
                                                             .toObject()
                                                             .value(QStringLiteral("nodes"))
                                                             .toArray());
        auto fact = parse(QJsonDocument(node).toJson(QJsonDocument::Compact));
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
                runGh(tool,
                      {QStringLiteral("api"), QStringLiteral("graphql"), QStringLiteral("-f"),
                       QStringLiteral("query=") + batchQuery(numbers), QStringLiteral("-f"),
                       QStringLiteral("owner=") + owner, QStringLiteral("-f"),
                       QStringLiteral("name=") + name},
                      timeoutMs - int(clock.elapsed()), cancelled);
            facts.insert(parseBatch(answer, chunk));
        }
    }
    return facts;
}

} // namespace faifocode::daemon::team_pull_requests
