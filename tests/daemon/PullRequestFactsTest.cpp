// SPDX-License-Identifier: MPL-2.0
#include "PullRequestCheckout.h"
#include "runtime/TeamPullRequestBatch.h"
#include "runtime/WorkspacePullRequests.h"
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <QtTest>

using namespace faifocode::daemon;
using namespace faifocode::daemon::fixtures;

namespace {

const QString url = QStringLiteral("https://github.com/octo/widgets/pull/4");
const QDateTime readAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);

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

    // A pull request the team monitor read by itself has its checks alone. It neither verifies a
    // review that a full read could not get, nor brings back a commit that a later read replaced.
    void theMonitorVerifiesOnlyWhatItRead() {
        using namespace workspace_pull_requests;
        const QString head(40, u'a');
        const QList<Link> links{{.url = url}};
        const QJsonArray times{"2026-12-20T10:00:00Z"};
        const QJsonObject partial{
            {"rows", QJsonArray{row(head, {{"comment_times", times}, {"read_at", 1000}})}},
            {"freshness", "stale"},
            {"partial_facts", true},
            {"checks_verified", true}};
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
        // Before the first full read, or while none succeeds, there is nothing it could rely on.
        for (const auto& unread : {QJsonObject{}, QJsonObject{{"freshness", "unavailable"}}}) {
            const auto alone = mergeTeamMonitor(unread, links, {url}, {row(head)});
            QCOMPARE(alone.value("freshness").toString(), QStringLiteral("stale"));
            QVERIFY(alone.value("checks_verified").toBool());
            const auto again = mergeTeamMonitor(alone, links, {url}, {row(head)});
            QCOMPARE(again.value("freshness").toString(), QStringLiteral("stale"));
        }
        // One of two was not read: the checks of both do not verify the review of that one.
        const auto other = row(head, {{"number", 5}, {"comment_times", times}});
        const QString otherUrl = "https://github.com/octo/widgets/pull/5";
        const QJsonObject missing{
            {"rows", QJsonArray{other}},
            {"freshness", "stale"},
            {"unanswered", QJsonArray{QJsonObject{{"repository", "octo/widgets"}, {"number", 4}}}}};
        const auto half = mergeTeamMonitor(missing, {{.url = url}, {.url = otherUrl}},
                                           {url, otherUrl}, {row(head), other});
        QCOMPARE(half.value("rows").toArray().size(), 2);
        QCOMPARE(half.value("freshness").toString(), QStringLiteral("stale"));
        QVERIFY(half.value("checks_verified").toBool());
        QVERIFY(!half.contains("unanswered"));
        // Reading the same again is no change to announce.
        QVERIFY(sameFacts(partial, checks));
        QVERIFY(!sameFacts(partial, full));
    }

    // The monitor asked first and its answer came last. A full read in between got the checks
    // alone, so the row it left still has the conflict of the read before it, and nobody verified
    // that.
    void aLateMonitorAnswerVerifiesNothing() {
        using namespace workspace_pull_requests;
        const QList<Link> links{{.url = url}};
        const auto read = [](const qint64 at, QJsonObject facts = {}) {
            facts.insert("state", "open");
            facts.insert("read_at", at);
            return QJsonArray{row(QString(40, u'a'), facts)};
        };
        const auto whole = [&read](const qint64 at, const bool conflict) {
            return read(at, {{"conflict", conflict},
                             {"comment_times", QJsonArray{"2026-12-20T10:00:00Z"}}});
        };
        const auto conflictOf = [](const QJsonObject& snapshot) {
            return snapshot.value("rows").toArray().first().toObject().value("conflict");
        };
        const QJsonObject first{{"rows", whole(1000, true)}, {"freshness", "current"}};
        const auto partial = settleRead(first, {{"rows", read(2000)},
                                                {"freshness", "stale"},
                                                {"partial_facts", true},
                                                {"checks_verified", true}});
        QCOMPARE(conflictOf(partial), QJsonValue(true));

        const auto late = mergeTeamMonitor(partial, links, {url}, whole(1500, false));
        QCOMPARE(late, partial);
        // The next answer is newer than that row and is used.
        const auto next = mergeTeamMonitor(late, links, {url}, whole(3000, false));
        QCOMPARE(next.value("freshness").toString(), QStringLiteral("current"));
        QCOMPARE(conflictOf(next), QJsonValue(false));
        QVERIFY(!next.contains("partial_facts"));
        // A late answer takes nothing from a snapshot whose facts were all read.
        QCOMPARE(mergeTeamMonitor(next, links, {url}, whole(2500, true)), next);
        QCOMPARE(mergeTeamMonitor(next, links, {url}, read(2500)), next);
    }

    // Only the batch has the review. While it fails, the checks read one by one are not the whole
    // state.
    void aFailedReviewReadIsStale() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        Checkout checkout;
        QCOMPARE(checkout.head.size(), 40);
        checkout.list({4});

        const auto failed = checkout.read();
        QCOMPARE(numbersOf(failed), QList<int>{4});
        QCOMPARE(failed.value("rows").toArray().first().toObject().value("ci").toString(),
                 QStringLiteral("passed"));
        QCOMPARE(failed.value("freshness").toString(), QStringLiteral("stale"));
        // What the pull request pane shows was read.
        QVERIFY(failed.value("checks_verified").toBool());

        // The review of another commit is not this one's.
        checkout.review(QString(40, u'b'), "MERGEABLE");
        const auto moved = checkout.read();
        QCOMPARE(moved.value("freshness").toString(), QStringLiteral("stale"));
        QVERIFY(!moved.value("rows").toArray().first().toObject().contains("review"));

        checkout.review(checkout.head, "MERGEABLE");
        const auto whole = checkout.read();
        QCOMPARE(whole.value("freshness").toString(), QStringLiteral("current"));
        QVERIFY(!whole.contains("checks_verified"));
        QCOMPARE(whole.value("rows").toArray().first().toObject().value("review").toString(),
                 QStringLiteral("changes_requested"));
