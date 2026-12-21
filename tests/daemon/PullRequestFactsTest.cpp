// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/WorkspacePullRequests.h"
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

using namespace faifocode::daemon;

namespace {

const QString url = QStringLiteral("https://github.com/octo/widgets/pull/4");
const QDateTime readAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);

QJsonObject comment(const QString& at, const bool own = false) {
    return {{"createdAt", at}, {"viewerDidAuthor", own}};
}

QJsonObject nodes(const QJsonArray& values) { return {{"nodes", values}}; }

teams::PullRequestFact parsed(QJsonObject node) {
    node.insert("url", url);
    node.insert("state", "OPEN");
    node.insert("headRefOid", QString(40, u'a'));
    node.insert("headRefName", "work");
    node.insert("baseRefName", "main");
    const auto answer =
        QJsonDocument(QJsonObject{{"data", QJsonObject{{"repository", QJsonObject{{"p0", node}}}}}})
            .toJson();
    return team_pull_requests::parseBatch(answer, {url}).value(url);
}

QJsonObject row(const QString& head, const QJsonObject& more = {}) {
    QJsonObject result{{"repository", "octo/widgets"}, {"number", 4}, {"head_commit", head}};
    for (auto it = more.begin(); it != more.end(); ++it)
        result.insert(it.key(), it.value());
    return result;
}

} // namespace

// The review, conflict and comment facts Attention shows for a pull request.
class PullRequestFactsTest final : public QObject {
    Q_OBJECT
  private slots:
    void reviewConflictAndComments() {
        const auto fact = parsed({{"reviewDecision", "CHANGES_REQUESTED"},
                                  {"mergeable", "CONFLICTING"},
                                  {"comments", nodes({comment("2026-12-20T10:00:00Z"),
                                                      comment("2026-12-20T11:00:00Z", true)})},
                                  {"reviews", nodes({comment("2026-12-20T09:00:00Z")})}});
        QCOMPARE(fact.review, QStringLiteral("changes_requested"));
        QCOMPARE(fact.conflict, std::optional<bool>(true));
        // The signed-in account's own comment is not news.
        QCOMPARE(fact.commentTimes.value(),
                 (QStringList{"2026-12-20T09:00:00Z", "2026-12-20T10:00:00Z"}));

        const auto rows = workspace_pull_requests::project(
            {{.url = url, .branch = "work", .base = "main"}}, {{url, fact}}, readAt);
        QCOMPARE(rows.size(), 1);
        const auto projected = rows.first().toObject();
        QCOMPARE(projected.value("read_at").toInteger(), readAt.toMSecsSinceEpoch());
        QCOMPARE(projected.value("review").toString(), QStringLiteral("changes_requested"));
        QVERIFY(projected.value("conflict").toBool());
        QCOMPARE(projected.value("comment_times").toArray().size(), 2);
    }

    // A branch that requires no review has no decision; its reviewers' latest opinions decide.
    void opinionsDecideWithoutARequiredReview() {
        const auto review = [](const QJsonArray& states) {
            return parsed({{"reviewDecision", QJsonValue::Null},
                           {"latestOpinionatedReviews", nodes(states)}})
                .review;
        };
        const QJsonObject approved{{"state", "APPROVED"}};
        const QJsonObject changes{{"state", "CHANGES_REQUESTED"}};
        QCOMPARE(review({approved, changes}), QStringLiteral("changes_requested"));
        QCOMPARE(review({changes, approved}), QStringLiteral("changes_requested"));
        QCOMPARE(review({approved}), QStringLiteral("approved"));
        QCOMPARE(review({QJsonObject{{"state", "DISMISSED"}}}), QString{});
    }

    // GitHub works a conflict out in the background: until then it is unknown, not clear.
    void unknownFactsAreLeftOut() {
        const auto fact = parsed({{"mergeable", "UNKNOWN"}});
        QVERIFY(!fact.conflict);
        QVERIFY(!fact.commentTimes);
        const auto projected =
            workspace_pull_requests::project({{.url = url, .branch = "work", .base = "main"}},
                                             {{url, fact}}, readAt)
                .first()
                .toObject();
        for (const auto* field : {"review", "conflict", "comment_times"})
            QVERIFY2(!projected.contains(QLatin1String(field)), field);
    }

    void factsAreKeptOnlyForTheSameCommit() {
        using namespace workspace_pull_requests;
        const QString head(40, u'a');
        const QJsonObject known{{"review", "changes_requested"},
                                {"conflict", true},
                                {"comment_times", QJsonArray{"2026-12-20T10:00:00Z"}}};
        const QJsonArray before{row(head, known)};

        // The same commit: what this read could not tell stays.
        QCOMPARE(keepKnown(before, {row(head)}), before);
        QCOMPARE(mergeRows(before, {row(head)}), before);
        // What it could tell replaces it.
        const auto cleared = keepKnown(before, {row(head, {{"conflict", false}})});
        QCOMPARE(cleared.first().toObject().value("conflict"), QJsonValue(false));
        // Another commit: the old review and conflict say nothing about it.
        const auto pushed = keepKnown(before, {row(QString(40, u'b'))}).first().toObject();
        QVERIFY(!pushed.contains("review"));
        QVERIFY(!pushed.contains("conflict"));
        QCOMPARE(pushed.value("comment_times"), known.value("comment_times"));
        // A monitor batch goes through the same rule.
        const QList<Link> links{{.url = url}};
        const QJsonObject snapshot{{"rows", before}, {"freshness", "current"}};
        QCOMPARE(mergeTeamMonitor(snapshot, links, {url}, {row(head)}), snapshot);
    }

