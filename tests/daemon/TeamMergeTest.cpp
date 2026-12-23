// ADR 0114 §5 and open point 3: who merges a reviewed task, the dependency order and the
// ancestor check. The coordinator cases use a fake runtime; the end-to-end case a temporary
// Git repository and the scripted fake providers. No provider quota, no hosting service.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

} // namespace

class TeamMergeTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    QString task(const QString& title, const QStringList& depends = {}) {
        QString id;
        (void)teams_->createTask(team_, {.title = title, .lane = "Web", .dependsOn = depends},
                                 "lead", &id);
        return id;
    }
    // Assigned to `owner`, reviewed and passed.
    void pass(const QString& id, const QString& owner) {
        QVERIFY(teams_->assignTask(team_, id, owner, "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, owner).ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, owner).ok());
        QCOMPARE(firstReviews(*teams_->team(team_)).reviewing, id);
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
    }
    const Team& team() { return *teams_->team(team_); }
    const Task& get(const QString& id) { return *team().task(id); }
    QList<const Decision*> merges() {
        QList<const Decision*> result;
        for (const Decision& decision : team().decisions)
            if (decision.kind == "merge")
                result.append(&decision);
        return result;
    }
    int updates(const QString& kind) {
        int count = 0;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            count += update.kind == kind ? 1 : 0;
        return count;
    }

    // Whether the newest update of this kind wakes the leader.
    bool actionable(const QString& kind) {
        std::optional<TeamUpdateRecord> newest;
        for (const TeamUpdateRecord& update : journal_->teamUpdates(team_, false, 300))
            if (update.kind == kind && (!newest || update.id > newest->id))
                newest = update;
        return newest && newest->actionable;
    }

    struct Ready {
        QString teamId;
        QString repository;
        QString worktree;
        QString branch;
    };
    static QJsonObject readTeam(agent_test::Fixture& fixture, const QString& teamId) {
        return fixture.host
            ->handleCommand(agent_test::request("team.get", {{"team_id", teamId}}), "desktop-test")
            .value("team")
            .toObject();
    }
    // Reads the team, which asks git about its ready tasks, and reads it again once git has
    // answered: the daemon asks off its event loop.
    static QString settledStateOf(agent_test::Fixture& fixture, const QString& teamId) {
        (void)readTeam(fixture, teamId);
        if (!QTest::qWaitFor([&] { return !fixture.host->teamChecksPending(); }, 30000))
            return QStringLiteral("git did not answer");
        return stateOf(fixture, teamId);
    }
    static QString stateOf(agent_test::Fixture& fixture, const QString& teamId) {
        return readTeam(fixture, teamId)
            .value("tasks")
            .toArray()
            .first()
            .toObject()
            .value("state")
            .toString();
    }
    // A real repository with one task committed, reviewed with no findings and ready.
    void readyOnARealRepository(agent_test::Fixture& fixture, Ready& ready) {
        QVERIFY(fixture.open(true));
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"config", "protocol.https.allow", "never"});
        git(repository, {"remote", "add", "origin", "https://github.com/example/project.git"});
        git(repository, {"commit", "-q", "--allow-empty", "-m", "start"});
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"merge_policy", "user"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonArray members = created.value("team").toObject().value("members").toArray();
        const QString teamId = created.value("team").toObject().value("id").toString();
        const QString developer = members.at(1).toObject().value("session_id").toString();
        QVERIFY(command("team.task.create", {{"team_id", teamId}, {"title", "Cart no-findings"}})
                    .value("ok")
                    .toBool());
        const QJsonObject assigned = command(
            "team.task.assign", {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        const QJsonObject task = assigned.value("task").toObject();
        const QString worktree = task.value("worktree").toString();
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") >= 1, 8000);
        QVERIFY(fixture
                    .agents(developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "in_progress"}})
                    .value("ok")
                    .toBool());
        QFile file(QDir(worktree).filePath("cart.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("cart\n");
        file.close();
        git(worktree, {"add", "cart.txt"});
        git(worktree, {"commit", "-q", "-m", "Cart"});
        QVERIFY(fixture
                    .agents(developer, "agents.team_task_update",
                            {{"task_id", "T-1"}, {"state", "in_review"}})
                    .value("ok")
                    .toBool());
        ready.teamId = teamId;
        ready.repository = repository;
        ready.worktree = worktree;
        ready.branch = task.value("branch").toString();
        const auto read = [&] {
            return command("team.get", {{"team_id", teamId}}).value("team").toObject();
        };
        const auto state = [&] {
            return read().value("tasks").toArray().first().toObject().value("state").toString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("ready"), 10000);
        QCOMPARE(read().value("open_decisions").toInt(), 1);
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
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    void underTheLeaderAPassedTaskIsTheLeadersToMergeWithoutAQuestion() {
        const QString id = task("Cart");
        pass(id, "dev1");
        QVERIFY(merges().isEmpty());
        QCOMPARE(updates("merge_ready"), 1);
        QVERIFY(get(id).mergeOffered);
        // Not merged yet: a turn end changes nothing.
        teams_->memberTurnEnded("dev1");
        QCOMPARE(get(id).state, state::ready);
        host_.merged.insert(id);
        teams_->memberTurnEnded("lead");
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(updates("goal_reached"), 1);
    }

    void underTheUserOneDecisionAllowsExactlyThatMerge_data() {
        QTest::addColumn<bool>("batch");
        QTest::newRow("legacy") << false;
        QTest::newRow("batch") << true;
    }

    void underTheUserOneDecisionAllowsExactlyThatMerge() {
        QFETCH(bool, batch);
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QCOMPARE(merges().size(), 1);
        QCOMPARE(merges().first()->question, QStringLiteral("Merge T-1 \"Cart\"?"));
        QCOMPARE(merges().first()->choices.last(), leaderMergesChoice);
        QVERIFY(!get(id).leaderMayMerge);
        host_.messages.clear();
        const QString decisionId = merges().first()->id;
        const auto result =
            batch ? teams_->answerDecisions(
                        team_,
                        {QJsonObject{{"decision_id", decisionId}, {"answer", leaderMergesChoice}}},
                        "user", nullptr, nullptr)
                  : teams_->answerDecision(team_, decisionId, leaderMergesChoice, "user");
        QVERIFY(result.ok());
        QVERIFY(get(id).leaderMayMerge);
        QCOMPARE(host_.of("decision").size(), 1);
        QCOMPARE(host_.of("decision").first().toSession, QStringLiteral("lead"));
    }

    void aTaskWaitsForItsDependenciesUnderEitherSetting() {
        for (const QString& policy : {QStringLiteral("leader"), QStringLiteral("user")}) {
            init();
            QVERIFY(teams_->update(team_, {{"merge_policy", policy}}, "user").ok());
            const QString first = task("Api");
            const QString second = task("Cart");
            // The dependent review assesses the dependency's committed head;
            // completion of that same head must only release the merge gate.
            pass(first, "dev1");
            // The leader makes Cart depend on Api while Cart is already under way.
            QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
            QVERIFY(teams_->moveTask(team_, second, state::inProgress, "dev2").ok());
            QVERIFY(teams_->updateTask(team_, second, {{"depends_on", QJsonArray{first}}}, "lead")
                        .ok());
            QVERIFY(teams_->moveTask(team_, second, state::inReview, "dev2").ok());
            finishReview(*teams_, "rev", "Verdict: no findings", true);
            QCOMPARE(get(second).state, state::ready);
            QVERIFY2(!get(second).mergeOffered, qPrintable(policy));
            QCOMPARE(merges().size(), policy == "user" ? 1 : 0);
            QVERIFY(get(first).mergeOffered);
            QVERIFY2(!get(second).mergeOffered, qPrintable(policy));
            host_.merged.insert(first);
            teams_->checkMerged(team_);
            QCOMPARE(get(first).state, state::done);
            QVERIFY2(get(second).mergeOffered, qPrintable(policy));
            QCOMPARE(merges().size(), policy == "user" ? 2 : 0);
        }
    }

    // The review stands; only who may merge changes, for a task that already waits too.
    void aChangedSettingAppliesToReadyTasksAndIsLogged() {
        const QString first = task("Api");
        const QString second = task("Cart");
        pass(first, "dev1");
        QVERIFY(merges().isEmpty());
        const TaskAcceptance accepted = *get(first).acceptance;
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        QCOMPARE(updates("merge_policy"), 1);
        // The leader was told to merge it, so it is told that it may not any more.
        QVERIFY(actionable("merge_policy"));
        QCOMPARE(merges().size(), 1);
        QCOMPARE(merges().first()->taskId, first);
        QCOMPARE(merges().first()->state, QStringLiteral("open"));
        QVERIFY(get(first).mergeOffered && !get(first).leaderMayMerge);
        QCOMPARE(get(first).state, state::ready);
        QCOMPARE(get(first).acceptance->context, accepted.context);
        QCOMPARE(get(first).acceptance->at, accepted.at);
        // The same setting again asks nothing again.
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        QCOMPARE(updates("merge_policy"), 1);
        QCOMPARE(merges().size(), 1);
        pass(second, "dev2");
        QCOMPARE(merges().size(), 2);
        QCOMPARE(merges().last()->taskId, second);
    }

    void aChangeToTheLeaderWithdrawsTheQuestionAndOffersTheMerge() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        QVERIFY(!actionable("merge_policy"));
        const QString id = task("Cart");
        pass(id, "dev1");
        const QString asked = merges().first()->id;
        QCOMPARE(updates("merge_ready"), 0);
        QVERIFY(teams_->update(team_, {{"merge_policy", "leader"}}, "user").ok());
        QCOMPARE(merges().size(), 1);
        QCOMPARE(merges().first()->state, QStringLiteral("withdrawn"));
        QVERIFY(!merges().first()->reason.isEmpty());
        QCOMPARE(team().openDecisions(), 0);
        QCOMPARE(updates("merge_ready"), 1);
        QVERIFY(actionable("merge_ready"));
        QVERIFY(get(id).mergeOffered);
        // An answer to the old question grants nothing.
        const auto late = teams_->answerDecision(team_, asked, leaderMergesChoice, "user");
        QVERIFY(!late.ok());
        QCOMPARE(late.error->code, QStringLiteral("decision_closed"));
        QVERIFY(!get(id).leaderMayMerge);
    }

    void aPermissionForOneMergeEndsWithTheSettingItWasGivenUnder() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QVERIFY(
            teams_->answerDecision(team_, merges().first()->id, leaderMergesChoice, "user").ok());
        QVERIFY(get(id).leaderMayMerge);
        QVERIFY(teams_->update(team_, {{"merge_policy", "leader"}}, "user").ok());
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().first()->state, QStringLiteral("answered"));
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().size(), 2);
        QCOMPARE(merges().last()->state, QStringLiteral("open"));
        // Merged as it was reviewed, it is done under the new setting.
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(team().openDecisions(), 0);
    }

    // The offer and the permission were for the review that ended.
    void aTaskReviewedAgainIsOfferedAgain_data() {
        QTest::addColumn<bool>("answered");
        QTest::addColumn<bool>("voided");
        QTest::newRow("open, voided") << false << true;
        QTest::newRow("open, worked on") << false << false;
        QTest::newRow("allowed, voided") << true << true;
        QTest::newRow("allowed, worked on") << true << false;
    }
    void aTaskReviewedAgainIsOfferedAgain() {
        QFETCH(bool, answered);
        QFETCH(bool, voided);
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QCOMPARE(merges().size(), 1);
        if (answered)
            QVERIFY(teams_->answerDecision(team_, merges().first()->id, leaderMergesChoice, "user")
                        .ok());
        if (voided) {
            QVERIFY(teams_->voidReview(team_, id, "It read an old diff.", "lead").ok());
        } else {
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
            QCOMPARE(team().openDecisions(), 0);
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        }
        QVERIFY(!get(id).mergeOffered);
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().first()->state,
                 answered ? QStringLiteral("answered") : QStringLiteral("withdrawn"));
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().size(), 2);
        QCOMPARE(merges().last()->state, QStringLiteral("open"));
    }

    // The offer, the open question and the permission go with the owner and the review.
    void anOwnerWhoLeavesTakesTheMergeOfferAlong_data() {
        QTest::addColumn<bool>("answered");
        QTest::addColumn<bool>("deleted");
        QTest::newRow("open, removed") << false << false;
        QTest::newRow("open, conversation deleted") << false << true;
        QTest::newRow("allowed, removed") << true << false;
        QTest::newRow("allowed, conversation deleted") << true << true;
    }
    void anOwnerWhoLeavesTakesTheMergeOfferAlong() {
        QFETCH(bool, answered);
        QFETCH(bool, deleted);
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QCOMPARE(merges().size(), 1);
        const QString question = merges().first()->id;
        if (answered) {
            QVERIFY(teams_->answerDecision(team_, question, leaderMergesChoice, "user").ok());
            QVERIFY(get(id).leaderMayMerge);
        }
        if (deleted)
            teams_->conversationDeleted("dev1");
        else
            QVERIFY(teams_->removeMember(team_, "dev1", "user").ok());
        QCOMPARE(get(id).state, state::todo);
        QVERIFY(!get(id).acceptance);
        QVERIFY(!get(id).mergeOffered);
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().first()->state,
                 answered ? QStringLiteral("answered") : QStringLiteral("withdrawn"));
        QCOMPARE(team().openDecisions(), 0);
        // An answer that comes late allows nothing.
        QVERIFY(!teams_->answerDecision(team_, question, leaderMergesChoice, "user").ok());
        QVERIFY(!get(id).leaderMayMerge);
        // The next owner's work is reviewed and asked about on its own.
        pass(id, "dev2");
        QVERIFY(get(id).mergeOffered);
        QVERIFY(!get(id).leaderMayMerge);
        QCOMPARE(merges().size(), 2);
        QCOMPARE(merges().last()->state, QStringLiteral("open"));
        QVERIFY(
            teams_->answerDecision(team_, merges().last()->id, leaderMergesChoice, "user").ok());
        QVERIFY(get(id).leaderMayMerge);
    }

    void aChangedSettingOffersOnlyWhatCanBeMerged() {
        const QString first = task("Api");
        const QString second = task("Cart");
        pass(first, "dev1");
        QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, second, state::inProgress, "dev2").ok());
        QVERIFY(
            teams_->updateTask(team_, second, {{"depends_on", QJsonArray{first}}}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, second, state::inReview, "dev2").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(second).state, state::ready);
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        QCOMPARE(merges().size(), 1);
        QCOMPARE(merges().first()->taskId, first);
        QVERIFY(!get(second).mergeOffered);
        // The same update moves the integration branch: the review is lost, so nothing is offered.
        QVERIFY(teams_
                    ->update(team_,
                             {{"merge_policy", "leader"}, {"integration_branch", "release-other"}},
                             "user")
                    .ok());
        QCOMPARE(updates("merge_ready"), 1); // The one before the first change.
        for (const QString& id : {first, second}) {
            QCOMPARE(get(id).state, state::blocked);
            QCOMPARE(get(id).reviewBlock, QStringLiteral("acceptance_stale"));
            QVERIFY(!get(id).mergeOffered);
        }
        QCOMPARE(team().openDecisions(), 0);
    }

    void aMergeByHandMakesTheTaskDoneAndWithdrawsItsDecision() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QCOMPARE(merges().first()->state, QStringLiteral("open"));
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(merges().first()->state, QStringLiteral("withdrawn"));
        QCOMPARE(team().openDecisions(), 0);
    }

    // The session runtime asks git off its event loop and answers later. One question is open
    // for a team at a time; a check asked for meanwhile runs when it is answered.
    void aLateAnswerIsAppliedAndAChecksAskedMeanwhileRunsAfterIt() {
        const QString id = task("Cart");
        pass(id, "dev1");
        host_.holdAnswers = true;
        host_.asked = 0;
        teams_->checkMerged(team_);
        QVERIFY(teams_->checksOpen());
        QCOMPARE(host_.asked, 1);
        // Merged after git was asked: this answer does not know it.
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        teams_->checkMerged(team_);
        QCOMPARE(host_.asked, 1);
        host_.answer();
        QCOMPARE(get(id).state, state::ready);
        QCOMPARE(host_.asked, 2);
        host_.answer();
        QCOMPARE(get(id).state, state::done);
        QCOMPARE(host_.asked, 2);
        QVERIFY(!teams_->checksOpen());
    }

    // Git answered whether the integration branch the team had contains the task. After the
    // branch changed the answer says nothing: it is dropped, and git is asked again.
    void anAnswerForAnotherIntegrationBranchIsDroppedAndAskedAgain() {
        const QString id = task("Cart");
        pass(id, "dev1");
        host_.holdAnswers = true;
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        const int asked = host_.asked;
        QVERIFY(teams_->update(team_, {{"integration_branch", "release-other"}}, "user").ok());
        // The new integration branch does not contain the task.
        host_.merged.remove(id);
        host_.answer();
        QCOMPARE(team().integrationBranch, QStringLiteral("release-other"));
        QCOMPARE(get(id).state, state::blocked);
        QCOMPARE(get(id).reviewBlock, QStringLiteral("acceptance_stale"));
        QCOMPARE(host_.asked, asked);
        QVERIFY(!teams_->checksOpen());
    }

    // An answer that arrives after its team was deleted changes nothing and leaves no
    // question open.
    void anAnswerForADeletedTeamIsDropped() {
        const QString id = task("Cart");
        pass(id, "dev1");
        host_.holdAnswers = true;
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        QVERIFY(teams_->checksOpen());
        QVERIFY(!teams_->remove(team_));
        host_.answer();
        QVERIFY(!teams_->team(team_));
        QVERIFY(!teams_->checksOpen());
    }

    void mergedGitFactsRequireCurrentCheckoutAndKnownOrigin_data() {
        QTest::addColumn<QString>("change");
        for (const QString& change : {"missing_origin", "dirty_after_probe", "head_after_probe"})
            QTest::newRow(qPrintable(change)) << change;
    }
    void mergedGitFactsRequireCurrentCheckoutAndKnownOrigin() {
        QFETCH(QString, change);
        if (change == "missing_origin")
            host_.completionOriginKnown = false;
        const QString id = task("Cart");
        pass(id, "dev1");
        host_.merged.insert(id);
        host_.holdAnswers = true;
        teams_->checkMerged(team_);
        if (change == "dirty_after_probe")
            host_.dirty.insert(get(id).worktree);
        if (change == "head_after_probe")
            host_.heads.insert(get(id).branch, QString(40, 'f'));
        host_.answer();
        QVERIFY(get(id).state != state::done);
        QCOMPARE(get(id).state, state::blocked);
        QVERIFY(!get(id).acceptance);
    }

    void commitsAfterTheReviewSendAReadyTaskBackToReview() {
        QVERIFY(teams_->update(team_, {{"merge_policy", "user"}}, "user").ok());
        const QString id = task("Cart");
        pass(id, "dev1");
        QCOMPARE(merges().size(), 1);
        const QString reviewed = get(id).headCommit;
        QVERIFY(!reviewed.isEmpty());
        // Nothing moved: it stays ready.
        teams_->memberTurnEnded("dev1");
        QCOMPARE(get(id).state, state::ready);
        const QString later(40, 'c');
        host_.heads.insert(get(id).branch, later);
        teams_->memberTurnEnded("dev1");
        QCOMPARE(get(id).state, state::blocked);
        QCOMPARE(get(id).resumeState, state::inProgress);
        QVERIFY(get(id).question.contains(later.left(12)));
        QVERIFY(!get(id).mergeOffered && !get(id).leaderMayMerge);
        QCOMPARE(merges().first()->state, QStringLiteral("withdrawn"));
        // Reviewed again at the new commit, it is offered again.
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", "Verdict: no findings", true);
        QCOMPARE(get(id).state, state::ready);
        QCOMPARE(get(id).headCommit, later);
        QCOMPARE(merges().size(), 2);
        teams_->memberTurnEnded("dev1");
        QCOMPARE(get(id).state, state::ready);
    }

    void unreviewedMergedCommitsCannotCompleteATask() {
        const QString id = task("Cart");
        pass(id, "dev1");
        host_.heads.insert(get(id).branch, QString(40, 'c'));
        host_.merged.insert(id);
        teams_->memberTurnEnded("lead");
        QCOMPARE(get(id).state, state::blocked);
        QVERIFY(!get(id).acceptance);
        QCOMPARE(updates("merged_unreviewed"), 0);
    }

    void theAncestorCheckOnARealRepository() {
        agent_test::Fixture fixture;
        Ready ready;
        readyOnARealRepository(fixture, ready);
        if (QTest::currentTestFailed())
            return;
        // Not contained yet; then the user merges by hand outside the app.
        QCOMPARE(settledStateOf(fixture, ready.teamId), QStringLiteral("ready"));
        // A worktree that leaves the branch does not change what was reviewed.
        git(ready.worktree, {"checkout", "-q", "--detach"});
        git(ready.worktree, {"commit", "-q", "--allow-empty", "-m", "Detached"});
        QCOMPARE(settledStateOf(fixture, ready.teamId), QStringLiteral("ready"));
        git(ready.repository, {"merge", "-q", "--no-ff", "-m", "Merge T-1", ready.branch});
        // The read that asks is answered with the team as it is; the merge follows.
        QCOMPARE(stateOf(fixture, ready.teamId), QStringLiteral("ready"));
        QCOMPARE(settledStateOf(fixture, ready.teamId), QStringLiteral("done"));
        QCOMPARE(readTeam(fixture, ready.teamId).value("open_decisions").toInt(), 0);
    }

    void aBranchMovedOutsideItsWorktreeIsSeenOnARealRepository() {
        agent_test::Fixture fixture;
        Ready ready;
        readyOnARealRepository(fixture, ready);
        if (QTest::currentTestFailed())
            return;
        // The worktree's HEAD stays where it was reviewed; the branch moves without it.
        git(ready.worktree, {"checkout", "-q", "--detach"});
        git(ready.repository, {"checkout", "-q", "-b", "elsewhere", ready.branch});
        git(ready.repository, {"commit", "-q", "--allow-empty", "-m", "Later"});
        git(ready.repository, {"branch", "-f", ready.branch, "elsewhere"});
        git(ready.repository, {"checkout", "-q", "integration"});
        QCOMPARE(settledStateOf(fixture, ready.teamId), QStringLiteral("blocked"));
        QCOMPARE(readTeam(fixture, ready.teamId).value("open_decisions").toInt(), 0);
    }
};

QTEST_GUILESS_MAIN(TeamMergeTest)
#include "TeamMergeTest.moc"