#endif
    }

    // GitHub answered with the review and the comments and is still working the conflict out.
    // The conflict known before stays, and the snapshot does not call it verified.
    void anUnknownConflictIsStale() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        using namespace workspace_pull_requests;
        Checkout checkout;
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        const auto known = settleRead({}, checkout.read());
        QCOMPARE(known.value("freshness").toString(), QStringLiteral("current"));
        QVERIFY(!known.contains("unanswered"));

        checkout.review(checkout.head, "UNKNOWN");
        const auto pending = settleRead(known, checkout.read());
        QCOMPARE(pending.value("freshness").toString(), QStringLiteral("stale"));
        const auto kept = pending.value("rows").toArray().first().toObject();
        QVERIFY(kept.value("conflict").toBool());
        QVERIFY(kept.contains("comment_times"));

        checkout.review(checkout.head, "MERGEABLE");
        const auto settled = settleRead(pending, checkout.read());
        QCOMPARE(settled.value("freshness").toString(), QStringLiteral("current"));
        QCOMPARE(settled.value("rows").toArray().first().toObject().value("conflict"),
                 QJsonValue(false));

        // The monitor reads no conflict either, and a closed pull request has none to read.
        const QJsonObject read{{"comment_times", QJsonArray{}}, {"read_at", 9000}};
        auto open = row(checkout.head, read);
        open.insert("state", "open");
        auto merged = open;
        merged.insert("state", "merged");
        const QList<Link> links{{.url = url}};
        const QJsonObject partial{
            {"rows", QJsonArray{open}}, {"freshness", "stale"}, {"partial_facts", true}};
        QCOMPARE(mergeTeamMonitor(partial, links, {url}, {open}).value("freshness").toString(),
                 QStringLiteral("stale"));
        QCOMPARE(mergeTeamMonitor(partial, links, {url}, {merged}).value("freshness").toString(),
                 QStringLiteral("current"));
