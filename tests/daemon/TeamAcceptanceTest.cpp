// ADR 0134: a change of the team that does not touch the reviewed work keeps a Ready task Ready,
// mergeable and closable; a change of the work or its requirements withdraws the acceptance.
// Every event goes through the team's own commands, on a fake runtime. No provider quota. The
// stored records and the digest itself are in TeamAcceptanceRecordTest.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

QJsonArray met(const bool value) {
    return {QJsonObject{{"index", 0}, {"met", value}}, QJsonObject{{"index", 1}, {"met", value}}};
}

QString errorOf(const TeamResult& result) {
    return result.error ? result.error->code + ": " + result.error->message : QString{};
}

#define TEAM_OK(call)                                                                              \
    do {                                                                                           \
        const QString failure = errorOf(call);                                                     \
        QVERIFY2(failure.isEmpty(), qPrintable(failure));                                          \
    } while (false)

} // namespace

class TeamAcceptanceTest final : public QObject {
    Q_OBJECT

  private:
    using Event = std::function<void()>;

    std::unique_ptr<QTemporaryDir> directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    int commits_{0};
    // One Ready task of each source a test reaches through the team's commands, all owned by
    // dev1, and a task to do, which the unrelated writes change.
    QString reviewed_;
    QString fixed_;
    QString owned_;
    QString led_;
    QString other_;

    const Team& team() const { return *teams_->team(team_); }
    const Task& get(const QString& id) const { return *team().task(id); }
    bool valid(const QString& id) const { return completion::valid(team(), get(id)); }

