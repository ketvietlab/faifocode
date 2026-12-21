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

#ifndef Q_OS_WIN
// A checkout of branch `work` and a `gh` that answers from files: the pull requests of the
// branch, each one's state and checks, and the batch with reviews, conflicts and comments. A file
// that is missing is a request that failed.
class Checkout final {
  public:
    Checkout() {
        git({"init", "-q", "-b", "work"});
        git({"remote", "add", "origin", "https://github.com/octo/widgets.git"});
        commit();
        QFile gh(directory_.filePath("gh"));
        if (!gh.open(QIODevice::WriteOnly))
            return;
        gh.write(R"sh(#!/bin/sh
dir="$(dirname "$0")"
case "$1 $2" in
  'pr list') cat "$dir/list.json" ;;
  'pr view') cat "$dir/view-${3##*/}.json" ;;
  'api graphql') cat "$dir/graphql.json" ;;
  *) echo '{"workflow_runs":[]}' ;;
esac
)sh");
        gh.close();
        gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    void commit() {
        git({"commit", "-q", "--allow-empty", "-m", "Work"});
        head = git({"rev-parse", "HEAD"}).trimmed();
    }

    // The branch's pull requests at its present commit; `failing` ones cannot be read.
    void list(const QList<int>& numbers, const QList<int>& failing = {}) {
        QJsonArray found;
        for (const int number : numbers) {
            auto info = facts(number, head);
            info.insert("isCrossRepository", false);
            found.append(info);
            auto view = facts(number, head);
            view.insert("statusCheckRollup", QJsonArray{QJsonObject{{"status", "COMPLETED"},
                                                                    {"conclusion", "SUCCESS"}}});
            const QString file = QStringLiteral("view-%1.json").arg(number);
            if (failing.contains(number))
                QFile::remove(directory_.filePath(file));
            else
                write(file, QJsonDocument(view));
        }
        write("list.json", QJsonDocument(found));
    }

    // What the batch says of #4 at a commit.
    void review(const QString& commit, const QString& mergeable) {
        auto node = facts(4, commit);
        node.insert("reviewDecision", "CHANGES_REQUESTED");
        node.insert("mergeable", mergeable);
        node.insert("comments", nodes({comment("2026-12-20T10:00:00Z")}));
        write("graphql.json",
              QJsonDocument(
                  QJsonObject{{"data", QJsonObject{{"repository", QJsonObject{{"p0", node}}}}}}));
    }

    [[nodiscard]] QJsonObject read() const {
        return workspace_pull_requests::read(directory_.path(), {}, nullptr,
                                             directory_.filePath("gh"));
    }

    QString head;

  private:
    static QJsonObject facts(const int number, const QString& commit) {
        return {{"url", QStringLiteral("https://github.com/octo/widgets/pull/%1").arg(number)},
                {"state", "OPEN"},
                {"title", "Work"},
                {"isDraft", false},
                {"headRefName", "work"},
                {"headRefOid", commit},
                {"baseRefName", "main"}};
    }
    void write(const QString& name, const QJsonDocument& document) const {
        QFile file(directory_.filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(document.toJson());
    }
    QString git(const QStringList& arguments) const {
        QProcess process;
        process.start("git", QStringList{"-C", directory_.path(), "-c", "user.name=Test", "-c",
                                         "user.email=test@example.com"} +
                                 arguments);
        process.waitForFinished();
        return QString::fromUtf8(process.readAllStandardOutput());
    }

    QTemporaryDir directory_;
};

QList<int> numbersOf(const QJsonObject& snapshot) {
    QList<int> numbers;
    for (const auto& row : snapshot.value("rows").toArray())
        numbers.append(row.toObject().value("number").toInt());
    return numbers;
}
#endif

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
        QVERIFY(!known.contains("unread"));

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
            QVERIFY(!kept.contains("unread"));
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
