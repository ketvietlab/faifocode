// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/WorkspacePullRequests.h"
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace faifocode::daemon;

namespace {

const QString url = QStringLiteral("https://github.com/octo/widgets/pull/4");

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
            {{.url = url, .branch = "work", .base = "main"}}, {{url, fact}});
        QCOMPARE(rows.size(), 1);
        const auto projected = rows.first().toObject();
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
        const auto projected = workspace_pull_requests::project(
                                   {{.url = url, .branch = "work", .base = "main"}}, {{url, fact}})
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
};

QTEST_GUILESS_MAIN(PullRequestFactsTest)
#include "PullRequestFactsTest.moc"
