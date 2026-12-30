// ADR 0114 §6: tasks, with one owner, states, criteria and history. The coordinator runs on a
// real journal with a fake runtime; the protocol case uses a temporary Git repository and the
// scripted fake providers. No real provider is started.
#include "AgentTestFixture.h"
#include "TestPaths.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>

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
        ++pointAttempts;
        if (busy.contains(sessionId))
            return QStringLiteral("Wait for the turn to finish before switching worktrees.");
        if (!pointError.isEmpty())
            return pointError;
        if (pretendPointSuccess)
            return {};
        pointed.insert(sessionId, worktree);
        conversations[sessionId].worktree = worktree;
        return {};
    }
    bool worktreeExists(const QString& worktree) const override {
        return !missingWorktrees.contains(worktree);
    }
    RepositoryCheck checkRepository(const QString& path, const QString& branch) const override {
        if (path == followUpRepository && !path.isEmpty() && branch == "integration")
            return {.repository = path};
        return TeamHostPort::checkRepository(path, branch);
    }
    std::optional<bool> hasUncommittedWork(const QString& worktree) const override {
        return dirty.contains(worktree);
    }
    QString taskCommit(const Team&, const Task& task) const override {
        return task.branch + "@head";
    }
    QString postTeamMessage(const TeamMessage& message) override {
        if (failPlanningAssignment && message.planningAssignment) {
            ++failedPlanningAssignments;
            return QStringLiteral("Simulated assignment journal failure.");
        }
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
    QString followUpRepository;
    QHash<QString, QString> pointed;
    QString pointError;
    bool pretendPointSuccess{false};
    int pointAttempts{0};
    bool failPlanningAssignment{false};
    int failedPlanningAssignments{0};
    // Conversations that run a turn: they cannot change worktree until it ends.
    QSet<QString> busy;
    QSet<QString> dirty;
    // Worktree folders that are gone.
    QSet<QString> missingWorktrees;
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

void git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    QVERIFY(process.waitForFinished(15000));
    QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
}

} // namespace

