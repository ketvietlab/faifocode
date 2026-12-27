// SPDX-License-Identifier: MPL-2.0
// What Attention keeps of a pull request, from the Engine's GitHub reads to the followed rows.
#include "../daemon/PullRequestCheckout.h"
#include "app/WorkspacePullRequestFeed.h"
#include "attention/AttentionPullRequests.h"

#include <QtTest>

using namespace faifocode;
using namespace faifocode::attention;

#ifndef Q_OS_WIN
namespace {

using daemon::fixtures::Checkout;
using daemon::workspace_pull_requests::settleRead;

// The Engine's snapshot of one scope and the tracker that reads it.
class Followed final {
  public:
    explicit Followed(const FollowedScope& scope) : scope_(scope) {
        tracker_.setCall([this](const QString&, const QString&, PullRequestTracker::Reply reply) {
            reply_ = std::move(reply);
        });
        tracker_.setReady(true);
        tracker_.follow({scope});
    }

    // One read of the Engine, its notice, and the desktop's question after it.
    void take(const QJsonObject& read) { hold(settleRead(snapshot_, read)); }
    // The same for a snapshot that did not come from a full read.
    void hold(const QJsonObject& snapshot) {
        snapshot_ = snapshot;
        tracker_.noteChanged(scope_.kind, scope_.id);
        auto reply = snapshot_;
        reply.insert("ok", true);
        std::exchange(reply_, {})(reply, {});
    }
    // The Engine started again and knows nothing; the desktop kept its rows.
    void restartEngine() { snapshot_ = {}; }
    [[nodiscard]] const QJsonObject& snapshot() const { return snapshot_; }

    [[nodiscard]] QList<qint64> numbers() const {
        QList<qint64> result;
        for (const auto& scope : tracker_.scopes())
            for (const auto& row : scope.rows)
                result.append(row.number);
        std::ranges::sort(result);
        return result;
    }
    // The only row; an empty one when there is another number of them.
    [[nodiscard]] WorkspacePullRequest row() const {
        const auto scopes = tracker_.scopes();
        return scopes.size() == 1 && scopes.constFirst().rows.size() == 1
                   ? scopes.constFirst().rows.constFirst()
                   : WorkspacePullRequest{};
    }
    [[nodiscard]] bool stale() const {
        const auto scopes = tracker_.scopes();
        return !scopes.isEmpty() && scopes.constFirst().stale;
    }

  private:
    FollowedScope scope_;
    PullRequestTracker tracker_;
    PullRequestTracker::Reply reply_;
    QJsonObject snapshot_;
};

const FollowedScope conversation{"checkout:/w", "conversation", "s1", "/w"};
using Numbers = QList<qint64>;

} // namespace
#endif

class AttentionPullRequestReadsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#endif
    }

