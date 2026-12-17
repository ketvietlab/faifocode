// ADR 2026-12-09: the steps of a task, their derived state, and folding a To do task into
// another. The coordinator runs on a real journal with a fake host; no provider is started.
#include "TestPaths.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;

namespace {

class FakeHost final : public TeamHostPort {
  public:
    std::optional<TeamConversation> teamConversation(const QString& sessionId) const override {
        const auto it = conversations.constFind(sessionId);
        return it == conversations.cend() ? std::nullopt : std::optional(it.value());
    }
    QString conversationRepository(const QString& sessionId) const override {
        return conversations.contains(sessionId) ? absoluteTestPath(QStringLiteral("repo"))
                                                 : QString{};
    }
    std::optional<TaskWorktree> createTaskWorktree(const Team& team, const Task& task,
                                                   QString* error) override {
        (void)error;
        return TaskWorktree{.branch = QStringLiteral("team/%1/%2").arg(team.id).arg(task.id),
                            .worktree = QStringLiteral("/wt/") + task.id,
                            .baseCommit = QStringLiteral("base")};
    }
    QString pointConversationAt(const QString& sessionId, const QString& worktree) override {
        if (busy.contains(sessionId))
            return QStringLiteral("Wait for the turn to finish before switching worktrees.");
        if (!pointError.isEmpty())
            return pointError;
        pointed.insert(sessionId, worktree);
        conversations[sessionId].worktree = worktree;
        return {};
    }
    std::optional<bool> hasUncommittedWork(const QString& worktree) const override {
        return dirty.contains(worktree);
    }
    QString taskCommit(const Team&, const Task& task) const override {
        return task.branch + "@head";
    }
    QString postTeamMessage(const TeamMessage& message) override {
        messages.append(message);
        return {};
    }
    void noteInConversation(const QString& sessionId, const QJsonObject& note) override {
        notes.append({sessionId, note});
    }

    void add(const QString& id, const QString& provider = QStringLiteral("codex")) {
        conversations.insert(id, {.sessionId = id,
                                  .generation = 1,
                                  .number = id,
                                  .title = id,
                                  .provider = provider,
                                  .worktree = absoluteTestPath(QStringLiteral("repo")),
                                  .idle = true});
    }

    QHash<QString, TeamConversation> conversations;
    QHash<QString, QString> pointed;
    QString pointError;
    // Conversations that run a turn: they cannot change worktree until it ends.
    QSet<QString> busy;
    QSet<QString> dirty;
    QList<TeamMessage> messages;
    QList<std::pair<QString, QJsonObject>> notes;
};

Team standard(const bool leaderWrites = true) {
    Team team;
    team.repository = absoluteTestPath(QStringLiteral("repo"));
    team.name = QStringLiteral("Checkout");
    team.integrationBranch = QStringLiteral("integration");
    team.leaderWritesRequirements = leaderWrites;
    team.planApproved = true;
    team.members = {{.sessionId = "lead", .role = role::leader, .name = "Lead"},
                    {.sessionId = "dev1", .role = role::developer, .name = "Dev 1", .lane = "Web"},
                    {.sessionId = "dev2", .role = role::developer, .name = "Dev 2", .lane = "Api"},
                    {.sessionId = "rev", .role = role::reviewer, .name = "Reviewer"}};
    return team;
}

} // namespace

class TeamTaskStepsTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    void reopen() {
        teams_.reset();
        journal_.reset();
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
    }

    QString task(const QString& title, const QStringList& depends = {},
                 const QStringList& criteria = {"It works"}) {
        QString id;
        const auto result = teams_->createTask(
            team_, {.title = title, .lane = "Web", .dependsOn = depends, .criteria = criteria},
            "lead", &id);
        return result.ok() ? id : QString{};
    }

    QString stepped(const QString& title) {
        QString id;
        const auto result = teams_->createTask(
            team_,
            {.title = title,
             .lane = "Web",
             .steps = {{.title = "Build it", .criteria = {"It builds", "It runs"}},
                       {.title = "Fix the finding", .kind = "follow_up", .criteria = {"Fixed"}},
                       {.title = "Check it", .kind = "verify", .criteria = {"Tests pass"}}}},
            "lead", &id);
        return result.ok() ? id : QString{};
    }

    QString refusal(const TeamResult& result) { return result.error.value_or(TeamError{}).code; }

    const Task& get(const QString& id) { return *teams_->team(team_)->task(id); }

    QList<int> stepsOf(const QString& id) {
        QList<int> result;
        for (const Criterion& criterion : get(id).criteria)
            result.append(criterion.step);
        return result;
    }

    TeamResult mark(const QString& id, const int index, const QString& actor) {
        return teams_->updateTask(
            team_, id, {{"met", QJsonArray{QJsonObject{{"index", index}, {"met", true}}}}}, actor);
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
        reopen();
        const auto created = teams_->create(standard(), "user");
        team_ = created.teamId;
        QVERIFY(team_ > 0);
    }

    void aTaskIsCreatedWithStepsThatHoldItsCriteria() {
        const QString id = stepped("Checkout");
        QCOMPARE(id, QStringLiteral("T-1"));
        QCOMPARE(get(id).steps.size(), 3);
        QCOMPARE(get(id).steps.at(1).kind, step_kind::followUp);
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1, 2}));
        // The document keeps them, and the client JSON sends them only for this task.
        reopen();
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1, 2}));
        const QJsonObject json = toJson(get(id), false);
        QCOMPARE(json.value("steps").toArray().size(), 3);
        QCOMPARE(json.value("criteria").toArray().at(2).toObject().value("step").toInt(), 1);
        QCOMPARE(json.value("current_step").toInt(), -1);
        const QJsonObject plain = toJson(get(task("Plain")), false);
        QVERIFY(!plain.contains("steps"));
        QVERIFY(!plain.value("criteria").toArray().first().toObject().contains("step"));
    }

    void invalidStepsAreRefused() {
        const auto create = [&](const TaskDraft& draft, const QString& actor = "lead") {
            return refusal(teams_->createTask(team_, draft, actor));
        };
        QCOMPARE(create({.title = "Both",
                         .criteria = {"Loose"},
                         .steps = {{.title = "One", .criteria = {"A"}}}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(create({.title = "Empty step", .steps = {{.title = "One"}}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(create({.title = "No title", .steps = {{.criteria = {"A"}}}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(
            create({.title = "Kind", .steps = {{.title = "One", .kind = "x", .criteria = {"A"}}}}),
            QStringLiteral("invalid_payload"));
        QStringList many;
        for (int index = 0; index < maximumCriteria; ++index)
            many.append(QStringLiteral("Criterion %1").arg(index));
        QCOMPARE(create({.title = "Too many",
                         .steps = {{.title = "One", .criteria = many},
                                   {.title = "Two", .criteria = {"One more"}}}}),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(create({.title = "Dev", .steps = {{.title = "One", .criteria = {"A"}}}}, "dev1"),
                 QStringLiteral("role_forbidden"));
        QVERIFY(teams_->team(team_)->tasks.isEmpty());
    }

    void theCurrentStepFollowsTheMetMarks() {
        const QString id = stepped("Checkout");
        QCOMPARE(steps::current(get(id)), -1);
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(host_.messages.size(), 1);
        const QString brief = host_.messages.first().body;
        QVERIFY2(brief.contains("Step 1 of 3: Build it"), qPrintable(brief));
        QVERIFY(brief.contains("Step 2 of 3 (follow-up): Fix the finding"));
        QVERIFY(brief.contains("Step 3 of 3 (verify): Check it"));
        QVERIFY(brief.contains("4. [ ] Tests pass"));
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(steps::current(get(id)), 0);
        QVERIFY(mark(id, 0, "dev1").ok());
        QCOMPARE(steps::current(get(id)), 0);
        QVERIFY(mark(id, 1, "dev1").ok());
        QVERIFY(steps::done(get(id), 0));
        QCOMPARE(steps::current(get(id)), 1);
        QCOMPARE(toJson(get(id), false).value("current_step").toInt(), 1);
    }

    void aStepIsAddedToATaskWithOrWithoutSteps() {
        const QString id = task("Plain", {}, {"First", "Second"});
        QVERIFY(teams_
                    ->addStep(
                        team_, id,
                        {.title = "Follow up", .kind = "follow_up", .criteria = {"Finding closed"}},
                        "lead")
                    .ok());
        QCOMPARE(get(id).steps.size(), 2);
        QCOMPARE(get(id).steps.first().title, QStringLiteral("Plain"));
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1}));
        QCOMPARE(get(id).history.last().kind, QStringLiteral("step"));
        QCOMPARE(refusal(teams_->addStep(team_, id, {.title = "Mine", .criteria = {"A"}}, "dev1")),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(refusal(teams_->addStep(team_, id, {.title = "Empty"}, "lead")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(refusal(teams_->addStep(team_, "T-9", {.title = "X", .criteria = {"A"}}, "lead")),
                 QStringLiteral("task_not_found"));
        QVERIFY(
            teams_->addStep(team_, id, {.title = "By the user", .criteria = {"B"}}, "user").ok());
        QCOMPARE(get(id).steps.size(), 3);
    }

    void aStepIsRemovedWithItsCriteria() {
        const QString id = stepped("Checkout");
        QVERIFY(mark(id, 3, "user").ok());
        QVERIFY(mark(id, 0, "user").ok());
        const qsizetype history = get(id).history.size();
        QVERIFY(teams_->removeStep(team_, id, 1, "lead").ok());
        QCOMPARE(get(id).steps.size(), 2);
        QCOMPARE(get(id).steps.at(1).title, QStringLiteral("Check it"));
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1}));
        QVERIFY(get(id).criteria.at(0).met);
        QVERIFY(get(id).criteria.at(2).met);
        QCOMPARE(get(id).criteria.at(2).text, QStringLiteral("Tests pass"));
        QCOMPARE(get(id).history.size(), history + 1);
        const auto& entry = get(id).history.last();
        QCOMPARE(entry.kind, QStringLiteral("step"));
        QVERIFY2(entry.text.contains("Fix the finding"), qPrintable(entry.text));
        QCOMPARE(entry.data.value("criteria").toArray(), QJsonArray{"Fixed"});
        reopen();
        QCOMPARE(get(id).steps.size(), 2);
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1}));
        // The first step goes too; the last one stays.
        QVERIFY(teams_->removeStep(team_, id, 0, "user").ok());
        QCOMPARE(stepsOf(id), (QList<int>{0}));
        QCOMPARE(get(id).steps.first().kind, step_kind::verify);
        QCOMPARE(refusal(teams_->removeStep(team_, id, 0, "lead")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(get(id).steps.size(), 1);
    }

    void aStepIsRemovedOnlyWhereAllowed() {
        const QString id = stepped("Checkout");
        QCOMPARE(refusal(teams_->removeStep(team_, id, 1, "dev1")),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(refusal(teams_->removeStep(team_, id, 3, "lead")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(refusal(teams_->removeStep(team_, id, -1, "lead")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(refusal(teams_->removeStep(team_, "T-9", 0, "lead")),
                 QStringLiteral("task_not_found"));
        const QString plain = task("Plain");
        QCOMPARE(refusal(teams_->removeStep(team_, plain, 0, "lead")),
                 QStringLiteral("invalid_payload"));
        QVERIFY(teams_
                    ->moveTask(team_, id, state::done, "user", "Shipped elsewhere", {},
                               /*userOverride=*/true)
                    .ok());
        QCOMPARE(refusal(teams_->removeStep(team_, id, 1, "user")),
                 QStringLiteral("invalid_transition"));
        QCOMPARE(get(id).steps.size(), 3);
    }

    void replacingTheCriteriaKeepsTheirSteps() {
        const QString id = stepped("Checkout");
        QVERIFY(mark(id, 2, "user").ok());
        QVERIFY(teams_
                    ->setCriteria(team_, id, {"It builds", "Docs updated", "Fixed", "Tests pass"},
                                  "lead")
                    .ok());
        // "It runs" left; "Docs updated" joins the step before it; "Fixed" keeps its mark.
        QCOMPARE(stepsOf(id), (QList<int>{0, 0, 1, 2}));
        QVERIFY(get(id).criteria.at(2).met);
        QVERIFY(!get(id).criteria.at(1).met);
    }

    void aTodoTaskIsFoldedIntoTheTaskItFollows() {
        const QString target = task("Checkout", {}, {"Pays"});
        const QString before = task("Schema");
        const QString source = task("Receipt", {before}, {"Sends a receipt", "Logs it"});
        const QString after = task("Release", {source});
        QVERIFY(mark(source, 1, "user").ok());
        QVERIFY(teams_->foldTask(team_, source, target, "lead").ok());
        QVERIFY(!teams_->team(team_)->task(source));
        QCOMPARE(get(target).steps.size(), 2);
        QCOMPARE(get(target).steps.at(0).title, QStringLiteral("Checkout"));
        QCOMPARE(get(target).steps.at(1).title, QStringLiteral("Receipt"));
        QCOMPARE(get(target).steps.at(1).origin, source);
        QCOMPARE(stepsOf(target), (QList<int>{0, 1, 1}));
        QVERIFY(get(target).criteria.at(2).met);
        QCOMPARE(get(target).dependsOn, QStringList{before});
        QCOMPARE(get(after).dependsOn, QStringList{target});
        // Ids are not reused, and the fold survives a restart.
        QCOMPARE(task("Next"), QStringLiteral("T-5"));
        reopen();
        QVERIFY(!teams_->team(team_)->task(source));
        QCOMPARE(stepsOf(target), (QList<int>{0, 1, 1}));
    }

    void onlyAnUntouchedTaskIsFolded() {
        const QString target = task("Checkout");
        const QString started = task("Started");
        QVERIFY(teams_->assignTask(team_, started, "dev1", "lead").ok());
        QCOMPARE(refusal(teams_->foldTask(team_, started, target, "lead")),
                 QStringLiteral("invalid_transition"));
        const QString todo = task("Todo");
        QCOMPARE(refusal(teams_->foldTask(team_, todo, todo, "lead")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(refusal(teams_->foldTask(team_, todo, target, "dev1")),
                 QStringLiteral("role_forbidden"));
        QCOMPARE(refusal(teams_->foldTask(team_, todo, "T-9", "lead")),
                 QStringLiteral("task_not_found"));
        // Folding a task that waits for something waiting for the target would be a circle.
        const QString waiting = task("Waits for checkout", {target});
        const QString source = task("Waits for that", {waiting});
        QCOMPARE(refusal(teams_->foldTask(team_, source, target, "lead")),
                 QStringLiteral("dependency_cycle"));
        QVERIFY(teams_->team(team_)->task(source));
        QVERIFY(get(target).steps.isEmpty());
    }

    void aDocumentFromAnyBuildHoldsTogether() {
        QJsonObject json = toJson(*teams_->team(team_));
        json.insert(
            "tasks",
            QJsonArray{
                QJsonObject{{"id", "T-1"},
                            {"title", "Odd"},
                            {"state", "todo"},
                            {"steps", QJsonArray{QJsonObject{{"title", "A"}},
                                                 QJsonObject{{"title", "B"}, {"kind", "nope"}}}},
                            {"criteria", QJsonArray{QJsonObject{{"text", "x"}, {"step", 1}},
                                                    QJsonObject{{"text", "y"}, {"step", 0}},
                                                    QJsonObject{{"text", "z"}, {"step", 7}}}}},
                QJsonObject{{"id", "T-2"},
                            {"title", "Old"},
                            {"state", "todo"},
                            {"criteria", QJsonArray{QJsonObject{{"text", "w"}, {"step", 3}}}}}});
        const Team team = teamFromJson(json);
        QCOMPARE(team.tasks.at(0).steps.at(1).kind, QString());
        QList<int> odd;
        for (const Criterion& criterion : team.tasks.at(0).criteria)
            odd.append(criterion.step);
        QCOMPARE(odd, (QList<int>{1, 1, 1}));
        QCOMPARE(team.tasks.at(1).criteria.first().step, -1);
    }
};

QTEST_GUILESS_MAIN(TeamTaskStepsTest)
#include "TeamTaskStepsTest.moc"