class TeamTaskTest final : public QObject {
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
                 const QStringList& criteria = {"It works", "It is tested"}) {
        QString id;
        const auto result = teams_->createTask(
            team_, {.title = title, .lane = "Web", .dependsOn = depends, .criteria = criteria},
            "lead", &id);
        return result.ok() ? id : QString{};
    }

    const Task& get(const QString& id) { return *teams_->team(team_)->task(id); }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        // Windows cannot delete a database that is still open.
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2", "dev3"})
            host_.add(id);
        host_.add("rev", "claude");
        reopen();
        const auto created = teams_->create(standard(), "user");
        team_ = created.teamId;
        QVERIFY2(team_ > 0, created.error
                                ? qPrintable(created.error->code + ": " + created.error->message)
                                : "");
    }

    void specKitFollowUpsKeepExplicitProvenanceAcrossRestart() {
        Team stored = *teams_->team(team_);
        stored.planSddHistory.append(
            QJsonObject{{"number", 1},
                        {"revision", 2},
                        {"planning_sdd_version", 2},
                        {"state", "approved"},
                        {"repository", stored.repository},
                        {"feature_id", "001-pilot"},
                        {"merge_commit", QString(40, 'a')},
                        {"task_links", QJsonObject{{"GROUP-1", QJsonObject{}}}}});
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        reopen();
        QJsonObject source{{"id", "after-rollout"}, {"reason", "Update the deployment guide"},
                           {"kind", "independent"}, {"round", 1},
                           {"revision", 2},         {"deliverable", "GROUP-1"}};
        const auto create = [&](const QJsonObject& origin, const QString& repository = {}) {
            return teams_->createTask(
                team_, {.title = "Follow-up", .repository = repository, .sddFollowUp = origin},
                "lead");
        };
        QVERIFY(create(source).ok());
        reopen();
        QCOMPARE(get("T-1").sddFollowUp.value("merge_commit").toString(), QString(40, 'a'));
        QCOMPARE(get("T-1").sddFollowUp.value("deliverable").toString(), QString("GROUP-1"));
        QCOMPARE(create(source).error.value_or(TeamError{}).code, QString("duplicate_follow_up"));
        source.insert("id", "update-build");
        source.insert("kind", "scope_change");
        QCOMPARE(create(source).error.value_or(TeamError{}).code, QString("planning_required"));
        source.insert("kind", "cross_repository");
        QCOMPARE(create(source).error.value_or(TeamError{}).code,
                 QString("wrong_follow_up_repository"));
        host_.followUpRepository = absoluteTestPath("other-repo");
        source.insert("revision", 1);
        QCOMPARE(create(source, host_.followUpRepository).error.value_or(TeamError{}).code,
                 QString("stale_follow_up_source"));
        source.insert("revision", 2);
        QVERIFY(create(source, host_.followUpRepository).ok());
        QCOMPARE(get("T-2").repository, host_.followUpRepository);
        QCOMPARE(teams_->team(team_)->planSddHistory.size(), 1);
        const auto after = teams_->team(team_)->planSddHistory.first().toObject();
        const auto approval = stored.planSddHistory.first().toObject();
        for (auto it = approval.constBegin(); it != approval.constEnd(); ++it)
            QCOMPARE(after.value(it.key()), it.value());
    }

    void idsAreNeverReusedAndOnlyTheLeaderOrTheUserCreates() {
        QCOMPARE(task("One"), QStringLiteral("T-1"));
        QCOMPARE(task("Two"), QStringLiteral("T-2"));
        QCOMPARE(
            teams_->createTask(team_, {.title = "Mine"}, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("role_forbidden"));
        QCOMPARE(
            teams_->createTask(team_, {.title = "Theirs"}, "rev").error.value_or(TeamError{}).code,
            QStringLiteral("role_forbidden"));
        QVERIFY(teams_->createTask(team_, {.title = "From the user"}, "user").ok());
        QCOMPARE(teams_->team(team_)->tasks.size(), 3);
        QCOMPARE(teams_->createTask(team_, {.title = "Waits", .dependsOn = {"T-9"}}, "lead")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("task_not_found"));
    }

    void theStateTable() {
        const QString id = task("Cart");
        // Nobody starts an unassigned task; ready and done are the daemon's.
        QCOMPARE(
            teams_->moveTask(team_, id, state::inProgress, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("not_owner"));
        QCOMPARE(teams_->moveTask(team_, id, state::ready, "lead").error.value_or(TeamError{}).code,
                 QStringLiteral("role_forbidden"));
        QCOMPARE(teams_->moveTask(team_, id, state::done, "user").error.value_or(TeamError{}).code,
                 QStringLiteral("role_forbidden"));
        QCOMPARE(teams_->assignTask(team_, id, "dev1", "dev2").error.value_or(TeamError{}).code,
                 QStringLiteral("role_forbidden"));
        QCOMPARE(teams_->assignTask(team_, id, "rev", "lead").error.value_or(TeamError{}).code,
                 QStringLiteral("invalid_payload"));
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(get(id).owner, QStringLiteral("dev1"));
        QCOMPARE(get(id).branch, QStringLiteral("team/%1/T-1").arg(team_));
        QCOMPARE(host_.pointed.value("dev1"), QStringLiteral("/wt/T-1"));
        QCOMPARE(host_.messages.size(), 1);
        QCOMPARE(host_.messages.first().kind, QStringLiteral("assignment"));
        QCOMPARE(host_.messages.first().toSession, QStringLiteral("dev1"));
        QVERIFY(host_.messages.first().body.contains("It is tested"));
        QCOMPARE(teams_->assignTask(team_, id, "dev2", "lead").error.value_or(TeamError{}).code,
                 QStringLiteral("invalid_transition"));
        // todo → in_review is not a move; another member cannot start it.
        QCOMPARE(
            teams_->moveTask(team_, id, state::inReview, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("invalid_transition"));
        QCOMPARE(
            teams_->moveTask(team_, id, state::inProgress, "dev2").error.value_or(TeamError{}).code,
            QStringLiteral("not_owner"));
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        // One task in progress per developer.
        const QString second = task("Second");
        QVERIFY(teams_->assignTask(team_, second, "dev1", "lead").ok());
        QCOMPARE(teams_->moveTask(team_, second, state::inProgress, "dev1")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("invalid_transition"));
        // Blocking needs the question; it goes to the leader as actionable.
        QCOMPARE(
            teams_->moveTask(team_, id, state::blocked, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("invalid_payload"));
        QVERIFY(teams_->moveTask(team_, id, state::blocked, "dev1", "Which API?").ok());
        QCOMPARE(get(id).question, QStringLiteral("Which API?"));
        QCOMPARE(get(id).resumeState, state::inProgress);
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        // Uncommitted work is not reviewed.
        host_.dirty.insert("/wt/T-1");
        const auto dirty = teams_->moveTask(team_, id, state::inReview, "dev1");
        QCOMPARE(dirty.error.value_or(TeamError{}).code, QStringLiteral("uncommitted_work"));
        QVERIFY(dirty.error->message.contains("Commit your work in /wt/T-1"));
        host_.dirty.clear();
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        QCOMPARE(get(id).headCommit, get(id).branch + QStringLiteral("@head"));
        QCOMPARE(
            teams_->moveTask(team_, id, state::inProgress, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("invalid_transition"));
        QVERIFY(teams_->moveTask(team_, id, state::ready, "daemon").error);
        QVERIFY(teams_->moveTask(team_, id, state::done, "daemon").error);
        QVERIFY(
            teams_->moveTask(team_, id, state::done, "user", "Explicit fixture closure", {}, true)
                .ok());
        QCOMPARE(teams_->moveTask(team_, id, state::todo, "lead").error.value_or(TeamError{}).code,
                 QStringLiteral("invalid_transition"));
        // The leader can take a task back to To do, which unassigns it.
        QVERIFY(teams_->moveTask(team_, second, state::todo, "lead").ok());
        QVERIFY(get(second).owner.isEmpty());
        QCOMPARE(
            teams_->moveTask(team_, second, "archived", "lead").error.value_or(TeamError{}).code,
            QStringLiteral("invalid_payload"));
        // Ready, blocked and done are actionable updates for the digest.
        int actionable = 0;
        for (const auto& update : journal_->teamUpdates(team_, true, 200))
            actionable += update.actionable ? 1 : 0;
        QVERIFY(actionable >=
                2); // Blocked + intentional user Done; a state assertion is not Ready.
    }

    void clearingDependenciesResumesTheAssignedTask_data() {
        QTest::addColumn<bool>("completeDependency");
        QTest::newRow("leader-edits-dependencies") << false;
        QTest::newRow("dependency-completes") << true;
    }

    void clearingDependenciesResumesTheAssignedTask() {
        QFETCH(bool, completeDependency);
        const auto prerequisite = task("Shared design");
        const auto secondDependency = task("Baseline");
        const auto dependent = task("Optimize inbox");
        const auto other = task("Unrelated work");
        QVERIFY(teams_->assignTask(team_, prerequisite, "dev1", "lead").ok());
        QVERIFY(
            teams_->moveTask(team_, prerequisite, state::blocked, "dev1", "Needs evidence").ok());
        QVERIFY(teams_->assignTask(team_, dependent, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, dependent, state::inProgress, "dev2").ok());
        QVERIFY(teams_
                    ->updateTask(team_, dependent,
                                 {{"depends_on", QJsonArray{prerequisite, secondDependency}}},
                                 "lead")
                    .ok());
        QVERIFY(
            teams_->moveTask(team_, dependent, state::blocked, "dev2", "Waits for design").ok());
        QVERIFY(teams_->assignTask(team_, other, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        Team persisted = *teams_->team(team_);
        auto plan = planning::create(1, persisted.integrationBranch);
        plan.state = planning::State::merged;
        plan.continuingTasks = {dependent};
        persisted.planningRounds.append(plan);
        QVERIFY(journal_->saveTeam(team_, persisted.revision, toJson(persisted),
                                   persisted.memberSessions()));
        reopen();
        host_.messages.clear();
        const auto checkout = get(dependent).worktree;
        const auto change = [&](const QJsonArray& dependencies, const QString& actor = "lead") {
            return teams_->updateTask(team_, dependent, {{"depends_on", dependencies}}, actor);
        };
        QVERIFY(!change({}, "dev2").ok());
        QVERIFY(!teams_
                     ->updateTask(
                         team_, dependent,
                         {{"depends_on", QJsonArray{}}, {"description", "Different scope"}}, "lead")
                     .ok());
        QVERIFY(change(QJsonArray{prerequisite}).ok());
        QVERIFY(teams_->team(team_)->outbox.isEmpty());
        if (completeDependency)
            QVERIFY(teams_
                        ->moveTask(team_, prerequisite, state::done, "user",
                                   "Synthetic verified completion", {}, true)
                        .ok());
        else
            QVERIFY(change({}).ok());
        QVERIFY(change(completeDependency ? QJsonArray{prerequisite} : QJsonArray{}).ok());
        QCOMPARE(teams_->team(team_)->outbox.size(), 1);
        QCOMPARE(get(dependent).state, state::blocked);
        QCOMPARE(get(dependent).owner, "dev2");
        QCOMPARE(get(dependent).worktree, checkout);
        QCOMPARE(get(prerequisite).state, completeDependency ? state::done : state::blocked);

        // The dependency and its delivery intent survive a restart before dispatch.
        reopen();
        const auto resumed = [&] {
            return std::count_if(
                host_.messages.cbegin(), host_.messages.cend(),
                [](const TeamMessage& m) { return m.kind == "dependency_resume"; });
        };
        const auto queued = teams_->team(team_)->outbox.first().toObject().value("id").toString();
        QVERIFY(teams_->assignmentWaitsForLaneTask("dev2", queued));
        QCoreApplication::processEvents();
        QCOMPARE(resumed(), 0);
        QVERIFY(
            teams_->moveTask(team_, other, state::blocked, "dev2", "Awaiting review input").ok());
        QTRY_COMPARE(resumed(), 1);
        const auto delivery =
            std::find_if(host_.messages.cbegin(), host_.messages.cend(),
                         [](const TeamMessage& m) { return m.kind == "dependency_resume"; });
        QCOMPARE(delivery->toSession, "dev2");
        QCOMPARE(delivery->pointAt, checkout);
        QCOMPARE(host_.pointed.value("dev2"), checkout);
        QVERIFY(teams_->moveTask(team_, dependent, state::inProgress, "dev2").ok());
        reopen();
        QVERIFY(teams_->team(team_)->outbox.isEmpty());
        QCOMPARE(resumed(), 1);
    }

    void aSpecThatMovedOnHoldsOnlyALiveAssignment_data() {
        QTest::addColumn<QString>("outcome");
        QTest::newRow("finished") << QStringLiteral("done");
        QTest::newRow("handed over") << QStringLiteral("handover");
        QTest::newRow("still the member's") << QStringLiteral("live");
    }

    void aSpecThatMovedOnHoldsOnlyALiveAssignment() {
        QFETCH(QString, outcome);
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        if (outcome == "handover")
            QVERIFY(teams_->handoverTask(team_, id, "dev2", "Dev 2 knows the cart", "lead").ok());
        else if (outcome == "done")
            QVERIFY(teams_->moveTask(team_, id, state::done, "user", "Verified", {}, true).ok());
        QTRY_VERIFY(teams_->team(team_)->outbox.isEmpty());
        // Stored before a restart: an assignment of an approved spec the task no longer
        // matches, and a later message to the same member behind it.
        Team stored = *teams_->team(team_);
        stored.planSdd = {
            {"task_links",
             QJsonObject{{"D1", QJsonObject{{"task", id}, {"shape", QJsonObject{}}}}}}};
        stored.outbox.append(QJsonObject{{"id", "old-assignment"},
                                         {"kind", "assignment"},
                                         {"to", "dev1"},
                                         {"task_id", id},
                                         {"body", "Work on Cart."}});
        stored.outbox.append(QJsonObject{
            {"id", "later-note"}, {"kind", "nudge"}, {"to", "dev1"}, {"body", "Go on."}});
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        host_.messages.clear();
        reopen();
        const auto sent = [&](const QString& messageId) {
            return std::any_of(host_.messages.cbegin(), host_.messages.cend(),
                               [&](const TeamMessage& message) { return message.id == messageId; });
        };
        if (outcome == "live") {
            // It may still be delivered once the spec matches, and nothing passes it.
            QTest::qWait(50);
            QCOMPARE(teams_->team(team_)->outbox.size(), 2);
            QVERIFY(!sent(QStringLiteral("later-note")));
            return;
        }
        QTRY_VERIFY(teams_->team(team_)->outbox.isEmpty());
        QVERIFY(sent(QStringLiteral("later-note")));
        QVERIFY(!sent(QStringLiteral("old-assignment")));
    }

    void dependenciesMustBeDoneFirst() {
        const QString first = task("Schema");
        const QString second = task("Endpoint", {first});
        QVERIFY(teams_->assignTask(team_, second, "dev2", "lead").ok());
        const auto refused = teams_->moveTask(team_, second, state::inProgress, "dev2");
        QCOMPARE(refused.error.value_or(TeamError{}).code, QStringLiteral("dependencies_open"));
        // Tasks cannot wait for each other in a circle, however long.
        const QString third = task("Third", {second});
        QCOMPARE(teams_->updateTask(team_, first, {{"depends_on", QJsonArray{third}}}, "lead")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("dependency_cycle"));
        QVERIFY(get(first).dependsOn.isEmpty());
        QVERIFY(refused.error->message.contains(first));
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        for (const QString& next : {state::inProgress})
            QVERIFY(teams_->moveTask(team_, first, next, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, first, state::inReview, "dev1").ok());
        QVERIFY(
            teams_
                ->moveTask(team_, first, state::done, "user", "Explicit fixture closure", {}, true)
                .ok());
        QVERIFY(teams_->moveTask(team_, second, state::inProgress, "dev2").ok());
    }

    void criteriaTextIsTheLeadersAndTheMarkIsTheOwners() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(
            teams_->setCriteria(team_, id, {"Changed"}, "dev1").error.value_or(TeamError{}).code,
            QStringLiteral("role_forbidden"));
        QCOMPARE(
            teams_->setCriteria(team_, id, {"Changed"}, "rev").error.value_or(TeamError{}).code,
            QStringLiteral("role_forbidden"));
        QVERIFY(teams_
                    ->updateTask(team_, id,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}},
                                 "dev1")
                    .ok());
        QCOMPARE(teams_
                     ->updateTask(team_, id,
                                  {{"met", QJsonArray{QJsonObject{{"index", 1}, {"met", true}}}}},
                                  "dev2")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("not_owner"));
        QCOMPARE(teams_->updateTask(team_, id, {{"title", "Mine now"}}, "dev1")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("role_forbidden"));
        QVERIFY(teams_->setCriteria(team_, id, {"It works", "It is fast"}, "lead").ok());
        const Task& changed = get(id);
        QCOMPARE(changed.criteria.size(), 2);
        QVERIFY(changed.criteria.at(0).met); // unchanged text keeps its mark
        QVERIFY(!changed.criteria.at(1).met);
        const HistoryEntry& entry = changed.history.last();
        QCOMPARE(entry.kind, QStringLiteral("criteria"));
        QCOMPARE(entry.data.value("from").toArray().at(1).toString(),
                 QStringLiteral("It is tested"));
        QCOMPARE(entry.data.value("to").toArray().at(1).toString(), QStringLiteral("It is fast"));
        // A note and a pull request come from the owner.
        QVERIFY(
            teams_->updateTask(team_, id, {{"note", "Half done"}, {"pull_request", "#12"}}, "dev1")
                .ok());
        QCOMPARE(get(id).pullRequest, QStringLiteral("#12"));
    }

    void requirementsWrittenElsewhereAreTheUsers() {
        QVERIFY(!teams_->remove(team_));
        Team team = standard(false);
        team_ = teams_->create(team, "user").teamId;
        QCOMPARE(teams_->createTask(team_, {.title = "T", .criteria = {"x"}}, "lead")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("role_forbidden"));
        QString id;
        QVERIFY(teams_->createTask(team_, {.title = "T"}, "lead", &id).ok());
        QCOMPARE(teams_->setCriteria(team_, id, {"x"}, "lead").error.value_or(TeamError{}).code,
                 QStringLiteral("role_forbidden"));
        QVERIFY(teams_->setCriteria(team_, id, {"x"}, "user").ok());
    }

    // The user plans with the leader first: the leader creates no task until the user ends
    // planning, and is then told to create the tasks they agreed on.
    void planningHoldsTheLeadersTasksUntilTheUserEndsIt() {
        QVERIFY(!teams_->remove(team_));
        Team team = standard();
        team.goal = QStringLiteral("Ship the checkout");
        team.planning = true;
        team_ = teams_->create(team, "user").teamId;
        QVERIFY(team_ > 0);
        QVERIFY(!host_.messages.isEmpty());
        QVERIFY(host_.messages.last().body.contains("Create no task until the user ends planning"));
        QCOMPARE(
            teams_->createTask(team_, {.title = "Early"}, "lead").error.value_or(TeamError{}).code,
            QStringLiteral("team_planning"));
        QVERIFY(teams_->createTask(team_, {.title = "From the user"}, "user").ok());
        QCOMPARE(
            teams_->update(team_, {{"planning", false}}, "lead").error.value_or(TeamError{}).code,
            QStringLiteral("forbidden"));
        QVERIFY(teams_->team(team_)->planning);

        const auto sent = host_.messages.size();
        QVERIFY(teams_->update(team_, {{"planning", false}}, "user").ok());
        QVERIFY(!teams_->team(team_)->planning);
        QTRY_VERIFY(host_.messages.size() > sent);
        const TeamMessage& ended = host_.messages.last();
        QCOMPARE(ended.toSession, QStringLiteral("lead"));
        QVERIFY(ended.body.contains("The user ended planning"));
        QVERIFY(teams_->createTask(team_, {.title = "Agreed"}, "lead").ok());

        reopen();
        QVERIFY(!teams_->team(team_)->planning);
    }

    void managedPlanningStartIsOwnerFencedAndReplaysAcrossRestart() {
        const auto revision = teams_->team(team_)->revision;
        const QJsonObject request{{"expected_team_revision", revision}, {"request_id", "start-1"}};
        const auto code = [](const TeamResult& result) {
            return result.error.value_or(TeamError{}).code;
        };
        QCOMPARE(code(teams_->startPlanning(team_, request, "lead")), QStringLiteral("forbidden"));
        QCOMPARE(code(teams_->startPlanning(
                     team_, {{"expected_team_revision", "1"}, {"request_id", "start-1"}}, "user")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(code(teams_->startPlanning(
                     team_, {{"expected_team_revision", revision - 1}, {"request_id", "start-1"}},
                     "user")),
                 QStringLiteral("stale_revision"));
        QVERIFY(teams_->startPlanning(team_, request, "user").ok());
        const auto* round = teams_->team(team_)->activePlanningRound();
        QVERIFY(round);
        const auto id = round->id;
        const auto branch = round->branch(team_);
        QVERIFY(branch.endsWith(id));
        const auto committedRevision = teams_->team(team_)->revision;
        QCOMPARE(code(teams_->update(team_, {{"planning", false}}, "user")),
                 QStringLiteral("planning_conflict"));
        QCOMPARE(code(teams_->update(team_, {{"planning", "false"}}, "user")),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(code(teams_->update(team_, {{"integration_branch", "other"}}, "user")),
                 QStringLiteral("planning_conflict"));
        QCOMPARE(teams_->team(team_)->revision, committedRevision);

        reopen();
        QVERIFY(teams_->team(team_)->planning);
        QVERIFY(teams_->team(team_)->activePlanningRound());
        QCOMPARE(teams_->team(team_)->activePlanningRound()->id, id);
        QVERIFY(teams_->startPlanning(team_, request, "user").ok());
        QCOMPARE(teams_->team(team_)->revision, committedRevision);
        QCOMPARE(
            code(teams_->startPlanning(
                team_, {{"expected_team_revision", committedRevision}, {"request_id", "start-1"}},
                "user")),
            QStringLiteral("planning_conflict"));
    }

    void unreadableManagedPlanningRecordCannotBecomeLegacy() {
        const auto legacy =
            teamFromJson(QJsonObject{{"planning", true}, {"planning_document_mode", false}});
        QVERIFY(legacy.planning);
        QVERIFY(!legacy.hasManagedPlanning());
        const QJsonArray unknown{QJsonObject{{"id", "unknown"}, {"state", "new_state"}}};
        const auto unreadable = teamFromJson(QJsonObject{
            {"planning", false}, {"planning_rounds", unknown}, {"planning_document_mode", false}});
        QVERIFY(unreadable.planning);
        QVERIFY(unreadable.hasManagedPlanning());
        QVERIFY(!unreadable.activePlanningRound());
        QCOMPARE(toJson(unreadable).value("planning_rounds").toArray(), unknown);
    }

    void anExistingPlanningRoundStopsBlockingTheBoard() {
        const auto prerequisite = task("Shared changes");
        const auto first = task("Optimization", {prerequisite});
        const auto next = task("Measure the optimization");
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        Team older = *teams_->team(team_);
        older.planning = true;
        older.planApproved = false;
        older.task(first)->assignmentHeld = true;
        auto round = planning::create(1, older.integrationBranch);
        round.state = planning::State::waitingOwner;
        round.commit = QString(40, u'a');
        older.planningRounds.append(round);
        QJsonObject document = toJson(older);
        document.remove("planning_document_mode");
        QVERIFY(journal_->saveTeam(team_, older.revision, document, older.memberSessions()));

        reopen();
        const auto* loaded = teams_->team(team_);
        QVERIFY(loaded->planningDocument);
        QVERIFY(loaded->planApproved);
        QVERIFY(!loaded->activePlanningRound());
        const auto* archived = loaded->planningRoundById(round.id);
        QVERIFY(archived);
        QCOMPARE(archived->commit, round.commit);
        QVERIFY(!get(first).assignmentHeld);
        QCOMPARE(loaded->outbox.size(), 1);
        const auto oldPlanAction = teams_->startPlanning(
            team_, {{"expected_team_revision", loaded->revision}, {"request_id", "legacy-action"}},
            "user");
        QVERIFY(!oldPlanAction.ok());
        QVERIFY(teams_->assignTask(team_, next, "dev2", "lead").ok());
        QCOMPARE(get(next).owner, QStringLiteral("dev2"));
        QVERIFY(teams_->updateTask(team_, first, {{"depends_on", QJsonArray{}}}, "lead").ok());
        QVERIFY(teams_->moveTask(team_, first, state::inProgress, "dev1").ok());
        const int queued = teams_->team(team_)->outbox.size();
        reopen();
        QCOMPARE(teams_->team(team_)->outbox.size(), queued);
    }

    void retiredPlanningReviewsReturnToOwner() {
        auto legacy = planning::create(1, "integration");
        legacy.revision = 4;
        legacy.state = planning::State::waitingReview;
        legacy.commit = QString(40, u'b');
        legacy.scopeCommit = legacy.commit;
        legacy.reviewer = "rev";
        legacy.reviewRequest = "old-review";
        auto restored = planning::fromJson(planning::toJson(legacy));
        QVERIFY(restored);
        QCOMPARE(restored->state, planning::State::approved);
        QCOMPARE(restored->scopeCommit, legacy.commit);

        legacy.state = planning::State::changesRequested;
        legacy.findings = QJsonArray{"Prior finding"};
        restored = planning::fromJson(planning::toJson(legacy));
        QVERIFY(restored);
        QCOMPARE(restored->state, planning::State::waitingOwner);
        QVERIFY(restored->scopeCommit.isEmpty());
        QCOMPARE(restored->findings, legacy.findings);
    }

    void planningFinalizationNeedsOwnerAndExactHostFacts_data() {
        QTest::addColumn<bool>("mergedElsewhere");
        QTest::addColumn<bool>("editAfterTargetChange");
        QTest::newRow("repair-open-target") << false << false;
        QTest::newRow("wrong-target-merge") << true << false;
        QTest::newRow("edit-retains-pr-hold") << false << true;
    }

    void planningFinalizationNeedsOwnerAndExactHostFacts() {
        QFETCH(bool, mergedElsewhere);
        QFETCH(bool, editAfterTargetChange);
        Team fresh = *teams_->team(team_);
        fresh.planApproved = false;
        QVERIFY(journal_->saveTeam(team_, fresh.revision, toJson(fresh), fresh.memberSessions()));
        reopen();
        const auto held = task("Assigned before Planning");
        QVERIFY(teams_->assignTask(team_, held, "dev2", "lead").ok());
        QVERIFY(get(held).assignmentHeld);
        const auto revision = teams_->team(team_)->revision;
        QVERIFY(teams_
                    ->startPlanning(
                        team_,
                        {{"expected_team_revision", revision}, {"request_id", "start-review"}},
                        "user")
                    .ok());
        auto id = teams_->team(team_)->activePlanningRound()->id;
        const QString base(40, u'a');
        const QString initial(40, u'b');
        const QString amended(40, u'c');
        const QString merge(40, u'd');
        const QString url = "https://github.com/example/checkout/pull/29";
        const auto repositoryId = completion::repositoryId(url);
        QVERIFY(!teams_->recordPlanningCheckout(team_, id, "/fixture-only", base, {}));
        QVERIFY(!teams_->recordPlanningWrite(team_, "lead", id, 0, initial, {}));
        const auto action = [&](const QString& kind, const QString& actor, const QString& request,
                                QJsonObject payload = {}) {
            payload.insert("round_id", id);
            payload.insert("expected_revision",
                           teams_->team(team_)->planningRounds.last().revision);
            payload.insert("request_id", request);
            return teams_->planningAction(team_, kind, payload, actor);
        };
        QVERIFY(action("present", "lead", "present-1").ok());
        QVERIFY(!action("scope", "lead", "scope-1", {{"approved", true}}).ok());
        QVERIFY(!action("review", "lead", "review-1").ok());
        QVERIFY(!action("verdict", "rev", "verdict-1").ok());
        QVERIFY(!action("merge", "user", "before-lock").ok());
        QVERIFY(action("scope", "user", "scope-1", {{"approved", true}}).ok());
        QVERIFY(action("scope", "user", "scope-1", {{"approved", true}}).ok());
        QVERIFY(!action("merge", "user", "missing-origin").ok());
        QVERIFY(teams_->recordPlanningCheckout(team_, id, "/different", base, repositoryId));
        QVERIFY(!teams_->recordPlanningCheckout(team_, id, "/fixture-only", base, repositoryId));
        QVERIFY(
            teams_->recordPlanningCheckout(team_, id, "/fixture-only", base, QString(64, u'9')));
        QCOMPARE(teams_->team(team_)->activePlanningRound()->scopeCommit, initial);
        QVERIFY(teams_->team(team_)->outbox.isEmpty());

        QVERIFY(!teams_->recordPlanningWrite(team_, "lead", id, 1, amended, {}));
        QCOMPARE(teams_->team(team_)->activePlanningRound()->state, planning::State::draft);
        QVERIFY(!action("merge", "user", "stale-lock").ok());
        QVERIFY(action("present", "lead", "present-2").ok());
        QVERIFY(action("scope", "user", "scope-2", {{"approved", true}}).ok());
        QVERIFY(teams_->update(team_, {{"merge_policy", "leader"}}, "user").ok());
        QVERIFY(!action("merge", "lead", "leader-cannot-finalize").ok());
        QVERIFY(!action("merge", "rev", "reviewer-cannot-finalize").ok());
        QVERIFY(teams_->team(team_)->activePlanningRound()->reviewer.isEmpty());
        QVERIFY(action("merge", "user", "merge-1").ok());
        reopen();
        QCOMPARE(teams_->team(team_)->activePlanningRound()->state, planning::State::merging);
        QVERIFY(teams_->planningMergeResult(team_, id, 2, {.error = "offline"}).ok());
        QCOMPARE(teams_->team(team_)->activePlanningRound()->state, planning::State::mergeFailed);
        QVERIFY(action("merge", "user", "merge-2").ok());

        planning::PullRequest fact{.url = url,
                                   .repositoryId = repositoryId,
                                   .headRepositoryId = repositoryId,
                                   .baseBranch = "integration",
                                   .headBranch =
                                       teams_->team(team_)->activePlanningRound()->branch(team_),
                                   .head = amended,
                                   .state = "open"};
        auto fork = fact;
        fork.headRepositoryId = QString(64, u'1');
        QVERIFY(!teams_->beginPlanningMergeSubmission(team_, id, 2, fork));
        QVERIFY(teams_->team(team_)->activePlanningRound()->pullRequest.isEmpty());
        teams_->endPlanningMergeSubmission(team_);
        QVERIFY(!teams_->beginPlanningMergeSubmission(team_, id, 2, fact));
        QCOMPARE(teams_->team(team_)->activePlanningRound()->pullRequest, url);
        teams_->endPlanningMergeSubmission(team_);

        auto wrongBase = fact;
        wrongBase.baseBranch = "main";
        if (mergedElsewhere) {
            wrongBase.state = "merged";
            wrongBase.mergeCommit = merge;
            wrongBase.mergeRequested = true;
        }
        QVERIFY(teams_->planningMergeResult(team_, id, 2, wrongBase).ok());
        reopen();
        QVERIFY(teams_->team(team_)->planning);
        QVERIFY(!teams_->team(team_)->planApproved);
        const auto& blocked = teams_->team(team_)->planningRounds.last();
        QCOMPARE(blocked.state, planning::State::mergeFailed);
        QCOMPARE(blocked.mergeBlock.value("expected_base").toString(),
                 QStringLiteral("integration"));
        QCOMPARE(blocked.mergeBlock.value("actual_base").toString(), QStringLiteral("main"));
        QCOMPARE(blocked.mergeBlock.value("pull_request").toString(), url);
        QCOMPARE(blocked.mergeBlock.value("merge_requested").toBool(), mergedElsewhere);
        QCOMPARE(action("merge", "lead", "merge-2").error.value_or(TeamError{}).code,
                 QStringLiteral("forbidden"));
        fact.state = "merged";
        fact.mergeCommit = merge;
        if (mergedElsewhere) {
            QCOMPARE(blocked.mergeBlock.value("host_merge_commit").toString(), merge);
            QVERIFY(!action("merge", "user", "merge-3").ok());
            QVERIFY(!teams_->planningMergeResult(team_, id, 2, fact).ok());
            QCOMPARE(teams_->team(team_)->tasks.size(), 1);
            QVERIFY(get(held).assignmentHeld);
            return;
        }
        if (editAfterTargetChange) {
            const QString replacement(40, u'e');
            QVERIFY(!teams_->recordPlanningWrite(team_, "lead", id, 2, replacement, {}));
            QVERIFY(action("present", "lead", "present-3").ok());
            QVERIFY(action("scope", "user", "scope-3", {{"approved", true}}).ok());
            reopen();
            QVERIFY(!teams_->team(team_)->activePlanningRound()->mergeBlock.isEmpty());
            QVERIFY(action("merge", "user", "merge-revised").ok());
            fact.head = replacement;
            QVERIFY(!teams_->beginPlanningMergeSubmission(team_, id, 3, fact));
            teams_->endPlanningMergeSubmission(team_);
            return;
        }
        QVERIFY(action("merge", "user", "merge-3").ok());
        reopen();
        QVERIFY(!action("merge", "lead", "merge-2").ok());
        QVERIFY(action("merge", "user", "merge-3").ok());
        QVERIFY(teams_->planningMergeResult(team_, id, 2, {.error = "offline"}).ok());
        QVERIFY(!teams_->team(team_)->planningRounds.last().mergeBlock.isEmpty());
        QVERIFY(action("merge", "user", "merge-4").ok());
        QVERIFY(teams_->planningMergeResult(team_, id, 2, fact).ok());
        QVERIFY(!teams_->team(team_)->planning);
        QVERIFY(teams_->team(team_)->planningRounds.last().mergeBlock.isEmpty());
        QCOMPARE(teams_->team(team_)->planningRounds.last().mergeCommit, merge);
        QCOMPARE(teams_->team(team_)->tasks.size(), 1);
        QVERIFY(teams_->team(team_)->planApproved);
        const auto decisions = teams_->team(team_)->decisions;
        QVERIFY(std::any_of(decisions.cbegin(), decisions.cend(), [](const auto& decision) {
            return decision.kind == "first_plan" && decision.state == "withdrawn";
        }));
        QVERIFY(!teams_->planningMergeResult(team_, id, 2, fact).ok());

        const QJsonObject releaseHeld{
            {"round_id", id}, {"expected_revision", 2}, {"task_id", held}};
        const auto heldBeforeRelease = teams_->moveTask(team_, held, state::inProgress, "dev2");
        QVERIFY(heldBeforeRelease.error);
        QCOMPARE(heldBeforeRelease.error->code, QStringLiteral("team_planning"));
        host_.failPlanningAssignment = true;
        QVERIFY(teams_->releasePlanningTask(team_, releaseHeld, "user").ok());
        const auto direct = task("Owner assigns directly");
        QVERIFY(!direct.isEmpty());
        QVERIFY(teams_->assignTask(team_, direct, "dev1", "user").ok());
        auto pointAttempts = host_.pointAttempts;
        host_.pointError = "The checkout is busy.";
        reopen();
        QTRY_VERIFY(host_.pointAttempts >= pointAttempts + 2);
        QCOMPARE(host_.failedPlanningAssignments, 0);
        QCOMPARE(teams_->team(team_)->outbox.size(), 2);
        host_.pointError.clear();
        host_.pretendPointSuccess = true;
        pointAttempts = host_.pointAttempts;
        reopen();
        QTRY_VERIFY(host_.pointAttempts >= pointAttempts + 2);
        QCOMPARE(host_.failedPlanningAssignments, 0);
        QCOMPARE(teams_->team(team_)->outbox.size(), 2);
        host_.pretendPointSuccess = false;
        // Both delivery intents must be durable before the event loop can send anything.
        reopen();
        QTRY_COMPARE(host_.failedPlanningAssignments, 2);
        QCOMPARE(teams_->team(team_)->outbox.size(), 2);
        host_.failPlanningAssignment = false;
        reopen();
        QVERIFY(teams_->releasePlanningTask(team_, releaseHeld, "user").ok());
        const auto assignments = [&](const QString& task, const QString& owner) {
            return std::count_if(
                host_.messages.cbegin(), host_.messages.cend(), [&](const auto& m) {
                    return m.kind == "assignment" && m.taskId == task && m.toSession == owner;
                });
        };
        QTRY_COMPARE(assignments(held, "dev2"), 1);
        QTRY_COMPARE(assignments(direct, "dev1"), 1);
        QTRY_VERIFY(teams_->team(team_)->outbox.isEmpty());
        QCOMPARE(assignments(held, "dev2"), 1);
        QCOMPARE(assignments(direct, "dev1"), 1);

        const auto firstPlan = id;
        const auto running = task("Already running");
        const auto waiting = task("Waiting for owner");
        QVERIFY(!running.isEmpty());
        QVERIFY(!waiting.isEmpty());
        QCOMPARE(get(running).planningRound, firstPlan);
        QCOMPARE(get(running).planningRelease, firstPlan);
        // An earlier Engine left this same new task waiting for an unnecessary release.
        Team priorFormat = *teams_->team(team_);
        priorFormat.task(running)->planningRelease.clear();
        QVERIFY(journal_->saveTeam(team_, priorFormat.revision, toJson(priorFormat),
                                   priorFormat.memberSessions()));
        reopen();
        QCOMPARE(get(running).planningRelease, firstPlan);
        const QJsonObject release{{"round_id", id}, {"expected_revision", 2}, {"task_id", running}};
        QVERIFY(!teams_->releasePlanningTask(team_, release, "lead").ok());
        QVERIFY(teams_->assignTask(team_, running, "dev1", "lead").ok());
        QVERIFY(!get(running).assignmentHeld);
        QVERIFY(teams_->moveTask(team_, running, state::inProgress, "dev1").ok());
        QVERIFY(teams_
                    ->startPlanning(team_,
                                    {{"expected_team_revision", teams_->team(team_)->revision},
                                     {"request_id", "round-2"}},
                                    "user")
                    .ok());
        id = teams_->team(team_)->activePlanningRound()->id;
        QVERIFY(id != firstPlan);
        QCOMPARE(get(running).state, state::inProgress);
        QVERIFY(!teams_->assignTask(team_, waiting, "dev2", "user").ok());
        QVERIFY(!teams_->createTask(team_, {.title = "Too early"}, "lead").ok());
        QVERIFY(!teams_->updateTask(team_, running, {{"description", "New scope"}}, "lead").ok());
        QVERIFY(teams_->updateTask(team_, running, {{"note", "Still working"}}, "dev1").ok());
        QVERIFY(!teams_->recordPlanningCheckout(team_, id, "/fixture-only-round-2", base,
                                                repositoryId));
        QVERIFY(!teams_->recordPlanningWrite(team_, "lead", id, 0, initial, {}));
        QVERIFY(
            action("present", "lead", "present-round-2", {{"affected_tasks", QJsonArray{running}}})
                .ok());
        QVERIFY(!action("scope", "user", "scope-round-2", {{"approved", true}}).ok());
        QVERIFY(!action("impact", "lead", "impact-round-2",
                        {{"task_id", running}, {"decision", "apply"}})
                     .ok());
        QVERIFY(action("impact", "user", "impact-round-2",
                       {{"task_id", running}, {"decision", "apply"}})
                    .ok());
        QVERIFY(action("scope", "user", "scope-round-2", {{"approved", true}}).ok());
        QCOMPARE(get(running).planningRound,
                 firstPlan); // The decision does not silently change scope.
        QCOMPARE(teams_->team(team_)->lastMergedPlan()->id, firstPlan);
    }

    void mergedPlanRecoversAnOmittedOwnerImpact() {
        const auto running = task("Existing scope");
        const auto unchanged = task("Keep scope");
        const auto waiting = task("Never started");
        QVERIFY(teams_->assignTask(team_, running, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, running, state::inProgress, "dev1").ok());
        QVERIFY(teams_->assignTask(team_, unchanged, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, unchanged, state::inProgress, "dev2").ok());
        Team stored = *teams_->team(team_);
        auto round = planning::create(1, stored.integrationBranch);
        round.state = planning::State::merged;
        round.commit = QString(40, u'a');
        round.scopeCommit = round.commit;
        round.revision = 10;
        round.continuingTasks = {running, unchanged};
        stored.planningRounds.append(round);
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        reopen();

        const auto live = [&] { return teams_->team(team_); };
        QVERIFY(live()->lastMergedPlan());
        const auto projected = [&] {
            return teams_->teamJson(*live())
                .value("last_merged_plan")
                .toObject()
                .value("impact_options")
                .toArray();
        };
        QCOMPARE(projected(), (QJsonArray{running, unchanged}));
        const QJsonObject changes{{"title", "Revised scope"},
                                  {"planning_round_id", round.id},
                                  {"planning_revision", round.revision}};
        const auto refusal = teams_->updateTask(team_, running, changes, "lead");
        QVERIFY(refusal.error);
        QCOMPARE(refusal.error->code, QStringLiteral("planning_impact_required"));
        QJsonObject decision{{"round_id", round.id},
                             {"expected_revision", round.revision},
                             {"request_id", "impact-apply"},
                             {"decision", "apply"},
                             {"task_id", running}};
        QVERIFY(!teams_->planningAction(team_, "impact", decision, "lead").ok());
        auto other = decision;
        other.insert("expected_revision", round.revision - 1);
        QVERIFY(!teams_->planningAction(team_, "impact", other, "user").ok());
        other = decision;
        other.insert("task_id", waiting);
        QVERIFY(!teams_->planningAction(team_, "impact", other, "user").ok());
        QCOMPARE(get(running).title, QStringLiteral("Existing scope"));

        QVERIFY(teams_->planningAction(team_, "impact", decision, "user").ok());
        reopen();
        const auto wakes = live()->outbox.size();
        QVERIFY(wakes > 0);
        QVERIFY(teams_->planningAction(team_, "impact", decision, "user").ok());
        QCOMPARE(live()->outbox.size(), wakes);
        QCOMPARE(live()->lastMergedPlan()->scopeCommit, round.commit);
        QCOMPARE(projected(), QJsonArray{unchanged});
        QCOMPARE(get(running).title, QStringLiteral("Existing scope"));
        QVERIFY(teams_->updateTask(team_, running, changes, "lead").ok());
        QCOMPARE(get(running).title, QStringLiteral("Revised scope"));
        QCOMPARE(get(running).state, state::inProgress);
        QCOMPARE(get(running).owner, QStringLiteral("dev1"));

        QJsonObject keep = decision;
        keep.insert("request_id", "impact-keep");
        keep.insert("task_id", unchanged);
        keep.insert("decision", "keep");
        QVERIFY(teams_->planningAction(team_, "impact", keep, "user").ok());
        QVERIFY(projected().isEmpty());
        QCOMPARE(live()->outbox.size(), wakes);
        QVERIFY(!teams_->updateTask(team_, unchanged, changes, "lead").ok());
    }

    void handoverMovesTheWorktreeAndKeepsOneOwner() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(
            teams_->handoverTask(team_, id, "dev2", "", "lead").error.value_or(TeamError{}).code,
            QStringLiteral("invalid_payload"));
        QCOMPARE(teams_->handoverTask(team_, id, "dev2", "Busy", "dev1")
                     .error.value_or(TeamError{})
                     .code,
                 QStringLiteral("role_forbidden"));
        QCOMPARE(get(id).owner, QStringLiteral("dev1"));
        host_.messages.clear();
        QVERIFY(teams_->handoverTask(team_, id, "dev2", "Dev 1 is on the API", "lead").ok());
        const Task& moved = get(id);
        QCOMPARE(moved.owner, QStringLiteral("dev2"));
        QCOMPARE(moved.branch, QStringLiteral("team/%1/T-1").arg(team_));
        QCOMPARE(moved.state, state::inProgress);
        QCOMPARE(host_.pointed.value("dev2"), QStringLiteral("/wt/T-1"));
        // The previous owner leaves the worktree that is not its own any more.
        QCOMPARE(host_.pointed.value("dev1"), absoluteTestPath(QStringLiteral("repo")));
        QCOMPARE(host_.messages.size(), 1);
        QVERIFY(host_.messages.first().body.contains("handed over"));
        QVERIFY(host_.messages.first().body.contains("History:"));
        QCOMPARE(host_.notes.size(), 1);
        QCOMPARE(host_.notes.first().first, QStringLiteral("dev1"));
        QCOMPARE(moved.history.last().data.value("reason").toString(),
                 QStringLiteral("Dev 1 is on the API"));
    }

    void handoverLeavesAPreviousOwnerThatStandsElsewhere() {
        // Its next task is queued: the conversation is in that task's worktree already.
        const QString first = task("Cart");
        const QString second = task("Checkout");
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        QVERIFY(teams_->assignTask(team_, second, "dev1", "lead").ok());
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-2"));
        QVERIFY(teams_->handoverTask(team_, first, "dev2", "Dev 1 has Checkout", "lead").ok());
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-2"));
        QVERIFY(teams_->team(team_)->relocations.isEmpty());

        // Held for the first plan: the owner never entered the task's worktree.
        QVERIFY(!teams_->remove(team_));
        Team unapproved = standard();
        unapproved.planApproved = false;
        team_ = teams_->create(unapproved, "user").teamId;
        host_.conversations["dev1"].worktree = QStringLiteral("/elsewhere");
        host_.pointed.clear();
        const QString held = task("Cart");
        QVERIFY(teams_->assignTask(team_, held, "dev1", "lead").ok());
        QVERIFY(get(held).assignmentHeld);
        QVERIFY(teams_->handoverTask(team_, held, "dev2", "Dev 2 knows the cart", "lead").ok());
        QVERIFY(!host_.pointed.contains("dev1"));
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/elsewhere"));
        QVERIFY(teams_->team(team_)->relocations.isEmpty());
    }

    void aBusyPreviousOwnerLeavesWhenItsTurnEnds() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        host_.busy.insert("dev1");
        QVERIFY(teams_->handoverTask(team_, id, "dev2", "Dev 1 is on the API", "lead").ok());
        QCOMPARE(get(id).owner, QStringLiteral("dev2"));
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-1"));
        QCOMPARE(teams_->team(team_)->relocations,
                 QList<Relocation>({{.session = "dev1", .from = "/wt/T-1"}}));
        const auto waits = [this, &id] {
            const QList<HistoryEntry> history = get(id).history;
            return std::any_of(history.cbegin(), history.cend(), [](const HistoryEntry& entry) {
                return entry.kind == "worktree" && entry.text.contains("when its turn ends");
            });
        };
        QVERIFY(waits());

        // The move is stored with the team, and a turn that is still running keeps it.
        reopen();
        QCOMPARE(teams_->team(team_)->relocations.size(), 1);
        teams_->memberTurnEnded("dev2");
        QCOMPARE(teams_->team(team_)->relocations.size(), 1);

        host_.busy.clear();
        teams_->memberTurnEnded("dev1");
        QCOMPARE(host_.conversations.value("dev1").worktree,
                 absoluteTestPath(QStringLiteral("repo")));
        QVERIFY(teams_->team(team_)->relocations.isEmpty());
    }

    void aWaitingMoveGoesToTheTaskThePreviousOwnerStillHas() {
        const QString first = task("Cart");
        const QString second = task("Checkout");
        QVERIFY(teams_->assignTask(team_, first, "dev1", "lead").ok());
        host_.busy.insert("dev1");
        QVERIFY(teams_->handoverTask(team_, first, "dev2", "Dev 2 knows the cart", "lead").ok());
        // Assigned during the turn: the conversation cannot enter this worktree either.
        QVERIFY(teams_->assignTask(team_, second, "dev1", "lead").ok());
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-1"));
        host_.busy.clear();
        teams_->memberTurnEnded("dev1");
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-2"));
        QVERIFY(teams_->team(team_)->relocations.isEmpty());
    }

    void aTaskHandedBackKeepsItsOwnerInTheWorktree() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        host_.busy.insert("dev1");
        QVERIFY(teams_->handoverTask(team_, id, "dev2", "Dev 2 knows the cart", "lead").ok());
        QVERIFY(teams_->handoverTask(team_, id, "dev1", "Dev 2 is away", "lead").ok());
        // Dev 2 was free and left at once; Dev 1 owns the task again and stays.
        QCOMPARE(host_.conversations.value("dev2").worktree,
                 absoluteTestPath(QStringLiteral("repo")));
        host_.busy.clear();
        teams_->memberTurnEnded("dev1");
        QCOMPARE(host_.conversations.value("dev1").worktree, QStringLiteral("/wt/T-1"));
        QVERIFY(teams_->team(team_)->relocations.isEmpty());
    }

    void assignmentIsDeliveredWhenTheConversationCannotBeMoved() {
        // Several tasks, so that recording the failure reallocates the stored list.
        for (int index = 0; index < 8; ++index)
            (void)task(QStringLiteral("Filler %1").arg(index));
        const QString id = task("Cart");
        host_.pointError = QStringLiteral("The conversation is running a turn.");
        host_.messages.clear();
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(host_.messages.size(), 1);
        QCOMPARE(host_.messages.first().toSession, QStringLiteral("dev1"));
        QCOMPARE(host_.messages.first().taskId, id);
        QVERIFY(host_.messages.first().body.contains(QStringLiteral("\"Cart\"")));
        QVERIFY(get(id).history.last().text.contains("was not moved"));
        QVERIFY(!host_.pointed.contains("dev1"));
    }

    void aMoveRetriedWithTheSameFailureIsNotedOnce() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        // A Planning assignment waits in the outbox until its owner stands in the checkout.
        Team stored = *teams_->team(team_);
        stored.outbox.append(QJsonObject{{"id", "planned-cart"},
                                         {"kind", "assignment"},
                                         {"to", "dev1"},
                                         {"task_id", id},
                                         {"body", "Work on Cart."},
                                         {"point_at", get(id).worktree},
                                         {"planning_assignment", true}});
        const qsizetype queued = stored.outbox.size();
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        host_.pointError =
            QStringLiteral("Wait for the turn to finish before switching worktrees.");
        const auto noted = [&] {
            const auto& history = get(id).history;
            return std::count_if(history.cbegin(), history.cend(), [](const HistoryEntry& entry) {
                return entry.kind == "worktree" && entry.text.contains("was not moved");
            });
        };
        auto attempts = host_.pointAttempts;
        reopen();
        QTRY_VERIFY(host_.pointAttempts > attempts);
        QCOMPARE(noted(), 1);
        const qint64 revision = teams_->team(team_)->revision;
        // Each restart sends the outbox at once; the retry fails the same way.
        for (int retry = 0; retry < 2; ++retry) {
            attempts = host_.pointAttempts;
            reopen();
            QTRY_VERIFY(host_.pointAttempts > attempts);
        }
        QCOMPARE(noted(), 1);
        QCOMPARE(teams_->team(team_)->revision, revision);
        QCOMPARE(teams_->team(team_)->outbox.size(), queued);
        // Another failure is told.
        host_.pointError = QStringLiteral("The conversation is running a turn.");
        attempts = host_.pointAttempts;
        reopen();
        QTRY_VERIFY(host_.pointAttempts > attempts);
        QCOMPARE(noted(), 2);
    }

    void aPlanningAssignmentWhoseWorktreeIsGoneIsWithdrawn() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        const QString gone = get(id).worktree;
        // Stored before a restart: the Planning assignment, and a later message to the same
        // member, which waits behind it.
        Team stored = *teams_->team(team_);
        stored.outbox.append(QJsonObject{{"id", "planned-cart"},
                                         {"kind", "assignment"},
                                         {"to", "dev1"},
                                         {"task_id", id},
                                         {"body", "Work on Cart."},
                                         {"point_at", gone},
                                         {"planning_assignment", true}});
        stored.outbox.append(QJsonObject{
            {"id", "later"}, {"kind", "team"}, {"to", "dev1"}, {"body", "Later news."}});
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        host_.pointError = QStringLiteral("The target worktree does not exist.");
        host_.missingWorktrees.insert(gone);
        const auto sent = [&](const QString& to, const QString& text) {
            return std::count_if(host_.messages.cbegin(), host_.messages.cend(),
                                 [&](const TeamMessage& message) {
                                     return message.toSession == to && message.body.contains(text);
                                 });
        };
        const auto withdrawn = [&] {
            const auto& history = get(id).history;
            return std::count_if(history.cbegin(), history.cend(), [](const HistoryEntry& entry) {
                return entry.kind == "worktree_missing";
            });
        };
        const auto assigned = sent("dev1", "Work on Cart.");
        reopen();
        QTRY_COMPARE(sent("dev1", "Later news."), 1);
        QTRY_COMPARE(sent("lead", "no longer exists"), 1);
        QVERIFY(teams_->team(team_)->outbox.isEmpty());
        QCOMPARE(sent("dev1", "Work on Cart."), assigned);
        QCOMPARE(withdrawn(), 1);
        QVERIFY(get(id).history.constLast().text.contains(gone));
        QVERIFY(get(id).owner.isEmpty());
        QCOMPARE(get(id).worktree, gone);
        // Nothing is left to retry after another restart.
        const qint64 revision = teams_->team(team_)->revision;
        const int attempts = host_.pointAttempts;
        const qsizetype messages = host_.messages.size();
        reopen();
        QCoreApplication::processEvents();
        QCOMPARE(host_.pointAttempts, attempts);
        QCOMPARE(host_.messages.size(), messages);
        QCOMPARE(teams_->team(team_)->revision, revision);
        QCOMPARE(withdrawn(), 1);
        // Restored, the task is assigned again into its worktree.
        host_.missingWorktrees.clear();
        host_.pointError.clear();
        host_.conversations["dev1"].worktree = absoluteTestPath(QStringLiteral("repo"));
        host_.pointed.clear();
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QCOMPARE(get(id).owner, QStringLiteral("dev1"));
        QCOMPARE(host_.pointed.value("dev1"), gone);
    }

    void repeatedMoveNotesOfEarlierVersionsAreDroppedOnLoad() {
        const QString cart = task("Cart");
        const QString shop = task("Shop");
        Team stored = *teams_->team(team_);
        const HistoryEntry failed{.at = "2026-12-12T14:07:12.256Z",
                                  .actor = "daemon",
                                  .kind = "worktree",
                                  .text = "The owner's conversation was not moved to /wt/gone: "
                                          "The target worktree does not exist."};
        const HistoryEntry criteria{.at = "2026-12-12T14:08:00.000Z",
                                    .actor = "lead",
                                    .kind = "criteria",
                                    .text = "Criteria changed by Lead."};
        Task& first = *stored.task(cart);
        const qsizetype cartBefore = first.history.size();
        for (int index = 0; index < 4; ++index)
            first.history.append(failed);
        first.history.append(criteria);
        first.history.append(failed);
        first.history.append(failed);
        // A whole text is stored by entry index: entries before it keep their places.
        Task& second = *stored.task(shop);
        for (int index = 0; index < 3; ++index)
            second.history.append(failed);
        second.history.append(criteria);
        const qsizetype wholeEntry = second.history.size() - 1;
        second.history.append(failed);
        second.history.append(failed);
        const qsizetype shopStored = second.history.size();
        QVERIFY(
            journal_->saveTeam(team_, stored.revision, toJson(stored), stored.memberSessions()));
        QVERIFY(journal_->saveTeamHistoryText(team_, shop, wholeEntry, "The whole criteria."));

        reopen();
        QCOMPARE(get(cart).history.size(), cartBefore + 3);
        QCOMPARE(get(cart).history.at(cartBefore).text, failed.text);
        QCOMPARE(get(cart).history.at(cartBefore + 1).kind, QStringLiteral("criteria"));
        QCOMPARE(get(cart).history.last().text, failed.text);
        QCOMPARE(get(shop).history.size(), shopStored - 1);
        QCOMPARE(get(shop).history.at(wholeEntry).kind, QStringLiteral("criteria"));
        QCOMPARE(teams_->wholeHistoryText(team_, shop, wholeEntry).value_or(QString{}),
                 QStringLiteral("The whole criteria."));
        // The repair is stored: the next start finds nothing to drop.
        const qint64 revision = teams_->team(team_)->revision;
        QCOMPARE(revision, stored.revision + 1);
        reopen();
        QCOMPARE(teams_->team(team_)->revision, revision);
        QCOMPARE(get(cart).history.size(), cartBefore + 3);
    }

    void removingTheOwnerUnassignsAndKeepsTheBranchAndHistory() {
        const QString id = task("Cart");
        QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        const auto historyBefore = get(id).history.size();
        QVERIFY(teams_->removeMember(team_, "dev1", "user").ok());
        QVERIFY(get(id).owner.isEmpty());
        QCOMPARE(get(id).state, state::todo);
        QCOMPARE(get(id).branch, QStringLiteral("team/%1/T-1").arg(team_));
        QVERIFY(get(id).history.size() > historyBefore);
        // Everything survives a restart.
        reopen();
        QCOMPARE(get(id).history.size(), teams_->team(team_)->task(id)->history.size());
        QCOMPARE(get(id).criteria.size(), 2);
        QCOMPARE(teams_->team(team_)->nextTask, 2);
    }
};

// teams.tasks/1 with a real repository: the worktree, the branch and the assignment message.
class TeamTaskProtocolTest final : public QObject {
    Q_OBJECT

    static Team protocolTeam(agent_test::Fixture& fixture, const QString& repository,
                             int developers = 1) {
        fixture.host->handleCommand(
            agent_test::request(
                "team.create",
                {{"repository", repository},
                 {"name", "Shop"},
                 {"integration_branch", "integration"},
                 {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                      {"developers",
                                       QJsonObject{{"count", developers}, {"provider", "codex"}}},
                                      {"reviewer", QJsonObject{{"provider", "claude"}}}}}}),
            "desktop-test");
        const auto documents = fixture.journal->teamDocuments();
        return documents.size() == 1 ? teamFromJson(documents.first()) : Team{};
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void planningAssignmentsUseSeparateTurnsInTheirOwnWorktrees() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        auto team = protocolTeam(fixture, repository);
        QVERIFY(team.id > 0);
        const auto developer = team.memberWithRole(role::developer)->sessionId;
        auto plan = planning::create(1, "integration");
        plan.state = planning::State::merged;
        plan.commit = QString(40, u'a');
        plan.mergeCommit = QString(40, u'b');
        team.planningRounds.append(plan);
        team.planning = false;
        team.planApproved = true;
        QVERIFY(
            fixture.journal->saveTeam(team.id, team.revision, toJson(team), team.memberSessions()));
        fixture.restart();

        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const auto teamId = QString::number(team.id);
        QStringList paths;
        for (const auto& title : {QStringLiteral("Cart"), QStringLiteral("Search")}) {
            const auto created =
                command("team.task.create", {{"team_id", teamId}, {"title", title}});
            QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
            const auto id = created.value("task").toObject().value("id").toString();
            const auto assigned = command(
                "team.task.assign", {{"team_id", teamId}, {"task_id", id}, {"owner", developer}});
            QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
            const auto path = assigned.value("task").toObject().value("worktree").toString();
            QVERIFY(QFileInfo(path).isDir());
            paths.append(QFileInfo(path).canonicalFilePath());
        }
        const auto delivered = [&] {
            QList<AgentMessageRecord> messages;
            for (const auto& message : fixture.journal->agentMessagesOf(developer, 1, 20))
                if (message.kind == "planning_assignment" && message.state == "delivered")
                    messages.append(message);
            std::sort(messages.begin(), messages.end(), [](const auto& one, const auto& two) {
                return one.deliveredTurn < two.deliveredTurn;
            });
            return messages;
        };
        QTRY_COMPARE_WITH_TIMEOUT(delivered().size(), 2, 18000);
        const auto messages = delivered();
        QVERIFY(messages.at(0).body.contains("Cart"));
        QVERIFY(messages.at(1).body.contains("Search"));
        QVERIFY(messages.at(0).deliveredTurn < messages.at(1).deliveredTurn);
        const auto cwd = [&](const QString& path) {
            return QByteArray("cwd:") +
                   QJsonDocument(QJsonArray{path}).toJson(QJsonDocument::Compact).mid(1).chopped(1);
        };
        QTRY_VERIFY_WITH_TIMEOUT(agent_test::logText(fixture.codexLog).contains(cwd(paths.at(1))),
                                 5000);
        const auto log = agent_test::logText(fixture.codexLog);
        QVERIFY(log.indexOf(cwd(paths.at(0))) >= 0);
        QVERIFY(log.indexOf(cwd(paths.at(0))) < log.indexOf(cwd(paths.at(1))));
    }

    void planningHandoverRecoversOnTheBoundBranch_data() {
        QTest::addColumn<bool>("detached");
        QTest::newRow("different-branch") << false;
        QTest::newRow("detached-HEAD") << true;
    }

    void planningHandoverRecoversOnTheBoundBranch() {
        QFETCH(bool, detached);
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        auto team = protocolTeam(fixture, repository, 2);
        QVERIFY(team.id > 0);
        QStringList developers;
        for (const auto& member : team.members)
            if (member.role == role::developer)
                developers.append(member.sessionId);
        QCOMPARE(developers.size(), 2);
        const auto owner = developers.at(0);
        const auto successor = developers.at(1);
        auto plan = planning::create(1, "integration");
        plan.state = planning::State::merged;
        plan.commit = QString(40, u'a');
        plan.mergeCommit = QString(40, u'b');
        team.planningRounds.append(plan);
        team.planning = false;
        team.planApproved = true;
        QVERIFY(
            fixture.journal->saveTeam(team.id, team.revision, toJson(team), team.memberSessions()));
        fixture.restart();

        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const auto teamId = QString::number(team.id);
        const QString title = "Handover checkout recovery";
        const auto created = command("team.task.create", {{"team_id", teamId}, {"title", title}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const auto id = created.value("task").toObject().value("id").toString();
        const auto assigned =
            command("team.task.assign", {{"team_id", teamId}, {"task_id", id}, {"owner", owner}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        const auto assignment = [&](const QString& recipient) -> AgentMessageRecord {
            for (const auto& message : fixture.journal->agentMessagesOf(recipient, 1, 20))
                if (message.kind == "planning_assignment" && message.body.contains(title))
                    return message;
            return {};
        };
        QTRY_COMPARE_WITH_TIMEOUT(assignment(owner).state, QStringLiteral("delivered"), 10000);
        const auto task = assigned.value("task").toObject();
        const auto path = task.value("worktree").toString();
        const auto branch = task.value("branch").toString();
        QVERIFY(!path.isEmpty() && !branch.isEmpty());
        git(path, detached ? QStringList{"switch", "--detach"}
                           : QStringList{"switch", "-c", "unrelated"});
        const QString reason = "Keep the existing task checkout";
        const auto handed = command(
            "team.task.handover",
            {{"team_id", teamId}, {"task_id", id}, {"owner", successor}, {"reason", reason}});
        QVERIFY2(handed.value("ok").toBool(), qPrintable(agent_test::text(handed)));
        QTRY_COMPARE_WITH_TIMEOUT(assignment(successor).state, QStringLiteral("queued"), 10000);
        const auto pending = assignment(successor);
        QVERIFY(pending.body.contains(reason));
        QVERIFY(pending.body.contains(branch));

        // Crash after the broker journals the handover and claims it, but before opening its turn.
        QString error;
        QVERIFY2(fixture.journal->claimAgentRelease({pending}, 1, &error), qPrintable(error));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(assignment(successor).state, QStringLiteral("queued"), 10000);
        QTest::qWait(500); // Leave the wrong checkout in place across a delivery attempt.
        QCOMPARE(assignment(successor).state, QStringLiteral("queued"));
        QCOMPARE(assignment(successor).id, pending.id);

        git(path, {"switch", branch});
        QTRY_COMPARE_WITH_TIMEOUT(assignment(successor).state, QStringLiteral("delivered"), 15000);
        auto delivered = assignment(successor);
        QCOMPARE(delivered.id, pending.id);
        QVERIFY(fixture.journal->agentReleaseJournaled(delivered).value_or(false));

        // Crash after journaled input but before acknowledging the delivery. Recover the receipt
        // without starting another turn or adding another journal message for this handover.
        const auto turn = delivered.deliveredTurn;
        delivered.state = QStringLiteral("releasing");
        QVERIFY(fixture.journal->updateAgentMessage(delivered));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(assignment(successor).state, QStringLiteral("delivered"), 10000);
        QCOMPARE(assignment(successor).deliveredTurn, turn);
        int messages = 0;
        for (const auto& message : fixture.journal->agentMessagesOf(successor, 1, 20))
            if (message.kind == "planning_assignment" && message.body.contains(title))
                ++messages;
        QCOMPARE(messages, 1);
    }

    void planningSubmissionDoesNotKeepARemovedReviewer() {
#ifdef Q_OS_WIN
        QSKIP("The fake PR host is a shell script.");
#else
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        git(repository, {"remote", "add", "origin", "https://github.com/example/planning.git"});
        auto team = protocolTeam(fixture, repository);
        QVERIFY(team.id > 0);
        const auto reviewer = team.memberWithRole(role::reviewer)->sessionId;
        auto plan = planning::create(1, "integration");
        // The previous daemon saved the merge intent, but its worker is gone.
        plan.state = planning::State::merging;
        plan.commit = QString(40, u'a');
        plan.scopeCommit = plan.commit;
        plan.reviewedCommit = plan.commit;
        plan.author = team.memberWithRole(role::leader)->sessionId;
        plan.reviewer = reviewer;
        plan.reviewRequest = "fixture-review";
        plan.pullRequest = "https://github.com/example/planning/pull/4";
        plan.repositoryId = completion::repositoryId(plan.pullRequest);
        team.planningRounds.append(plan);
        team.planning = true;
        QVERIFY(
            fixture.journal->saveTeam(team.id, team.revision, toJson(team), team.memberSessions()));
        fixture.restart();

        const auto save = [&](const QString& name, const QByteArray& bytes = {}) {
            QFile file(fixture.directory.filePath(name));
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   file.write(bytes) == bytes.size();
        };
        const auto side = [](const QString& ref) {
            return QJsonObject{{"ref", ref},
                               {"repo", QJsonObject{{"full_name", "example/planning"}}}};
        };
        auto head = side(plan.branch(team.id));
        head.insert("sha", plan.commit);
        QVERIFY(save("pr.json", QJsonDocument(QJsonObject{{"html_url", plan.pullRequest},
                                                          {"state", "open"},
                                                          {"merged", false},
                                                          {"base", side("integration")},
                                                          {"head", head}})
                                    .toJson()));
        QVERIFY(save("gh", "#!/bin/sh\n"
                           "root=$(dirname \"$0\")\n"
                           "case \"$5:$6\" in\n"
                           "GET:repos/example/planning/pulls/4) cat \"$root/pr.json\" ;;\n"
                           "PUT:repos/example/planning/pulls/4/merge)\n"
                           "  touch \"$root/submitting\"\n"
                           "  while [ ! -f \"$root/release\" ]; do sleep 0.05; done\n"
                           "  printf '{}\\n' ;;\n"
                           "*) exit 1 ;;\n"
                           "esac\n"));
        QVERIFY(QFile::setPermissions(fixture.directory.filePath("gh"),
                                      QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] {
            save("release");
            qputenv("PATH", path);
        });
        qputenv("PATH", fixture.directory.path().toUtf8() + ':' + path);
        const auto currentPlan = [&] {
            const auto request =
                agent_test::request("team.get", {{"team_id", QString::number(team.id)}});
            return fixture.host->handleCommand(request, "desktop-test")
                .value("team")
                .toObject()
                .value("planning_round")
                .toObject();
        };
        QCOMPARE(currentPlan().value("state"), QJsonValue("merging"));
        QCOMPARE(currentPlan().value("merge_recovery_available"), QJsonValue(true));
        QJsonObject livePlan;
        const auto connection =
            connect(fixture.host.get(), &SessionHost::teamEvent, this,
                    [&livePlan](const QString& type, const QJsonObject& payload) {
                        const auto round =
                            payload.value("team").toObject().value("planning_round").toObject();
                        if (type == "team.changed" && round.value("state") == "merging")
                            livePlan = round;
                    });
        const auto disconnectEvent = qScopeGuard([&] { disconnect(connection); });
        const auto merge =
            agent_test::request("team.planning.merge", {{"team_id", QString::number(team.id)},
                                                        {"round_id", plan.id},
                                                        {"expected_revision", plan.revision},
                                                        {"request_id", "merge"}});
        auto response = std::make_shared<QJsonObject>();
        const auto answer = [response](const QJsonObject& reply) { *response = reply; };
        // An update that already holds the engine lets no merge ask Git or the host.
        QVERIFY2(fixture.host->holdForUpdate(),
                 qPrintable(fixture.host->updateBlockers().join(u' ')));
        fixture.host->handleCommandDeferred(merge, "desktop-test", answer);
        QCOMPARE(response->value("error_code"), QJsonValue("daemon_restarting"));
        QVERIFY(livePlan.isEmpty());
        fixture.host->releaseUpdateHold();
        *response = {};
        fixture.host->handleCommandDeferred(merge, "desktop-test", answer);
        QCOMPARE(livePlan.value("merge_recovery_available"), QJsonValue(false));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(fixture.directory.filePath("submitting")), 6000);
        QCOMPARE(currentPlan().value("merge_recovery_available"), QJsonValue(false));
        const auto remove = [&] {
            return fixture.host->handleCommand(
                agent_test::request("session.delete", {}, reviewer, 1), "desktop-test");
        };
        const auto deleted = remove();
        QVERIFY2(deleted.value("ok").toBool(), qPrintable(agent_test::text(deleted)));
        QVERIFY(save("release"));
        QTRY_VERIFY_WITH_TIMEOUT(!response->isEmpty(), 6000);
        QVERIFY2(response->value("ok").toBool(), qPrintable(agent_test::text(*response)));
        QCOMPARE(currentPlan().value("state"), QJsonValue("merge_failed"));
#endif
    }

    void assignmentCreatesTheTaskWorktreeAndMessagesTheOwner() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        git(repository, {"init", "-q", "-b", "integration"});
        git(repository, {"-c", "user.email=t@example.com", "-c", "user.name=T", "commit", "-q",
                         "--allow-empty", "-m", "start"});
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QJsonObject team = created.value("team").toObject();
        const QString teamId = team.value("id").toString();
        const QString developer =
            team.value("members").toArray().at(1).toObject().value("session_id").toString();
        QJsonObject result = command(
            "team.task.create",
            {{"team_id", teamId}, {"title", "Cart"}, {"criteria", QJsonArray{"Adds an item"}}});
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        QCOMPARE(result.value("task").toObject().value("id").toString(), QStringLiteral("T-1"));
        result = command("team.task.assign",
                         {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}});
        QVERIFY2(result.value("ok").toBool(), qPrintable(agent_test::text(result)));
        const QJsonObject task = result.value("task").toObject();
        // T-93: named from its title.
        QCOMPARE(task.value("branch").toString(), QStringLiteral("feat/cart-t1"));
        const QString worktree = task.value("worktree").toString();
        QVERIFY(QFileInfo(worktree).isDir());
        QVERIFY(worktree.endsWith(QStringLiteral("shop-feat-cart-t1")));
        // The owner now works in the task's worktree and receives the assignment, both after
        // the reply (T-28).
        const auto ownerPath = [&] {
            for (const auto& value : command("session.list", {}).value("sessions").toArray())
                if (value.toObject().value("session_id").toString() == developer)
                    return QFileInfo(value.toObject().value("worktree_path").toString())
                        .canonicalFilePath();
            return QString{};
        };
        QTRY_COMPARE_WITH_TIMEOUT(ownerPath(), QFileInfo(worktree).canonicalFilePath(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->agentMessagesOf(developer, 1, 10).isEmpty(),
                                 5000);
        const auto message = fixture.journal->agentMessagesOf(developer, 1, 10).first();
        QCOMPARE(message.kind, QStringLiteral("planning_assignment"));
        QVERIFY(message.body.contains("Adds an item"));
        // Uncommitted work is refused with the worktree named.
        QVERIFY(command("team.task.move",
                        {{"team_id", teamId}, {"task_id", "T-1"}, {"state", "in_progress"}})
                    .value("error_code") == QStringLiteral("not_owner"));
        QFile file(QDir(worktree).filePath("cart.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("cart");
        file.close();
        QCOMPARE(command("team.task.get", {{"team_id", teamId}, {"task_id", "T-1"}})
                     .value("task")
                     .toObject()
                     .value("history")
                     .toArray()
                     .size(),
                 2);
        QVERIFY(protocol::features(1).contains("teams.tasks/1"));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    int status = 0;
    {
        TeamTaskTest test;
        status |= QTest::qExec(&test, argc, argv);
    }
    {
        TeamTaskProtocolTest test;
        status |= QTest::qExec(&test, argc, argv);
    }
    return status;
}

#include "TeamTaskTest.moc"