    void open() {
        journal_ = std::make_unique<LocalJournal>(directory_->filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
    }
    void restart() {
        teams_.reset();
        journal_.reset();
        open();
    }
    QString commitOn(const QString& id) {
        const QString head = QStringLiteral("%1").arg(++commits_, 40, 16, QLatin1Char('0'));
        host_.heads[get(id).branch] = head;
        return head;
    }
    void create(const QString& title, QString& id) {
        TEAM_OK(teams_->createTask(team_,
                                   {.title = title,
                                    .description = "Made for a test.",
                                    .lane = "Web",
                                    .criteria = {"The total adds up", "The page shows it"}},
                                   "lead", &id));
    }
    void begin(const QString& title, const QString& owner, QString& id) {
        create(title, id);
        TEAM_OK(teams_->assignTask(team_, id, owner, "lead"));
        TEAM_OK(teams_->moveTask(team_, id, state::inProgress, owner));
        TEAM_OK(teams_->updateTask(team_, id, {{"met", met(true)}}, owner));
    }
    void handIn(const QString& id) {
        TEAM_OK(teams_->moveTask(team_, id, state::inReview, get(id).owner));
        QCOMPARE(get(id).state, state::inReview);
    }
    void reviewedBy(const QString& reviewer, const QString& verdict) {
        finishReview(*teams_, reviewer, verdict, verdict.contains("no findings"));
    }
    QString reviewerOf(const QString& id) const {
        for (const ReviewSlot& slot : team().reviews)
            if (slot.reviewing == id)
                return slot.reviewer;
        return {};
    }
    // Reviewed with no findings by the reviewer that has it.
    void pass(const QString& id) {
        handIn(id);
        reviewedBy(reviewerOf(id), "Verdict: no findings");
        QCOMPARE(get(id).state, state::ready);
        QCOMPARE(get(id).acceptance->source, QStringLiteral("independent_review"));
    }
    void checkReady(const QString& id, const QString& source) {
        QCOMPARE(get(id).state, state::ready);
        QVERIFY(get(id).acceptance);
        QCOMPARE(get(id).acceptance->source, source);
        QVERIFY(valid(id));
    }
    void readyOfEverySource() {
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);

        begin("Cart label", "dev1", fixed_);
        handIn(fixed_);
        reviewedBy(reviewerOf(fixed_), graded("Verdict: findings", "p2"));
        const QString fix = commitOn(fixed_);
        TEAM_OK(teams_->updateTask(
            team_, fixed_, {{"note", "Cart tests on " + fix.left(12) + ": 12 passed."}}, "dev1"));
        TEAM_OK(teams_->moveTask(team_, fixed_, state::inReview, "dev1"));

        begin("Cart icon", "dev1", owned_);
        handIn(owned_);
        reviewedBy(reviewerOf(owned_), graded("Verdict: findings", "p1"));
        TEAM_OK(teams_->closeFindings(team_, owned_, {{.id = "f1", .status = "accepted"}},
                                      "The finding is a false alarm.", "user"));

        begin("Cart total", "dev1", led_);
        handIn(led_);
        reviewedBy(reviewerOf(led_), graded("Verdict: findings", "p1"));
        const QString last = commitOn(led_);
        handIn(led_);
        reviewedBy(reviewerOf(led_),
                   graded("Verdict: findings", "p2").replace("behavior", "requirement"));
        // The reviewer had its automatic passes, so the leader may close what is left.
        QCOMPARE(get(led_).state, state::inProgress);
        QCOMPARE(get(led_).round, team().maxRounds);
        const QJsonObject decision{
            {"version", 1},
            {"action", "accept_findings"},
            {"expected_team_revision", team().revision},
            {"expected_task_revision", get(led_).changedRevision},
            {"head_commit", last},
            {"resolutions", QJsonArray{QJsonObject{
                                {"id", "f1"}, {"status", "accepted"}, {"reason", "owner_scope"}}}}};
        TEAM_OK(teams_->acceptReview(
            team_, led_, QString::fromUtf8(QJsonDocument(decision).toJson(QJsonDocument::Compact)),
            "bounded_scope", "lead"));

        create("Cart later", other_);
        checkReady(reviewed_, "independent_review");
        checkReady(fixed_, "developer_verified_fix");
        checkReady(owned_, "owner_acceptance");
        checkReady(led_, "leader_acceptance");
    }
    QStringList accepted() const { return {reviewed_, fixed_, owned_, led_}; }
    // A write that has nothing to do with the task. Settings and members stamp their revision
    // after a write has checked the acceptances, so what they undo shows at the next one.
    void unrelatedWrite() {
        TEAM_OK(teams_->updateTask(team_, other_, {{"note", "Nothing to do with it."}}, "lead"));
    }
    void checkKept(const QHash<QString, TaskAcceptance>& before, const QStringList& ids,
                   const char* when) {
        for (const QString& id : ids) {
            const Task& task = get(id);
            QVERIFY2(task.state == state::ready && task.reviewBlock.isEmpty(),
                     qPrintable(id + " " + when + ": " + task.state + " " + task.reviewBlock));
            QVERIFY2(valid(id), qPrintable(id + " " + when + ": the acceptance does not hold"));
            const TaskAcceptance& was = before[id];
            QCOMPARE(task.acceptance->head, was.head);
            QCOMPARE(task.acceptance->source, was.source);
            QCOMPARE(task.acceptance->actor, was.actor);
            QCOMPARE(task.acceptance->at, was.at);
            QCOMPARE(task.acceptance->context, was.context);
        }
    }
    void keeps(const Event& event, const QStringList& ids) {
        QHash<QString, TaskAcceptance> before;
        for (const QString& id : ids)
            before.insert(id, *get(id).acceptance);
        event();
        if (QTest::currentTestFailed())
            return;
        checkKept(before, ids, "after the event");
        if (QTest::currentTestFailed())
            return;
        unrelatedWrite();
        checkKept(before, ids, "after an unrelated write");
        if (QTest::currentTestFailed())
            return;
        restart();
        checkKept(before, ids, "after a restart");
        if (QTest::currentTestFailed())
            return;
        unrelatedWrite();
        checkKept(before, ids, "after a restart and an unrelated write");
    }
    // Merged as its review left it, a kept task is closed by the daemon's own check.
    void finishes(const QStringList& ids) {
        for (const QString& id : ids)
            host_.merged.insert(id);
        teams_->checkMerged(team_);
        for (const QString& id : ids)
            QVERIFY2(get(id).state == state::done, qPrintable(id + ": " + get(id).state));
    }
    void checkLost(const QString& id, const char* when) {
        const Task& task = get(id);
        QVERIFY2(task.state == state::blocked, qPrintable(id + " " + when + ": " + task.state));
        QCOMPARE(task.reviewBlock, QStringLiteral("acceptance_stale"));
        QVERIFY(!task.acceptance);
        QVERIFY(!task.mergeOffered);
    }
    void loses(const QString& id) {
        checkLost(id, "after the event");
        if (QTest::currentTestFailed())
            return;
        restart();
        checkLost(id, "after a restart");
        if (QTest::currentTestFailed())
            return;
        host_.merged.insert(id);
        teams_->checkMerged(team_);
        checkLost(id, "after its merge");
    }

