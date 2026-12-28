// T-23: a team has up to three reviewers. Each task in review goes to exactly one of them, two
// tasks are reviewed at the same time, a task's next round goes to the reviewer of its last
// one, and a reviewer that leaves hands its reviews over. With none, the leader reviews. The
// coordinator runs on a real journal with a fake runtime; no provider is started.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRemoteView.h"

#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;
using namespace team_test;

class TeamReviewersTest final : public QObject {
    Q_OBJECT

    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    QString created(const QString& title, const QString& owner) {
        QString id;
        if (!teams_
                 ->createTask(team_, {.title = title, .lane = "Web", .criteria = {"Adds an item"}},
                              "lead", &id)
                 .ok() ||
            !teams_->assignTask(team_, id, owner, "lead").ok() ||
            !teams_->moveTask(team_, id, state::inProgress, owner).ok())
            return {};
        return id;
    }
    QString inReview(const QString& title, const QString& owner) {
        const QString id = created(title, owner);
        if (id.isEmpty() || !teams_->moveTask(team_, id, state::inReview, owner).ok())
            return {};
        return id;
    }
    bool addReviewer(const QString& session) {
        return teams_
            ->addMember(team_, {.sessionId = session, .role = role::reviewer, .name = session},
                        "user")
            .ok();
    }
    const Team& team() { return *teams_->team(team_); }
    const Task& task(const QString& id) { return *team().task(id); }
    ReviewSlot slot(const QString& reviewer) {
        const ReviewSlot* found = team().reviewSlot(reviewer);
        return found ? *found : ReviewSlot{};
    }
    QList<TeamMessage> reviewsTo(const QString& session) {
        QList<TeamMessage> result;
        for (const TeamMessage& message : host_.of("review"))
            if (message.toSession == session)
                result.append(message);
        return result;
    }
    void reload() {
        teams_.reset();
        journal_.reset();
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        for (const QString& id : {"rev", "rev2", "rev3", "rev4"})
            host_.add(id, "claude");
        reload();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    // Criterion 1: up to three, refused in words past that; none only when the leader can review.
    void aTeamHasUpToThreeReviewers() {
        Team four = standardTeam();
        four.name = "Four";
        for (const QString& id : {"rev2", "rev3", "rev4"})
            four.members.append({.sessionId = id, .role = role::reviewer, .name = id});
        for (Member& member : four.members)
            member.sessionId = member.sessionId + "-x";
        const auto refused = teams_->create(four, "user");
        QVERIFY(!refused.ok());
        QCOMPARE(refused.error->code, QStringLiteral("role_taken"));
        QCOMPARE(refused.error->message, QStringLiteral("A team has at most three reviewers."));

        // The leader runs on Codex without Full access: it cannot review in the reviewer's place.
        const auto last = teams_->removeMember(team_, "rev", "user");
        QCOMPARE(last.error.value_or(TeamError{}).code, QStringLiteral("reviewer_unsupported"));
        QVERIFY(last.error->message.contains("the leader reviews"));
        QVERIFY(addReviewer("rev2"));
        QCOMPARE(team().count(role::reviewer), 2);
        QCOMPARE(team().reviews.size(), 2);
        QVERIFY(addReviewer("rev3"));
        QCOMPARE(team().count(role::reviewer), 3);
        QCOMPARE(team().reviews.size(), 3);
        const auto fourth = teams_->addMember(
            team_, {.sessionId = "rev4", .role = role::reviewer, .name = "rev4"}, "user");
        QCOMPARE(fourth.error.value_or(TeamError{}).code, QStringLiteral("role_taken"));
        QVERIFY(fourth.error->message.contains("three reviewers"));
        QVERIFY(teams_->removeMember(team_, "rev", "user").ok());
        QVERIFY(teams_->removeMember(team_, "rev3", "user").ok());
        QCOMPARE(team().count(role::reviewer), 1);
        QCOMPARE(team().reviews.size(), 1);
        QCOMPARE(team().reviews.first().reviewer, QStringLiteral("rev2"));
        QVERIFY(!team().paused);
    }

    // Three reviewers review three tasks at once; one that finishes takes queued work from the
    // busiest other one, never a task it did not review in a later round.
    void threeReviewersShareTheQueue() {
        QVERIFY(addReviewer("rev2"));
        QVERIFY(addReviewer("rev3"));
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        const QString three = inReview("Three", "dev1");
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(slot("rev3").reviewing, three);
        const QString four = inReview("Four", "dev2");
        const QString five = inReview("Five", "dev1");
        QCOMPARE(slot("rev").queue, QStringList{four});
        QCOMPARE(slot("rev2").queue, QStringList{five});
        QVERIFY(slot("rev3").queue.isEmpty());
        finishReview(*teams_, "rev3", "Fine.\nVerdict: no findings", true);
        QCOMPARE(task(three).state, state::ready);
        // The idle one takes the first queue's waiting task; the other queue keeps its own.
        QCOMPARE(slot("rev3").reviewing, four);
        QVERIFY(slot("rev").queue.isEmpty());
        QCOMPARE(slot("rev2").queue, QStringList{five});
        reload();
        QCOMPARE(slot("rev3").reviewing, four);
        QCOMPARE(slot("rev2").queue, QStringList{five});
    }

    // Criterion 2: the idle one first, else the shorter queue; two reviews at the same time.
    void twoReviewersReviewTwoTasksAtOnce() {
        QVERIFY(addReviewer("rev2"));
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(reviewsTo("rev").size(), 1);
        QCOMPARE(reviewsTo("rev2").size(), 1);
        QCOMPARE(reviewsTo("rev2").first().taskId, two);
        QCOMPARE(task(one).reviewer, QStringLiteral("rev"));
        QCOMPARE(task(two).reviewer, QStringLiteral("rev2"));
        // Both busy with one each: the first to join takes the tie, then the other.
        const QString three = inReview("Three", "dev1");
        const QString four = inReview("Four", "dev2");
        QCOMPARE(slot("rev").queue, QStringList{three});
        QCOMPARE(slot("rev2").queue, QStringList{four});
        // ADR 0116: a phone's row names each reviewer's own task, never a queued one, and a
        // review that ends and the next that starts raise the revision it reads by.
        const remote::Ids ids{[](const QString&) { return QStringLiteral("repo"); },
                              [](const QString&) { return QStringLiteral("wt"); }};
        const auto statuses = [&] {
            const QJsonObject json = teams_->teamJson(*teams_->team(team_));
            QStringList result;
            for (const auto& value : remote::summary(json, ids).value("members").toArray()) {
                const QJsonObject member = value.toObject();
                if (member.value("role").toString() == role::reviewer)
                    result.append(member.value("session_id").toString() + "=" +
                                  member.value("status_task").toString());
            }
            result.sort();
            return result;
        };
        QCOMPARE(statuses(), (QStringList{"rev2=" + two, "rev=" + one}));
        const qint64 known = team().revision;
        // Each answer frees only its reviewer.
        finishReview(*teams_, "rev2", "Fine.\nVerdict: no findings", true);
        QVERIFY(team().revision > known);
        QCOMPARE(statuses(), (QStringList{"rev2=" + four, "rev=" + one}));
        QCOMPARE(task(two).state, state::ready);
        QCOMPARE(slot("rev2").reviewing, four);
        QCOMPARE(slot("rev").reviewing, one);
        // The state survives a restart.
        reload();
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").queue, QStringList{three});
        QCOMPARE(slot("rev2").reviewing, four);
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        QCOMPARE(task(one).state, state::ready);
        QCOMPARE(slot("rev").reviewing, three);
    }

    void aNewReviewerAndAReviewerThatFinishesTakeQueuedTasks() {
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        const QString three = inReview("Three", "dev1");
        QVERIFY(!one.isEmpty());
        QVERIFY(!two.isEmpty());
        QVERIFY(!three.isEmpty());
        const QString firstRequest = slot("rev").message;
        QVERIFY(!firstRequest.isEmpty());
        QCOMPARE(slot("rev").queue, (QStringList{two, three}));

        QVERIFY(addReviewer("rev2"));
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").message, firstRequest);
        QCOMPARE(slot("rev").queue, QStringList{three});
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(reviewsTo("rev").size(), 1);
        QCOMPARE(reviewsTo("rev2").size(), 1);

        const QString secondRequest = slot("rev2").message;
        finishReview(*teams_, "rev2", "Fine.\nVerdict: no findings", true);
        QCOMPARE(task(two).state, state::ready);
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").message, firstRequest);
        QVERIFY(slot("rev").queue.isEmpty());
        QCOMPARE(slot("rev2").reviewing, three);
        QCOMPARE(reviewsTo("rev2").size(), 2);
        QCOMPARE(reviewsTo("rev2").last().taskId, three);

        reload();
        teams_->reviewFinished("rev2", secondRequest, "Verdict: no findings", true);
        QCOMPARE(slot("rev2").reviewing, three);
        finishReview(*teams_, "rev2", "Fine.\nVerdict: no findings", true);
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        for (const QString& id : {one, two, three}) {
            QCOMPARE(task(id).state, state::ready);
            QCOMPARE(task(id).round, 1);
            QVERIFY(!team().reviewPending(id));
        }
        QCOMPARE(reviewsTo("rev").size(), 1);
        QCOMPARE(reviewsTo("rev2").size(), 2);
    }

    void aRemovedReviewerHandsBackWorkWhileItsDiffIsPending() {
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        QVERIFY(!one.isEmpty());
        QVERIFY(!two.isEmpty());
        const QString firstRequest = slot("rev").message;

        host_.holdAnswers = true;
        QVERIFY(addReviewer("rev2"));
        QCOMPARE(slot("rev2").queue, QStringList{two});
        QVERIFY(slot("rev2").reviewing.isEmpty());
        QCOMPARE(task(two).round, 0);
        QVERIFY(teams_->removeMember(team_, "rev2", "user").ok());
        QCOMPARE(slot("rev").queue, QStringList{two});
        host_.holdAnswers = false;
        host_.answer();

        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").message, firstRequest);
        QCOMPARE(reviewsTo("rev").size(), 1);
        QVERIFY(reviewsTo("rev2").isEmpty());
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        QCOMPARE(slot("rev").reviewing, two);
        QCOMPARE(task(two).round, 1);
        QCOMPARE(reviewsTo("rev").size(), 2);
    }

    void aNewReviewerLeavesTheOtherReviewersPendingDiffInPlace() {
        host_.holdAnswers = true;
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        QVERIFY(!one.isEmpty());
        QVERIFY(!two.isEmpty());
        QVERIFY(slot("rev").reviewing.isEmpty());
        QCOMPARE(slot("rev").queue, (QStringList{one, two}));

        QVERIFY(addReviewer("rev2"));
        QCOMPARE(slot("rev").queue, QStringList{one});
        QCOMPARE(slot("rev2").queue, QStringList{two});
        host_.holdAnswers = false;
        host_.answer();
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(reviewsTo("rev").size(), 1);
        QCOMPARE(reviewsTo("rev2").size(), 1);
    }

    void aRestartRebalancesPreviouslySavedQueues() {
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        QVERIFY(!one.isEmpty());
        QVERIFY(!two.isEmpty());
        const QString firstRequest = slot("rev").message;

        host_.holdAnswers = true;
        QVERIFY(addReviewer("rev2"));
        // Emulate a journal written before new reviewers could take another queue's work.
        Team legacy = team();
        legacy.reviewSlot("rev")->queue = {two};
        legacy.reviewSlot("rev2")->queue.clear();
        ++legacy.revision;
        QVERIFY(
            journal_->saveTeam(team_, team().revision, toJson(legacy), legacy.memberSessions()));

        host_.holdAnswers = false;
        reload();
        host_.answer();
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").message, firstRequest);
        QVERIFY(slot("rev").queue.isEmpty());
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(reviewsTo("rev").size(), 1);
        QCOMPARE(reviewsTo("rev2").size(), 1);
    }

    // Criterion 3: the next round goes to the last round's reviewer, even when the other idles.
    void theNextRoundGoesToTheLastRoundsReviewer() {
        QVERIFY(addReviewer("rev2"));
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        finishReview(*teams_, "rev2", "api/x.txt:1 high: wrong.\nVerdict: findings", false);
        QCOMPARE(task(two).state, state::inProgress);
        const QString three = inReview("Three", "dev1");
        QCOMPARE(slot("rev2").reviewing, three);
        finishReview(*teams_, "rev", "Fine.\nVerdict: no findings", true);
        QVERIFY(slot("rev").reviewing.isEmpty());
        QVERIFY(teams_->moveTask(team_, two, state::inReview, "dev2").ok());
        QCOMPARE(slot("rev2").queue, QStringList{two});
        QVERIFY(slot("rev").reviewing.isEmpty());
        QVERIFY(slot("rev").queue.isEmpty());
        // Once that reviewer is gone, the other one takes it.
        QVERIFY(teams_->removeMember(team_, "rev2", "user").ok());
        QCOMPARE(slot("rev").reviewing, three);
        QCOMPARE(slot("rev").queue, QStringList{two});
    }

    // Criterion 4: the review in flight is sent again first and not counted, the queue
    // follows, and the late answer of the reviewer that left changes nothing.
    void aRemovedReviewerHandsItsReviewsOver() {
        QVERIFY(addReviewer("rev2"));
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        const QString three = inReview("Three", "dev1");
        QCOMPARE(slot("rev").reviewing, one);
        QCOMPARE(slot("rev").queue, QStringList{three});
        const QString late = slot("rev").message;
        QCOMPARE(task(one).round, 1);
        QVERIFY(teams_->removeMember(team_, "rev", "user").ok());
        QCOMPARE(task(one).round, 0);
        QCOMPARE(task(one).state, state::inReview);
        QCOMPARE(slot("rev2").reviewing, two);
        QCOMPARE(slot("rev2").queue, (QStringList{one, three}));
        teams_->reviewFinished("rev", late, "Verdict: no findings", true);
        QCOMPARE(task(one).state, state::inReview);
        // No task in review is left without a reviewer.
        for (const Task& entry : team().tasks)
            if (entry.state == state::inReview)
                QVERIFY(team().reviewSlotOf(entry.id));
        finishReview(*teams_, "rev2", "Fine.\nVerdict: no findings", true);
        QCOMPARE(slot("rev2").reviewing, one);
        QVERIFY(reviewsTo("rev2").last().body.contains("(round 1 of 2)"));
        QCOMPARE(task(one).round, 1);
    }

    // A deleted reviewer of two leaves without pausing the team.
    void aDeletedReviewerOfTwoDoesNotPauseTheTeam() {
        QVERIFY(addReviewer("rev2"));
        const QString one = inReview("One", "dev1");
        teams_->conversationDeleted("rev");
        QVERIFY(!team().paused);
        QCOMPARE(slot("rev2").reviewing, one);
        QCOMPARE(task(one).round, 1);
        QCOMPARE(reviewsTo("rev2").size(), 1);
    }

    // A team without a reviewer: its leader holds the one review slot and reviews in its own
    // conversation, where it is; its verdict moves the task as a reviewer's does, sealed as the
    // leader's review. The slot survives a restart.
    void theLeaderReviewsWhenTheTeamHasNoReviewer() {
        host_.add("lead", "claude");
        QVERIFY(teams_->removeMember(team_, "rev", "user").ok());
        QCOMPARE(team().count(role::reviewer), 0);
        QVERIFY(!team().paused);
        QCOMPARE(team().reviews.size(), 1);
        QCOMPARE(team().reviews.first().reviewer, QStringLiteral("lead"));
        QCOMPARE(TeamCoordinator::reviewerFor(team(), "dev1"), QStringLiteral("lead"));

        const QString one = inReview("One", "dev1");
        QCOMPARE(slot("lead").reviewing, one);
        QCOMPARE(reviewsTo("lead").size(), 1);
        const TeamMessage request = reviewsTo("lead").first();
        QVERIFY(request.expectReply);
        QVERIFY(request.pointAt.isEmpty());
        QVERIFY(request.body.startsWith("The team has no reviewer, so you review this task"));

        reload();
        QCOMPARE(slot("lead").reviewing, one);
        finishReview(*teams_, "lead", "Fine.\nVerdict: no findings", true);
        QCOMPARE(task(one).state, state::ready);
        QVERIFY(task(one).acceptance);
        QCOMPARE(task(one).acceptance->source, QStringLiteral("leader_review"));
        QCOMPARE(task(one).acceptance->actor, QStringLiteral("lead"));
        QVERIFY(completion::valid(team(), task(one)));

        // Findings go back to the owner, as a reviewer's do.
        const QString two = inReview("Two", "dev2");
        QCOMPARE(slot("lead").reviewing, two);
        finishReview(*teams_, "lead", "A bug.\nVerdict: findings", false);
        QCOMPARE(task(two).state, state::inProgress);
        QCOMPARE(reviewsTo("dev2").size(), 1);
    }

    // A reviewer that joins takes the leader's reviews over, the one in flight first and
    // asked again as the same round; the leader's late answer changes nothing. The last
    // reviewer that leaves hands them back to the leader.
    void aReviewerTakesTheLeadersReviewsOverAndHandsThemBack() {
        host_.add("lead", "claude");
        QVERIFY(teams_->removeMember(team_, "rev", "user").ok());
        const QString one = inReview("One", "dev1");
        const QString two = inReview("Two", "dev2");
        QCOMPARE(slot("lead").reviewing, one);
        QCOMPARE(slot("lead").queue, QStringList{two});
        const QString late = slot("lead").message;

        QVERIFY(addReviewer("rev2"));
        QVERIFY(!team().reviewSlot("lead"));
        QCOMPARE(team().reviews.size(), 1);
        QCOMPARE(slot("rev2").reviewing, one);
        QCOMPARE(slot("rev2").queue, QStringList{two});
        QCOMPARE(task(one).round, 1);
        teams_->reviewFinished("lead", late, "Verdict: no findings", true);
        QCOMPARE(task(one).state, state::inReview);

        QVERIFY(teams_->removeMember(team_, "rev2", "user").ok());
        QCOMPARE(team().reviews.size(), 1);
        QCOMPARE(slot("lead").reviewing, one);
        QCOMPARE(slot("lead").queue, QStringList{two});
        QCOMPARE(task(one).round, 1);
        QCOMPARE(reviewsTo("lead").size(), 2);
    }

    // A deleted last reviewer leaves the reviews to a leader that can review, without a pause;
    // a leader that cannot leaves the team paused for a reviewer, as before.
    void aDeletedLastReviewerPausesOnlyWhenTheLeaderCannotReview() {
        const QString one = inReview("One", "dev1");
        host_.add("lead", "claude");
        teams_->conversationDeleted("rev");
        QVERIFY(!team().paused);
        QCOMPARE(slot("lead").reviewing, one);

        init();
        inReview("Two", "dev1");
        teams_->conversationDeleted("rev");
        QVERIFY(team().paused);
        QCOMPARE(team().pausedReason, QStringLiteral("empty_role"));
        QVERIFY(team().reviews.isEmpty());
    }

    // Criterion 5: "reviewer" names the reviewer of the sender's work, or no one.
    void theReviewerOfAMemberIsTheOneOfItsTasks() {
        QCOMPARE(TeamCoordinator::reviewerFor(team(), "dev1"), QStringLiteral("rev"));
        QVERIFY(addReviewer("rev2"));
        QVERIFY(TeamCoordinator::reviewerFor(team(), "dev1").isEmpty());
        inReview("One", "dev1");
        inReview("Two", "dev2");
        QCOMPARE(TeamCoordinator::reviewerFor(team(), "dev1"), QStringLiteral("rev"));
        QCOMPARE(TeamCoordinator::reviewerFor(team(), "dev2"), QStringLiteral("rev2"));
        // The leader owns no task: not clear.
        QVERIFY(TeamCoordinator::reviewerFor(team(), "lead").isEmpty());
        // A developer with work at both: not clear.
        const QString three = inReview("Three", "dev1");
        finishReview(*teams_, "rev2", "Fine.\nVerdict: no findings", true);
        QVERIFY(!three.isEmpty());
        QCOMPARE(slot("rev2").reviewing, three);
        QVERIFY(TeamCoordinator::reviewerFor(team(), "dev1").isEmpty());
    }
};

QTEST_GUILESS_MAIN(TeamReviewersTest)
#include "TeamReviewersTest.moc"