#endif
    }

    // The window can say what to do on this machine only when gh itself is the reason. Its own
    // words never leave the daemon.
    void aSignedOutGhIsNamed() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        using namespace workspace_pull_requests;
        Checkout checkout;
        checkout.list({4});
        checkout.review(checkout.head, "MERGEABLE");
        const auto known = settleRead({}, checkout.read());
        QVERIFY(!known.contains("reason"));

        checkout.refuse(4, "To get started with GitHub CLI, please run:  gh auth login\n");
        const auto signedOut = checkout.read();
        QCOMPARE(signedOut.value("freshness").toString(), QStringLiteral("unavailable"));
        QCOMPARE(signedOut.value("reason").toString(), QStringLiteral("gh_signed_out"));
        // The rows read before stay, with the reason.
        const auto kept = settleRead(known, signedOut);
        QCOMPARE(numbersOf(kept), QList<int>{4});
        QCOMPARE(kept.value("freshness").toString(), QStringLiteral("stale"));
        QCOMPARE(kept.value("reason").toString(), QStringLiteral("gh_signed_out"));
        QVERIFY(!sameFacts(known, kept));

        checkout.refuse(1, "HTTP 401: Bad credentials (https://api.github.com/graphql)\n");
        QCOMPARE(checkout.read().value("reason").toString(), QStringLiteral("gh_signed_out"));
        checkout.refuse(1, "error connecting to api.github.com\n");
        QVERIFY(!checkout.read().contains("reason"));

        checkout.refuse(0);
        QVERIFY(!settleRead(kept, checkout.read()).contains("reason"));
#endif
    }

    // A machine without gh says so, for a checkout and for a team, and keeps what it knew.
    void aMissingGhIsNamed() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        using namespace workspace_pull_requests;
        Checkout checkout;
        checkout.list({4});
        checkout.review(checkout.head, "MERGEABLE");
        const auto known = settleRead({}, checkout.read());
        QCOMPARE(numbersOf(known), QList<int>{4});

        checkout.uninstall();
        const auto missing = checkout.read();
        QCOMPARE(missing.value("freshness").toString(), QStringLiteral("unavailable"));
        QCOMPARE(missing.value("reason").toString(), QStringLiteral("gh_missing"));
        QCOMPARE(checkout.readTeam({4}).value("reason").toString(), QStringLiteral("gh_missing"));
        const auto kept = settleRead(known, missing);
        QCOMPARE(numbersOf(kept), QList<int>{4});
        QCOMPARE(kept.value("reason").toString(), QStringLiteral("gh_missing"));
#endif
    }

    // The branch has two pull requests and one could not be read: its verified row stays, as
    // stale, until GitHub says that the checkout no longer has it.
    void aCheckoutKeepsThePullRequestItCouldNotRead() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        using workspace_pull_requests::settleRead;
        Checkout checkout;
        checkout.list({4, 5});
        const auto both = settleRead({}, checkout.read());
        QCOMPARE(numbersOf(both), (QList<int>{4, 5}));

        for (const int failing : {4, 5}) {
            checkout.list({4, 5}, {failing});
            const auto one = checkout.read();
            QCOMPARE(numbersOf(one), QList<int>{9 - failing});
            const auto kept = settleRead(both, one);
            QCOMPARE(numbersOf(kept), (QList<int>{4, 5}));
            QCOMPARE(kept.value("freshness").toString(), QStringLiteral("stale"));
            QVERIFY(!kept.contains("checks_verified"));
            // Every linked pull request has a row, so none is named as not read.
            QCOMPARE(kept.value("unanswered"), QJsonValue(QJsonArray{}));
            const auto index = failing - 4;
            QCOMPARE(kept.value("rows").toArray().at(index),
                     both.value("rows").toArray().at(index));
        }
        checkout.list({4, 5}, {4, 5});
        QCOMPARE(numbersOf(settleRead(both, checkout.read())), (QList<int>{4, 5}));

        // GitHub no longer lists #5 for the branch, whether or not #4 can be read.
        checkout.list({4});
        QCOMPARE(numbersOf(settleRead(both, checkout.read())), QList<int>{4});
        checkout.list({4}, {4});
        QCOMPARE(numbersOf(settleRead(both, checkout.read())), QList<int>{4});

        // The checkout moved on: what was read at its old commit is not its state now.
        checkout.commit();
        checkout.list({4, 5}, {5});
        QCOMPARE(numbersOf(settleRead(both, checkout.read())), QList<int>{4});
#endif
    }
};

QTEST_GUILESS_MAIN(PullRequestFactsTest)
#include "PullRequestFactsTest.moc"