    // The team monitor reads the checks alone. It neither verifies a review that a full read
    // could not get, nor brings back a commit that a later read replaced.
    void theMonitorVerifiesOnlyWhatItRead() {
        using namespace workspace_pull_requests;
        const QString head(40, u'a');
        const QList<Link> links{{.url = url}};
        const QJsonArray times{"2026-12-20T10:00:00Z"};
        const QJsonObject partial{
            {"rows", QJsonArray{row(head, {{"comment_times", times}, {"read_at", 1000}})}},
            {"freshness", "stale"},
            {"partial_facts", true}};
        const auto checks =
            mergeTeamMonitor(partial, links, {url}, {row(head, {{"read_at", 2000}})});
        QCOMPARE(checks.value("freshness").toString(), QStringLiteral("stale"));
        const auto full = mergeTeamMonitor(
            partial, links, {url}, {row(head, {{"comment_times", times}, {"read_at", 2000}})});
        QCOMPARE(full.value("freshness").toString(), QStringLiteral("current"));
        QVERIFY(!full.contains("partial_facts"));

        const auto late =
            mergeTeamMonitor(full, links, {url}, {row(QString(40, u'b'), {{"read_at", 1500}})});
        QCOMPARE(late, full);
        // Reading the same again is no change to announce.
        QVERIFY(sameFacts(partial, checks));
        QVERIFY(!sameFacts(partial, full));
    }

    // A conversation's checks and its review are two questions to GitHub. While the second one
    // fails, the first one's answer is not the whole state.
    void aFailedReviewReadIsStale() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        QTemporaryDir checkout;
        QVERIFY(checkout.isValid());
        const auto git = [&checkout](const QStringList& arguments) {
            QProcess process;
            process.start("git", QStringList{"-C", checkout.path(), "-c", "user.name=Test", "-c",
                                             "user.email=test@example.com"} +
                                     arguments);
            process.waitForFinished();
            return process.exitCode() == 0 ? QString::fromUtf8(process.readAllStandardOutput())
                                           : QString{};
        };
        git({"init", "-q", "-b", "work"});
        git({"commit", "-q", "--allow-empty", "-m", "First"});
        git({"remote", "add", "origin", "https://github.com/octo/widgets.git"});
        const QString head = git({"rev-parse", "HEAD"}).trimmed();
        QCOMPARE(head.size(), 40);
        QFile gh(checkout.filePath("gh"));
        QVERIFY(gh.open(QIODevice::WriteOnly));
        gh.write(QStringLiteral(R"sh(#!/bin/sh
dir="$(dirname "$0")"
pr='"url":"%1","headRefName":"work","headRefOid":"%2","baseRefName":"main"'
case "$1 $2" in
  'pr list') printf '[{%s,"isCrossRepository":false}]
' "$pr" ;;
  'pr view') printf '{%s,"state":"OPEN","title":"Work","isDraft":false,"statusCheckRollup":[{"status":"COMPLETED","conclusion":"SUCCESS"}]}
' "$pr" ;;
  'api graphql') [ -f "$dir/graphql.json" ] || exit 1; cat "$dir/graphql.json" ;;
  *) echo '{"workflow_runs":[]}' ;;
esac
)sh")
                     .arg(url, head)
                     .toUtf8());
        gh.close();
        QVERIFY(gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));
        const auto read = [&] {
            return workspace_pull_requests::read(checkout.path(), {}, nullptr, gh.fileName());
        };
        const auto answer = [&](const QString& commit) {
            const QJsonObject node{{"url", url},
                                   {"state", "OPEN"},
                                   {"headRefOid", commit},
                                   {"headRefName", "work"},
                                   {"baseRefName", "main"},
                                   {"reviewDecision", "CHANGES_REQUESTED"},
                                   {"comments", nodes({comment("2026-12-20T10:00:00Z")})}};
            QFile file(checkout.filePath("graphql.json"));
            const auto body =
                QJsonDocument(
                    QJsonObject{{"data", QJsonObject{{"repository", QJsonObject{{"p0", node}}}}}})
                    .toJson();
            return file.open(QIODevice::WriteOnly) && file.write(body) == body.size();
        };

        const auto failed = read();
        QCOMPARE(failed.value("rows").toArray().size(), 1);
        QCOMPARE(failed.value("rows").toArray().first().toObject().value("ci").toString(),
                 QStringLiteral("passed"));
        QCOMPARE(failed.value("freshness").toString(), QStringLiteral("stale"));

        // The review of another commit is not this one's.
        QVERIFY(answer(QString(40, u'b')));
        const auto moved = read();
        QCOMPARE(moved.value("freshness").toString(), QStringLiteral("stale"));
        QVERIFY(!moved.value("rows").toArray().first().toObject().contains("review"));

        QVERIFY(answer(head));
        const auto whole = read();
        QCOMPARE(whole.value("freshness").toString(), QStringLiteral("current"));
        QCOMPARE(whole.value("rows").toArray().first().toObject().value("review").toString(),
                 QStringLiteral("changes_requested"));
#endif
    }
};

QTEST_GUILESS_MAIN(PullRequestFactsTest)
#include "PullRequestFactsTest.moc"