#ifndef Q_OS_WIN
    void restarted_data() {
        QTest::addColumn<bool>("restarted");
        QTest::newRow("same engine") << false;
        QTest::newRow("engine started again") << true;
    }

    // The checkout has a new commit and its pull request cannot be read there: the answer is empty
    // and stale, and what was read at the old commit is gone all the same.
    void aCommitLeftBehindIsDropped_data() { restarted_data(); }
    void aCommitLeftBehindIsDropped() {
        QFETCH(const bool, restarted);
        Checkout checkout;
        Followed followed(conversation);
        checkout.list({4});
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{4});

        checkout.commit();
        checkout.list({4}, {4});
        if (restarted)
            followed.restartEngine();
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{});

        checkout.list({4});
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{4});
    }

    // At the same commit a failed read says nothing about the pull request: it stays, as stale,
    // until GitHub no longer lists it.
    void aLinkedPullRequestStaysUntilItIsGone_data() { restarted_data(); }
    void aLinkedPullRequestStaysUntilItIsGone() {
        QFETCH(const bool, restarted);
        Checkout checkout;
        Followed followed(conversation);
        checkout.list({4, 5});
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), (Numbers{4, 5}));

        for (const auto& failing : {QList<int>{5}, QList<int>{4}, QList<int>{4, 5}}) {
            if (restarted)
                followed.restartEngine();
            checkout.list({4, 5}, failing);
            followed.take(checkout.read());
            QCOMPARE(followed.numbers(), (Numbers{4, 5}));
            QVERIFY(followed.stale());
        }
        if (restarted)
            followed.restartEngine();
        checkout.list({4}, {4});
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{4});
        checkout.list({});
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{});
    }

    // The state and checks were read and the review, the conflict and the comments were not. What
    // was verified of the same commit stays, as stale, until an answer says otherwise.
    void whatARowWasReadWithoutStays_data() { restarted_data(); }
    void whatARowWasReadWithoutStays() {
        QFETCH(const bool, restarted);
        using Known = std::optional<bool>;
        const QStringList times{"2026-12-20T10:00:00Z"};
        Checkout checkout;
        Followed followed(conversation);
        const auto take = [&] {
            if (restarted)
                followed.restartEngine();
            followed.take(checkout.read());
        };
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        take();
        QVERIFY(!followed.stale());

        checkout.unreview();
        for (int read = 0; read < 2; ++read) {
            take();
            QCOMPARE(followed.row().conflict, Known(true));
            QCOMPARE(followed.row().changesRequested, Known(true));
            QCOMPARE(followed.row().commentTimes, times);
            QCOMPARE(followed.row().ci, WorkspacePullRequest::Ci::Passed);
            QVERIFY(followed.stale());
        }

        // Each fact by itself: the review was withdrawn, the conflict is still being worked out.
        checkout.review(checkout.head, "UNKNOWN", {});
        take();
        QCOMPARE(followed.row().conflict, Known(true));
        QCOMPARE(followed.row().changesRequested, Known(false));
        QVERIFY(followed.stale());
        checkout.review(checkout.head, "MERGEABLE", {});
        take();
        QCOMPARE(followed.row().conflict, Known(false));
        QVERIFY(!followed.stale());
        // Nor does a verified "none" turn back into what was known before it.
        checkout.unreview();
        take();
        QCOMPARE(followed.row().conflict, Known(false));
        QCOMPARE(followed.row().changesRequested, Known(false));

        // Another commit: the review and the conflict of the old one say nothing about it.
        checkout.review(checkout.head, "CONFLICTING");
        take();
        QCOMPARE(followed.row().conflict, Known(true));
        checkout.commit();
        checkout.list({4});
        checkout.unreview();
        take();
        QCOMPARE(followed.row().head, checkout.head);
        QCOMPARE(followed.row().conflict, Known());
        QCOMPARE(followed.row().changesRequested, Known());
        QCOMPARE(followed.row().commentTimes, times);
    }

    // After a start the team monitor may answer before a full read. Its batch has the review, the
    // conflict and the comments as well, so what the desktop kept is replaced and nothing is stale.
    void theMonitorVerifiesWhatItsBatchRead() {
        Checkout checkout;
        Followed followed({"team:7", "team", "7", {}});
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        followed.take(checkout.readTeam({4}));
        QCOMPARE(followed.row().conflict, std::optional<bool>(true));
        QCOMPARE(followed.row().changesRequested, std::optional<bool>(true));

        followed.restartEngine();
        checkout.review(checkout.head, "MERGEABLE", {});
        followed.hold(checkout.monitorTeam(followed.snapshot(), {4}));
        QCOMPARE(followed.row().conflict, std::optional<bool>(false));
        QCOMPARE(followed.row().changesRequested, std::optional<bool>(false));
        QCOMPARE(followed.row().commentTimes, QStringList{"2026-12-20T10:00:00Z"});
        // The Engine had no comments left: these are the ones the monitor read.
        const auto rows = followed.snapshot().value("rows").toArray();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toObject().value("comment_times").toArray().size(), 1);
        QVERIFY(!followed.stale());
    }

    // The same while its batch fails: a pull request read by itself has its checks alone. What the
    // desktop kept stays, and stays stale.
    void theMonitorAloneTakesNothingAway() {
        Checkout checkout;
        Followed followed({"team:7", "team", "7", {}});
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        followed.take(checkout.readTeam({4}));
        QCOMPARE(followed.row().conflict, std::optional<bool>(true));

        followed.restartEngine();
        checkout.unreview();
        followed.hold(checkout.monitorTeam(followed.snapshot(), {4}));
        QCOMPARE(followed.row().conflict, std::optional<bool>(true));
        QCOMPARE(followed.row().changesRequested, std::optional<bool>(true));
        QCOMPARE(followed.row().commentTimes.size(), 1);
        QVERIFY(followed.stale());
    }

    // A full read got nothing and the monitor then got the checks alone. The review, the conflict
    // and the comments are still the ones of an earlier read, however often the monitor answers.
    void theMonitorDoesNotMakeUpForAFailedRead_data() { restarted_data(); }
    void theMonitorDoesNotMakeUpForAFailedRead() {
        QFETCH(const bool, restarted);
        using Known = std::optional<bool>;
        Checkout checkout;
        Followed followed({"team:7", "team", "7", {}});
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        followed.take(checkout.readTeam({4}));
        QVERIFY(!followed.stale());

        if (restarted)
            followed.restartEngine();
        checkout.list({4}, {4});
        checkout.unreview();
        const auto failed = checkout.readTeam({4});
        QCOMPARE(failed.value("rows"), QJsonValue(QJsonArray{}));
        QCOMPARE(failed.value("unanswered").toArray().size(), 1);
        followed.take(failed);
        QVERIFY(followed.stale());

        checkout.list({4});
        for (int read = 0; read < 2; ++read) {
            followed.hold(checkout.monitorTeam(followed.snapshot(), {4}));
            QCOMPARE(followed.row().ci, WorkspacePullRequest::Ci::Passed);
            QCOMPARE(followed.row().conflict, Known(true));
            QCOMPARE(followed.row().changesRequested, Known(true));
            QCOMPARE(followed.row().commentTimes.size(), 1);
            QVERIFY(followed.stale());
            // The pull request list shows the state and checks alone, and those were read.
            QVERIFY(followed.snapshot().value("checks_verified").toBool());
        }

        checkout.review(checkout.head, "MERGEABLE", {});
        followed.take(checkout.readTeam({4}));
        QCOMPARE(followed.row().conflict, Known(false));
        QCOMPARE(followed.row().changesRequested, Known(false));
        QVERIFY(!followed.stale());
        // Now there is a whole read to rely on.
        followed.hold(checkout.monitorTeam(followed.snapshot(), {4}));
        QVERIFY(!followed.stale());
    }

    // The monitor is the first to see a new commit: its batch still told of the old one, the checks
    // are of the new one. Nobody read its review or its conflict yet.
    void theMonitorDoesNotVerifyANewCommit() {
        using Known = std::optional<bool>;
        Checkout checkout;
        Followed followed({"team:7", "team", "7", {}});
        checkout.list({4});
        checkout.review(checkout.head, "CONFLICTING");
        followed.take(checkout.readTeam({4}));
        QVERIFY(!followed.stale());

        checkout.commit();
        checkout.list({4});
        for (int read = 0; read < 2; ++read) {
            followed.hold(checkout.monitorTeam(followed.snapshot(), {4}));
            QCOMPARE(followed.row().head, checkout.head);
            QCOMPARE(followed.row().conflict, Known());
            QCOMPARE(followed.row().changesRequested, Known());
            QCOMPARE(followed.row().commentTimes.size(), 1);
            QVERIFY(followed.stale());
        }

        checkout.review(checkout.head, "MERGEABLE");
        followed.take(checkout.readTeam({4}));
        QCOMPARE(followed.row().conflict, Known(false));
        QCOMPARE(followed.row().changesRequested, Known(true));
        QVERIFY(!followed.stale());
    }

    // GitHub cannot be asked at all. The checkout still says which commit it is at.
    void anUnavailableGitHubKeepsOnlyThePresentCommit_data() { restarted_data(); }
    void anUnavailableGitHubKeepsOnlyThePresentCommit() {
        QFETCH(const bool, restarted);
        Checkout checkout;
        Followed followed(conversation);
        checkout.list({4});
        followed.take(checkout.read());

        checkout.unlist();
        if (restarted)
            followed.restartEngine();
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{4});
        QVERIFY(followed.stale());

        checkout.commit();
        followed.take(checkout.read());
        QCOMPARE(followed.numbers(), Numbers{});
    }

    // A verified absence is not forgotten when the next read fails before the desktop asked.
    void aMissedAnswerIsNotLost() {
        Checkout checkout;
        checkout.list({});
        const auto none = settleRead({}, checkout.read());
        checkout.unlist();
        const auto failed = settleRead(none, checkout.read());
        QCOMPARE(failed.value("freshness").toString(), QStringLiteral("unavailable"));
        QCOMPARE(failed.value("rows"), QJsonValue(QJsonArray{}));
        QCOMPARE(failed.value("unanswered"), QJsonValue(QJsonArray{}));
    }

    // A team's links are the ones its tasks record: #5 leaves with its task, #4 stays unread.
    void aTeamKeepsWhatItsTasksRecord() {
        Checkout checkout;
        Followed followed({"team:7", "team", "7", {}});
        checkout.list({4, 5});
        followed.take(checkout.readTeam({4, 5}));
        QCOMPARE(followed.numbers(), (Numbers{4, 5}));

        followed.restartEngine();
        checkout.list({4, 5}, {5});
        followed.take(checkout.readTeam({4, 5}));
        QCOMPARE(followed.numbers(), (Numbers{4, 5}));

        followed.restartEngine();
        checkout.list({4, 5}, {4, 5});
        followed.take(checkout.readTeam({4}));
        QCOMPARE(followed.numbers(), Numbers{4});
        QVERIFY(followed.stale());
    }
#endif
};

QTEST_MAIN(AttentionPullRequestReadsTest)
#include "AttentionPullRequestReadsTest.moc"