    TeamResult set(const QJsonObject& changes) { return teams_->update(team_, changes, "user"); }
    TeamResult provider(const QStringList& chosen, const bool fullAccess = false,
                        const QStringList& switching = {}) {
        return teams_->setProvider(
            team_, {.provider = "codex", .model = "model-b", .effort = "high"}, chosen,
            switching.isEmpty() ? chosen : switching, {}, false, "user", fullAccess);
    }
    TeamResult ask(const QString& task, QString* id) {
        QJsonObject draft{{"question", "Which release takes the cart?"},
                          {"context", "Made for a test."},
                          {"choices", QJsonArray{"This one", "The next"}},
                          {"recommended", "This one"}};
        if (!task.isEmpty())
            draft.insert("task_id", task);
        return teams_->raiseQuestion(team_, draft, "lead", id);
    }

    // Rows of table 2 in ADR 0134 that keep every acceptance.
    QList<std::pair<QByteArray, Event>> keepingEvents() {
        QList<std::pair<QByteArray, Event>> events;
        const auto add = [&events](const char* name, Event event) {
            events.append({name, std::move(event)});
        };
        const auto setting = [&](const char* name, const QJsonObject& changes) {
            add(name, [this, changes] {
                const qint64 was = team().revision;
                TEAM_OK(set(changes));
                QVERIFY(team().revision > was);
            });
        };
        add("a developer joins", [this] {
            host_.add("dev3");
            TEAM_OK(teams_->addMember(
                team_,
                {.sessionId = "dev3", .role = role::developer, .name = "Dev 3", .lane = "Docs"},
                "user"));
        });
        add("a reviewer joins", [this] {
            host_.add("rev3", "claude");
            TEAM_OK(teams_->addMember(
                team_, {.sessionId = "rev3", .role = role::reviewer, .name = "Reviewer 3"},
                "user"));
        });
        add("another developer is removed",
            [this] { TEAM_OK(teams_->removeMember(team_, "dev2", "user")); });
        add("another developer's conversation is deleted",
            [this] { teams_->conversationDeleted("dev2"); });
        add("the reviewer that passed it is removed", [this] {
            QCOMPARE(get(reviewed_).acceptance->actor, QStringLiteral("rev"));
            TEAM_OK(teams_->removeMember(team_, "rev", "user"));
        });
        add("the conversation of the reviewer that passed it is deleted",
            [this] { teams_->conversationDeleted("rev"); });
        add("the owner's lane is renamed",
            [this] { TEAM_OK(teams_->updateMember(team_, "dev1", "Storefront", "lead")); });
        add("the tasks move to another lane", [this] {
            for (const QString& id : accepted())
                TEAM_OK(teams_->updateTask(team_, id, {{"lane", "Storefront"}}, "lead"));
        });
        for (const auto& [name, session] :
             {std::pair{"the owner", "dev1"}, {"the reviewer", "rev"}, {"the leader", "lead"}}) {
            const QString who = session;
            add(qPrintable(QStringLiteral("%1 is to change provider").arg(name)),
                [this, who] { TEAM_OK(provider({who})); });
            add(qPrintable(QStringLiteral("%1 changed provider").arg(name)), [this, who] {
                TEAM_OK(provider({who}));
                QVERIFY(teams_->pendingSwitch(who));
                teams_->finishProviderSwitch(who, {});
                QVERIFY(!teams_->pendingSwitch(who));
            });
            add(qPrintable(QStringLiteral("%1's provider change is dropped").arg(name)),
                [this, who] {
                    TEAM_OK(provider({who}));
                    teams_->finishProviderSwitch(who, "The provider is not installed.");
                    QVERIFY(!teams_->pendingSwitch(who));
                });
        }
        add("the team gets full access", [this] { TEAM_OK(provider({"dev1", "lead"}, true)); });
        add("each member takes full access", [this] {
            TEAM_OK(provider({"dev1", "lead"}, true));
            for (const QString& session : {"lead", "dev1", "dev2", "rev"})
                teams_->finishPolicy(session);
        });
        setting("the team is renamed", {{"name", "Checkout again"}});
        setting("the goal is rewritten", {{"goal", "Ship the cart this week."}});
        setting("the language changes", {{"language", "vi"}});
        setting("the turn budget changes", {{"turn_budget", 77}});
        setting("the review passes change", {{"max_rounds", 4}});
        setting("the review place changes", {{"review_place", "pull_request"}});
        setting("the leader stops writing requirements", {{"leader_writes_requirements", false}});
        setting("the context reset changes", {{"context_reset", "never"}});
        setting("the leader's compaction threshold changes", {{"leader_compact_tokens", 150000}});
        setting("the reviewers' compaction threshold changes",
                {{"reviewer_compact_tokens", 150000}});
        setting("the user is to merge", {{"merge_policy", "user"}});
        add("the user is to merge, then the leader again", [this] {
            TEAM_OK(set({{"merge_policy", "user"}}));
            TEAM_OK(set({{"merge_policy", "leader"}}));
        });
        setting("planning starts", {{"planning", true}});
        setting("the team is paused", {{"paused", true}});
        add("the team is paused and resumed", [this] {
            TEAM_OK(set({{"paused", true}}));
            unrelatedWrite();
            TEAM_OK(set({{"paused", false}}));
        });
        add("the turn budget stops the team", [this] {
            TEAM_OK(set({{"turn_budget", 5}}));
            for (int turn = 0; turn < 12 && !team().paused; ++turn)
                (void)teams_->takeMemberTurn("dev2");
            QVERIFY(team().paused);
            QCOMPARE(team().pausedReason, QStringLiteral("budget"));
        });
        add("a question about the task is asked", [this] {
            for (const QString& id : accepted())
                TEAM_OK(ask(id, nullptr));
        });
        add("a question about the task is answered", [this] {
            for (const QString& id : accepted()) {
                QString question;
                TEAM_OK(ask(id, &question));
                TEAM_OK(teams_->answerDecision(team_, question, "This one", "user"));
            }
        });
        add("a question about the task is withdrawn", [this] {
            for (const QString& id : accepted()) {
                QString question;
                TEAM_OK(ask(id, &question));
                TEAM_OK(teams_->withdrawDecision(team_, question, "Not needed.", "lead"));
            }
        });
        add("a question about the team is asked and answered", [this] {
            QString question;
            TEAM_OK(ask({}, &question));
            unrelatedWrite();
            TEAM_OK(teams_->answerDecision(team_, question, "This one", "user"));
        });
        add("a note is written on the task", [this] {
            for (const QString& id : accepted())
                TEAM_OK(teams_->updateTask(team_, id, {{"note", "Ready to merge."}}, "dev1"));
        });
        add("the team moves to another repository", [this] {
            const QString was = team().repository;
            TEAM_OK(set(
                {{"repository", absoluteTestPath("elsewhere")}, {"integration_branch", "main"}}));
            for (const QString& id : accepted())
                QCOMPARE(taskScope(team(), get(id)).repository, was);
        });
        return events;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        host_ = {};
        commits_ = 0;
        for (const QString& id : {"dev1", "dev2"})
            host_.add(id);
        // The only reviewer leaves only when the leader can review in its place.
        for (const QString& id : {"lead", "rev"})
            host_.add(id, "claude");
        open();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        TEAM_OK(set({{"developer_fixes_minor", true}, {"max_rounds", 2}}));
    }
    void cleanup() {
        teams_.reset();
        journal_.reset();
        directory_.reset();
    }

