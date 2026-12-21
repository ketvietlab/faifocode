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
    void take(const QJsonObject& read) {
        snapshot_ = settleRead(snapshot_, read);
        tracker_.noteChanged(scope_.kind, scope_.id);
        auto reply = snapshot_;
        reply.insert("ok", true);
        std::exchange(reply_, {})(reply, {});
    }
    // The Engine started again and knows nothing; the desktop kept its rows.
    void restartEngine() { snapshot_ = {}; }

    [[nodiscard]] QList<qint64> numbers() const {
        QList<qint64> result;
        for (const auto& scope : tracker_.scopes())
            for (const auto& row : scope.rows)
                result.append(row.number);
        std::ranges::sort(result);
        return result;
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