    void aChangeOutsideTheWorkKeepsTheAcceptance_data() {
        QTest::addColumn<int>("event");
        const auto events = keepingEvents();
        for (int i = 0; i < events.size(); ++i)
            QTest::newRow(events[i].first.constData()) << i;
    }
    void aChangeOutsideTheWorkKeepsTheAcceptance() {
        QFETCH(int, event);
        readyOfEverySource();
        if (QTest::currentTestFailed())
            return;
        keeps(keepingEvents().at(event).second, accepted());
        if (QTest::currentTestFailed())
            return;
        // Also while the team is paused: the merge happened, the daemon only records it.
        finishes(accepted());
    }
    // A reviewer judged the requirement, not the owner's checkbox; the other sources were
    // accepted because every criterion was met.
    void anUnmetCriterionWithdrawsOnlyWhatNoReviewPassed() {
        readyOfEverySource();
        for (const QString& id : accepted())
            TEAM_OK(teams_->updateTask(team_, id, {{"met", met(false)}}, "dev1"));
        QVERIFY(valid(reviewed_));
        for (const QString& id : {fixed_, owned_, led_})
            checkLost(id, "with an unmet criterion");
    }
    void aRecordedPullRequestKeepsTheAcceptanceAndClosesTheTask() {
        const QString url = "https://github.com/example/shop/pull/7";
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);
        create("Cart later", other_);
        keeps(
            [&] { TEAM_OK(teams_->updateTask(team_, reviewed_, {{"pull_request", url}}, "dev1")); },
            {reviewed_});
        QCOMPARE(get(reviewed_).pullRequest, url);
        const Task& task = get(reviewed_);
        host_.pullRequests.insert(url, {.state = "merged",
                                        .mergeCommit = QString(40, 'e'),
                                        .error = {},
                                        .headCommit = task.headCommit,
                                        .headBranch = task.branch,
                                        .baseBranch = taskScope(team(), task).integrationBranch,
                                        .url = url,
                                        .repositoryId = task.acceptance->repositoryId});
        teams_->checkMerged(team_);
        QCOMPARE(get(reviewed_).state, state::done);
    }

    void aChangeOfTheWorkWithdrawsTheAcceptance_data() {
        QTest::addColumn<QString>("change");
        for (const char* change :
             {"title", "description", "criteria", "a step is added", "depends_on",
              "the owner hands it over", "the integration branch changes",
              "a commit is added after the review", "the origin is gone"})
            QTest::newRow(change) << change;
    }
    void aChangeOfTheWorkWithdrawsTheAcceptance() {
        QFETCH(QString, change);
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);
        create("Cart later", other_);
        if (change == "title" || change == "description")
            TEAM_OK(teams_->updateTask(team_, reviewed_, {{change, "Something else"}}, "lead"));
        else if (change == "criteria")
            TEAM_OK(teams_->setCriteria(team_, reviewed_,
                                        {"The total adds up", "The page prints it"}, "lead"));
        else if (change == "a step is added")
            TEAM_OK(teams_->addStep(team_, reviewed_,
                                    {.title = "Docs", .criteria = {"The guide has it"}}, "lead"));
        else if (change == "depends_on")
            TEAM_OK(
                teams_->updateTask(team_, reviewed_, {{"depends_on", QJsonArray{other_}}}, "lead"));
        else if (change == "the owner hands it over")
            TEAM_OK(teams_->handoverTask(team_, reviewed_, "dev2", "Dev 1 is away.", "lead"));
        else if (change == "the integration branch changes")
            TEAM_OK(set({{"integration_branch", "main"}}));
        else {
            if (change == "the origin is gone")
                host_.completionOriginKnown = false;
            else
                commitOn(reviewed_);
            host_.merged.insert(reviewed_);
            teams_->checkMerged(team_);
        }
        if (change == "the owner hands it over") {
            QVERIFY(get(reviewed_).state != state::ready && get(reviewed_).state != state::done);
            QVERIFY(!get(reviewed_).acceptance);
            return;
        }
        loses(reviewed_);
    }
    void removingAStepWithdrawsTheAcceptance() {
        TEAM_OK(teams_->createTask(team_,
                                   {.title = "Cart page",
                                    .lane = "Web",
                                    .steps = {{.title = "Page", .criteria = {"Shown"}},
                                              {.title = "Docs", .criteria = {"Written"}}}},
                                   "lead", &reviewed_));
        TEAM_OK(teams_->assignTask(team_, reviewed_, "dev1", "lead"));
        TEAM_OK(teams_->moveTask(team_, reviewed_, state::inProgress, "dev1"));
        pass(reviewed_);
        TEAM_OK(teams_->removeStep(team_, reviewed_, 1, "lead"));
        loses(reviewed_);
    }
    void aTaskIsNotFoldedIntoAReadyOne() {
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);
        create("Cart later", other_);
        QVERIFY(!teams_->foldTask(team_, other_, reviewed_, "lead").ok());
        QVERIFY(valid(reviewed_));
    }
    void aTaskWhoseOwnerLeavesIsToDoAgain() {
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);
        TEAM_OK(teams_->removeMember(team_, "dev1", "user"));
        QCOMPARE(get(reviewed_).state, state::todo);
        QVERIFY(!get(reviewed_).acceptance);
        restart();
        QCOMPARE(get(reviewed_).state, state::todo);
    }

    // The task depends on work that is still going: how far that got is not what was reviewed.
    void aDependencyThatGoesOnKeepsTheAcceptance() {
        QString model;
        begin("Cart model", "dev2", model);
        const QString head = commitOn(model);
        handIn(model);
        begin("Cart page", "dev1", reviewed_);
        TEAM_OK(teams_->updateTask(team_, reviewed_, {{"depends_on", QJsonArray{model}}}, "lead"));
        reviewedBy("rev", graded("Verdict: findings", "p1"));
        QCOMPARE(get(model).state, state::inProgress);
        QCOMPARE(get(model).headCommit, head);
        pass(reviewed_);
        create("Cart later", other_);
        QVERIFY(!get(reviewed_).mergeOffered);

        keeps([&] { TEAM_OK(teams_->updateTask(team_, model, {{"note", "On it."}}, "dev2")); },
              {reviewed_});
        keeps(
            [&] {
                TEAM_OK(teams_->updateTask(
                    team_, model, {{"pull_request", "https://example.invalid/shop/pull/8"}},
                    "dev2"));
            },
            {reviewed_});
        keeps([&] { TEAM_OK(teams_->moveTask(team_, model, state::inReview, "dev2")); },
              {reviewed_});
        keeps([&] { reviewedBy("rev", "Verdict: no findings"); }, {reviewed_});
        QCOMPARE(get(model).state, state::ready);
        // It cannot finish before its dependency.
        host_.merged.insert(reviewed_);
        teams_->checkMerged(team_);
        QCOMPARE(get(reviewed_).state, state::ready);
        keeps(
            [&] {
                TEAM_OK(teams_->moveTask(team_, model, state::done, "user",
                                         "Merged by hand as pull request 8.", {}, true));
            },
            {reviewed_});
        QVERIFY(get(reviewed_).mergeOffered);
        finishes({reviewed_});
    }
    void aDependencyWhoseWorkChangesWithdrawsTheAcceptance_data() {
        QTest::addColumn<QString>("change");
        for (const char* change : {"head", "title", "description", "criteria"})
            QTest::newRow(change) << change;
    }
    void aDependencyWhoseWorkChangesWithdrawsTheAcceptance() {
        QFETCH(QString, change);
        QString model;
        begin("Cart model", "dev2", model);
        commitOn(model);
        handIn(model);
        begin("Cart page", "dev1", reviewed_);
        TEAM_OK(teams_->updateTask(team_, reviewed_, {{"depends_on", QJsonArray{model}}}, "lead"));
        reviewedBy("rev", graded("Verdict: findings", "p1"));
        pass(reviewed_);
        if (change == "head") {
            commitOn(model);
            TEAM_OK(teams_->moveTask(team_, model, state::inReview, "dev2"));
        } else if (change == "criteria") {
            TEAM_OK(teams_->setCriteria(team_, model, {"Another requirement"}, "lead"));
        } else {
            TEAM_OK(teams_->updateTask(team_, model, {{change, "Something else"}}, "lead"));
        }
        loses(reviewed_);
    }

    // ADR 0114: nobody but the developer checked that fix, so the user's switch takes it back.
    void turningDeveloperFixesOffWithdrawsOnlyThose() {
        readyOfEverySource();
        TEAM_OK(set({{"developer_fixes_minor", false}}));
        checkLost(fixed_, "with the setting off");
        for (const QString& id : {reviewed_, owned_, led_})
            QVERIFY2(valid(id), qPrintable(id));
        TEAM_OK(set({{"developer_fixes_minor", true}}));
        unrelatedWrite();
        checkLost(fixed_, "with the setting on again");
        for (const QString& id : {reviewed_, owned_, led_})
            QVERIFY2(valid(id), qPrintable(id));
        finishes({reviewed_, owned_, led_});
    }

    // The verdict outlives its reviewer; the leader who no longer trusts it voids it, and then
    // nothing of it can be used again.
    void theLeaderVoidsTheVerdictOfAReviewerWhoLeft() {
        begin("Cart page", "dev1", reviewed_);
        pass(reviewed_);
        const TaskAcceptance old = *get(reviewed_).acceptance;
        TEAM_OK(teams_->removeMember(team_, "rev", "user"));
        QVERIFY(valid(reviewed_));
        TEAM_OK(teams_->voidReview(team_, reviewed_, "The reviewer had the wrong branch.", "lead"));
        const auto checkVoided = [&] {
            QCOMPARE(get(reviewed_).state, state::inReview);
            QVERIFY(!get(reviewed_).acceptance);
            QVERIFY(!get(reviewed_).mergeOffered);
            // Its work is as it was, so only the voiding keeps the old record out.
            QCOMPARE(get(reviewed_).headCommit, old.head);
            host_.merged.insert(reviewed_);
            teams_->checkMerged(team_);
            QCOMPARE(get(reviewed_).state, state::inReview);
            const auto closed =
                teams_->closeTask(team_, reviewed_, old.head, "It was merged.", "lead");
            QVERIFY(!closed.ok());
        };
        checkVoided();
        if (QTest::currentTestFailed())
            return;
        restart();
        checkVoided();
    }
};

QTEST_GUILESS_MAIN(TeamAcceptanceTest)
#include "TeamAcceptanceTest.moc"
