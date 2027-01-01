// ADR 2026-12-28: a team refresh closes a round. Done work leaves the board in one transaction,
// developers and reviewers start new contexts, and the leader keeps its own.
#include "AgentTestFixture.h"
#include "HeldAdapter.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "storage/McpMediaStore.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

std::optional<StoredSession> storedSession(const LocalJournal& journal, const QString& id) {
    for (const StoredSession& session : journal.sessions())
        if (session.id == id)
            return session;
    return std::nullopt;
}

QStringList kinds(const QJsonArray& blockers) {
    QStringList found;
    for (const QJsonValue& blocker : blockers)
        found.append(blocker[QStringLiteral("kind")].toString());
    return found;
}

QStringList ids(const QJsonArray& rows) {
    QStringList found;
    for (const QJsonValue& row : rows)
        found.append(row[QStringLiteral("id")].toString());
    return found;
}

// One statement on a journal file through a connection of its own: its first value.
QVariant sql(const QString& path, const QString& statement) {
    QVariant value;
    {
        auto database = QSqlDatabase::addDatabase("QSQLITE", "probe");
        database.setDatabaseName(path);
        if (!database.open())
            qWarning("Unable to open %s", qPrintable(path));
        QSqlQuery query(database);
        if (!query.exec(statement))
            qWarning("%s", qPrintable(query.lastError().text()));
        else if (query.next())
            value = query.value(0);
    }
    QSqlDatabase::removeDatabase("probe");
    return value;
}

const QByteArray onePixelPng("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk"
                             "+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==");

// Fires the host's periodic deletion work now instead of in fifteen seconds.
void runPeriodicWork(const SessionHost& host) {
    for (QTimer* timer : host.findChildren<QTimer*>(Qt::FindDirectChildrenOnly))
        if (timer->interval() == 15000) {
            timer->start(1);
            QTest::qWait(20);
            timer->setInterval(15000);
        }
}

} // namespace

class TeamRefreshTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    std::unique_ptr<QTemporaryDir> disk_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};

    const Team& team() { return *teams_->team(team_); }
    void load() {
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
    }
    QString added(const QString& title, const QStringList& dependsOn = {}) {
        QString id;
        const TeamResult result = teams_->createTask(
            team_, {.title = title, .lane = "Web", .dependsOn = dependsOn}, "lead", &id);
        if (!result.ok())
            qWarning("%s", qPrintable(result.error->message));
        return id;
    }
    bool close(const QString& id) {
        const TeamResult result =
            teams_->moveTask(team_, id, state::done, "user", "Checked by hand", {}, true);
        if (!result.ok())
            qWarning("%s", qPrintable(result.error->message));
        return result.ok();
    }
    QString decision(const QString& question) {
        QString id;
        const TeamResult result = teams_->raiseQuestion(
            team_, {{"question", question}, {"choices", QJsonArray{"Yes", "No"}}}, "lead", &id);
        if (!result.ok())
            qWarning("%s", qPrintable(result.error->message));
        return id;
    }
    TeamCoordinator::Refreshed refresh(const TeamCoordinator::RefreshWrites& writes = {}) {
        return teams_->refresh(team_, team().revision, "user", false, writes);
    }
    QStringList board() {
        QStringList found;
        for (const Task& task : team().tasks)
            found.append(task.id);
        return found;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        disk_ = std::make_unique<QTemporaryDir>();
        host_ = {};
        host_.worktreeRoot = disk_->filePath("wt-");
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    void doneWorkAndClosedDecisionsLeaveTheBoard() {
        const QString done = added("Done");
        const QString open = added("Open");
        const QString kept = added("Has a worktree");
        const QString needed = added("Needed");
        const QString waits = added("Waits", {needed});
        QVERIFY(close(done) && close(needed));
        QVERIFY(teams_->assignTask(team_, kept, "dev1", "lead").ok());
        const QString worktree = team().task(kept)->worktree;
        QVERIFY(QDir().mkpath(worktree));
        QVERIFY(close(kept));
        const QString answered = decision("Ship it?");
        const QString pending = decision("Paint it?");
        QVERIFY(teams_->answerDecision(team_, answered, "Yes", "user").ok());

        const QJsonObject state = teams_->refreshState(team_);
        QCOMPARE(state["round"].toInt(), 0);
        QVERIFY2(state["available"].toBool(),
                 QJsonDocument(state).toJson(QJsonDocument::Compact).constData());
        QCOMPARE(state["archive"]["tasks"].toInt(), 1);
        QCOMPARE(state["archive"]["decisions"].toInt(), 1);
        QCOMPARE(state["stay"]["tasks_total"].toInt(), 4);

        const auto refreshed = refresh();
        QVERIFY2(refreshed.result.ok(), qPrintable(kinds(refreshed.blockers).join(' ')));
        QCOMPARE(refreshed.round, 1);
        QCOMPARE(refreshed.tasks, 1);
        QCOMPARE(refreshed.members, (QStringList{"dev1", "dev2", "rev"}));
        QCOMPARE(board(), (QStringList{open, kept, needed, waits}));
        QCOMPARE(team().decisions.size(), 1);
        QCOMPARE(team().decisions.first().id, pending);
        QCOMPARE(team().members.size(), 4);

        // Numbers are never used again, also after a restart.
        load();
        QCOMPARE(board(), (QStringList{open, kept, needed, waits}));
        QCOMPARE(added("Next"), QStringLiteral("T-6"));
        QCOMPARE(decision("Again?"), QStringLiteral("D-3"));

        const auto archived = teams_->archivedTask(team_, done);
        QVERIFY(archived);
        QCOMPARE(archived->second, 1);
        QCOMPARE(archived->first.title, QStringLiteral("Done"));
        QCOMPARE(teams_->archivedRefusal(team_, {done}).value().code,
                 QStringLiteral("task_archived"));
        QVERIFY(!teams_->archivedRefusal(team_, {open, "T-99"}));

        const auto tasks = teams_->roundJson(team_, 1, "tasks", 0, 0);
        QVERIFY(tasks);
        QCOMPARE(ids((*tasks)["tasks"].toArray()), QStringList{done});
        const auto decisions = teams_->roundJson(team_, 1, "decisions", 0, 0);
        QCOMPARE(ids((*decisions)["decisions"].toArray()), QStringList{answered});
        const auto updates = teams_->roundJson(team_, 1, "updates", 0, 0);
        QVERIFY(!(*updates)["updates"].toArray().isEmpty());
        QVERIFY(!teams_->roundJson(team_, 2, "tasks", 0, 0));
        const QJsonArray rounds = teams_->roundsJson(team_, 0, 0)["rounds"].toArray();
        QCOMPARE(rounds.size(), 1);
        QCOMPARE(rounds.first()["tasks"].toInt(), 1);

        // Once its worktree is gone the next round takes it.
        QVERIFY(QDir::isAbsolutePath(worktree)); // QDir("") is the current folder.
        QVERIFY(QDir(worktree).removeRecursively());
        const auto again = refresh();
        QVERIFY(again.result.ok());
        QCOMPARE(again.round, 2);
        QVERIFY(teams_->archivedTask(team_, kept));
    }

    void aBusyTeamIsRefusedAndNothingChanges() {
        const QString done = added("Done");
        QVERIFY(close(done));
        const QString working = added("Working");
        QVERIFY(teams_->assignTask(team_, working, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, working, state::inProgress, "dev1").ok());
        host_.setIdle("dev2", false);
        const qint64 revision = team().revision;

        const auto refused = refresh();
        QVERIFY(!refused.result.ok());
        QCOMPARE(refused.result.error->code, QStringLiteral("team_busy"));
        const QStringList found = kinds(refused.blockers);
        QVERIFY2(found.contains("task_in_progress") && found.contains("member_running"),
                 qPrintable(found.join(' ')));
        QCOMPARE(team().revision, revision);
        QCOMPARE(board(), (QStringList{done, working}));
        QVERIFY(journal_->teamRounds(team_, 0, 1).isEmpty());
        QVERIFY(!teams_->refreshState(team_)["available"].toBool());
    }

    void anOutdatedRevisionIsRefused() {
        QVERIFY(close(added("Done")));
        const auto refused = teams_->refresh(team_, team().revision - 1, "user", false, {});
        QCOMPARE(refused.result.error.value().code, QStringLiteral("stale_team"));
        QVERIFY(journal_->teamRounds(team_, 0, 1).isEmpty());
    }

    // One transaction: whatever fails inside it, the team is as it was, on disk too.
    void aFailedWriteLeavesTheTeamAsItWas() {
        const QString done = added("Done");
        QVERIFY(close(done));
        const qint64 revision = team().revision;
        const auto refused =
            refresh([](const Team&, qint64, int, const QStringList&, QString* error) {
                *error = QStringLiteral("disk full");
                return false;
            });
        QVERIFY(!refused.result.ok());
        QCOMPARE(board(), QStringList{done});
        QCOMPARE(team().revision, revision);
        load();
        QCOMPARE(board(), QStringList{done});
        QVERIFY(journal_->teamRounds(team_, 0, 1).isEmpty());
        QVERIFY(!teams_->archivedTask(team_, done));
        QVERIFY(journal_->teamRoundNote("lead").isEmpty());
        QVERIFY(refresh().result.ok());
    }

    void aLongRoundIsReadInPages() {
        for (int index = 0; index < 60; ++index)
            QVERIFY(close(added(QStringLiteral("Task %1").arg(index))));
        QVERIFY(refresh().result.ok());
        const auto first = *teams_->roundJson(team_, 1, "tasks", 0, 500);
        QCOMPARE(first["tasks"].toArray().size(), 50);
        QVERIFY(first["has_more"].toBool());
        const auto rest =
            *teams_->roundJson(team_, 1, "tasks", first["next_before"].toInteger(), 500);
        QCOMPARE(rest["tasks"].toArray().size(), 10);
        QVERIFY(!rest["has_more"].toBool());
    }

    // The handover is stored with the round: a refresh whose writes fail asks for none.
    void aRefreshAsksTheLeaderToHandOverOnlyWhenItSucceeds() {
        const auto failed = refresh([](const Team&, qint64, int, const QStringList&, QString* why) {
            *why = "no";
            return false;
        });
        QVERIFY(!failed.result.ok());
        QVERIFY(team().leaderHandover.isEmpty());
        load();
        QVERIFY(team().leaderHandover.isEmpty());
        QVERIFY(refresh().result.ok());
        load();
        QCOMPARE(team().leaderHandover.value("state").toString(), QStringLiteral("requested"));
        QCOMPARE(team().leaderHandover.value("source").toString(), QStringLiteral("team_refresh"));
    }

    // Through the daemon: a developer's next turn runs on a new thread with no transcript, the
    // leader hands over to one, and each hears of the new round once.
    void developersStartAgainAndTheLeaderHandsOver() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        QFile hold(fixture.claudeLog + ".hold-handover");
        QVERIFY(hold.open(QIODevice::WriteOnly));
        hold.close();
        const auto command = [&](const QJsonObject& request) {
            return fixture.host->handleCommand(request, "desktop-test");
        };
        const QJsonObject created = command(agent_test::request(
            "team.create",
            {{"repository", fixture.directory.path()},
             {"name", "Refresh"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}}));
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString teamId = created["team"]["id"].toString();
        const QString leader = created["team"]["members"][0]["session_id"].toString();
        const QString developer = created["team"]["members"][1]["session_id"].toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        const auto wake = [&](const QString& from, const QString& to, const QString& text) {
            const int turns = fixture.count(to, "turn.completed");
            const QJsonObject sent =
                fixture.agents(from, "agents.send", {{"to", fixture.number(to)}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(to, "turn.completed") > turns, 8000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        };
        // What the provider was given from this point on.
        qsizetype read = 0;
        const auto given = [&] { return agent_test::logText(fixture.claudeLog).mid(read); };
        const auto mark = [&] { read = agent_test::logText(fixture.claudeLog).size(); };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader), 8000);
        wake(leader, developer, "First");
        const QString developerThread = storedSession(*fixture.journal, developer)->threadId;
        const QString leaderThread = storedSession(*fixture.journal, leader)->threadId;
        QVERIFY(!developerThread.isEmpty() && !leaderThread.isEmpty());

        const QJsonObject got = command(agent_test::request("team.get", {{"team_id", teamId}}));
        QVERIFY2(got["refresh"]["available"].toBool(), qPrintable(agent_test::text(got)));
        const QJsonObject refreshing = agent_test::request(
            "team.refresh",
            {{"team_id", teamId}, {"expected_revision", got["team"]["revision"].toInteger()}});
        const QJsonObject refreshed = command(refreshing);
        QVERIFY2(refreshed["ok"].toBool(), qPrintable(agent_test::text(refreshed)));
        QCOMPARE(refreshed["round"].toInt(), 1);
        QCOMPARE(refreshed["refreshed_members"].toArray().size(), 2);
        // The same command again answers the same and closes no second round.
        QCOMPARE(command(refreshing), refreshed);
        QCOMPARE(command(agent_test::request("team.rounds.list", {{"team_id", teamId}}))["rounds"]
                     .toArray()
                     .size(),
                 1);
        QVERIFY(storedSession(*fixture.journal, developer)->threadId.isEmpty());
        // The leader writes its handover on the old context, without the round's note.
        QTRY_VERIFY_WITH_TIMEOUT(given().contains("hands this conversation over"), 8000);
        QCOMPARE(storedSession(*fixture.journal, leader)->threadId, leaderThread);
        QVERIFY(!given().contains("The team's board moved to round"));
        QVERIFY(fixture.agents(leader, "agents.team_leader_handover", {{"note", "Carry on"}})
                    .value("ok")
                    .toBool());
        QVERIFY(agent_test::publish(fixture.claudeLog + ".end-handover", "completed"));
        QTRY_VERIFY_WITH_TIMEOUT(storedSession(*fixture.journal, leader)->threadId.isEmpty(), 8000);

        // A daemon that restarts here still starts the developer fresh.
        fixture.restart();
        mark();
        wake(leader, developer, "Second");
        const QString fresh = storedSession(*fixture.journal, developer)->threadId;
        QVERIFY(!fresh.isEmpty() && fresh != developerThread);
        QVERIFY(given().contains("The team started a new round"));
        QVERIFY(!given().contains("[FaifoCode context reset]"));
        QVERIFY(!QFileInfo::exists(
            QDir(fixture.directory.filePath("handoff/" + developer)).filePath("transcript.md")));
        mark();
        wake(leader, developer, "Third");
        QCOMPARE(storedSession(*fixture.journal, developer)->threadId, fresh);
        QVERIFY(!given().contains("The team started a new round"));

        mark();
        wake(developer, leader, "Report");
        QVERIFY(storedSession(*fixture.journal, leader)->threadId != leaderThread);
        QVERIFY(given().contains("Carry on"));
        QVERIFY(given().contains("The team's board moved to round 2"));
        QVERIFY(!QFileInfo::exists(
            QDir(fixture.directory.filePath("handoff/" + leader)).filePath("transcript.md")));
    }

    void aProviderChangeAfterARefreshCarriesNothingOld_data() {
        QTest::addColumn<bool>("turnFirst");
        // T-59: the agent picked in the conversation withdraws the switch still waiting.
        QTest::addColumn<bool>("chosen");
        QTest::addColumn<bool>("exposed");
        QTest::newRow("before the first turn") << false << false << false;
        QTest::newRow("after the first turn") << true << false << false;
        QTest::newRow("chosen in the conversation") << false << true << false;
#if defined(Q_OS_UNIX)
        QTest::newRow("retained repository exposure then switch and switch back")
            << true << false << true;
#endif
    }

    // The default refresh keeps the history; a later handoff must not hand it to a provider.
    void aProviderChangeAfterARefreshCarriesNothingOld() {
        QFETCH(bool, turnFirst);
        QFETCH(bool, chosen);
        QFETCH(bool, exposed);
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto quiet = qScopeGuard([] { qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT"); });
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QJsonObject& request) {
            return fixture.host->handleCommand(request, "desktop-test");
        };
        if (exposed) {
            // Native Codex IDs are distinct across app-server lifetimes.
            QFile uniqueThreads(fixture.codexLog + ".unique-threads");
            QVERIFY(uniqueThreads.open(QIODevice::WriteOnly));
            uniqueThreads.close();
            const QString root = fixture.directory.path();
            const auto git = [&](QStringList arguments) {
                return QProcess::execute(
                    "git", QStringList{"-C", root, "-c", "user.name=Fixture", "-c",
                                       "user.email=fixture@example.invalid", "-c",
                                       "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null"} +
                               arguments);
            };
            QCOMPARE(git({"init", "-b", "integration"}), 0);
            QFile facts(root + "/facts.json");
            QVERIFY(facts.open(QIODevice::WriteOnly));
            QVERIFY(facts.write(R"({"target":"old_round_fixture_target"})") > 0);
            facts.close();
            QCOMPARE(git({"add", "facts.json"}), 0);
            QCOMPARE(git({"commit", "-m", "fixture"}), 0);
        }
        const QJsonObject created = command(agent_test::request(
            "team.create",
            {{"repository", fixture.directory.path()},
             {"name", "Refresh"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan",
              QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                          {"developers",
                           QJsonObject{{"count", 1}, {"provider", exposed ? "codex" : "claude"}}},
                          {"reviewer", QJsonObject{{"provider", "claude"}}}}}}));
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString teamId = created["team"]["id"].toString();
        const QString leader = created["team"]["members"][0]["session_id"].toString();
        const QString developer = created["team"]["members"][1]["session_id"].toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        const auto wake = [&](const QString& text) {
            const int turns = fixture.count(developer, "turn.completed");
            const QJsonObject sent = fixture.agents(
                leader, "agents.send", {{"to", fixture.number(developer)}, {"text", text}});
            QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > turns, 8000);
            QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader), 8000);
        if (exposed) {
            using namespace repository_facts;
            using namespace prefix_memory;
            const LocalOwner owner{"fixture-owner", "fixture-machine", [] { return true; }};
            const auto scope =
                fixture.host->localRepositoryScope().enroll(owner, fixture.directory.path());
            QVERIFY(scope);
            const QJsonObject grant{{"account", "fixture-account"},
                                    {"client", "desktop"},
                                    {"endpoint", "fixture-endpoint"},
                                    {"model", "fixture-model"},
                                    {"provider", "codex"},
                                    {"role", "developer"}};
            auto& approvals = fixture.host->repositoryFactApprovals();
            const auto preview = approvals.control(
                owner, *scope, "preview",
                {{"selection", QJsonArray{QJsonObject{{"path", "facts.json"},
                                                      {"section", "facts"},
                                                      {"fields", QJsonArray{"target"}}}}},
                 {"destinations", QJsonArray{grant}}});
            QVERIFY(preview.value("ok").toBool());
            const auto approved = approvals.control(owner, *scope, "approve",
                                                    {{"preview", preview.value("preview")},
                                                     {"generation", preview.value("generation")}});
            QVERIFY(approved.value("ok").toBool());
            QVERIFY(approvals
                        .control(owner, *scope, "enable",
                                 {{"generation", approved.value("generation")},
                                  {"roles", QJsonArray{"developer"}}})
                        .value("ok")
                        .toBool());
            fixture.host->repositoryPrefixEvidenceSource_ =
                [owner, scope, grant,
                 developer](const RepositoryPrefixTarget& target,
                            const QJsonObject&) -> std::optional<RepositoryPrefixEvidence> {
                if (target.conversation != developer)
                    return {};
                Window window{owner.principal,   owner.machine,   scope->repository,
                              "fixture-account", "codex",         "fixture-model",
                              target.thread,     "before-refresh"};
                BudgetReading budget{
                    {Occupancy{window, 32000, 1000}, {}, 0, {}, {0, 0, 0, 300, 0, 0, 0, 50, 50}},
                    {},
                    1,
                    target.turn};
                return RepositoryPrefixEvidence{owner,
                                                window,
                                                grant,
                                                budget,
                                                [](const QByteArray& item) -> Bound { return item.size(); },
                                                true};
            };
        }
        wake("Before the refresh");
        if (exposed)
            QVERIFY(agent_test::logText(fixture.codexLog).contains("old_round_fixture_target"));

        const QJsonObject got = command(agent_test::request("team.get", {{"team_id", teamId}}));
        const QJsonObject refreshed = command(agent_test::request(
            "team.refresh",
            {{"team_id", teamId}, {"expected_revision", got["team"]["revision"].toInteger()}}));
        QVERIFY2(refreshed["ok"].toBool(), qPrintable(agent_test::text(refreshed)));
        fixture.restart();
        if (exposed) {
            const auto stored = storedSession(*fixture.journal, developer);
            QVERIFY(stored);
            QVERIFY(stored->threadId.isEmpty());
            const auto floor = fixture.journal->contextFloor(developer, stored->generation);
            QVERIFY(floor && floor->cursor > 0);
            QVERIFY(fixture.host->checkRepositoryTransfer(*stored).isEmpty());
            QVERIFY(!fixture.host->repositoryPrefixDelivery_.checkTransfer(developer).isEmpty());
        }
        if (turnFirst)
            wake("After the refresh");
        const QString destination = exposed ? "claude" : "codex";
        const auto destinationLog = exposed ? fixture.claudeLog : fixture.codexLog;
        const auto logStart = agent_test::logText(destinationLog).size();
        const QJsonObject switched = command(agent_test::request(
            "team.provider.set",
            {{"team_id", teamId}, {"provider", destination}, {"members", QJsonArray{developer}}}));
        QVERIFY2(switched["ok"].toBool(), qPrintable(agent_test::text(switched)));
        if (chosen) {
            const auto member = *storedSession(*fixture.journal, developer);
            const int turns = fixture.count(developer, "turn.completed");
            const QJsonObject started = command(agent_test::request(
                "session.start_turn",
                {{"worktree_path", member.worktreePath},
                 {"prompt", "On the other provider"},
                 {"options", QJsonObject{{"provider", "codex"}, {"agent_chosen", true}}}},
                developer, member.generation));
            QVERIFY2(started["ok"].toBool(), qPrintable(agent_test::text(started)));
            QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > turns, 8000);
        } else {
            wake("On the other provider");
        }
        QCOMPARE(storedSession(*fixture.journal, developer)->adapter, destination);
        const QByteArray transcript = agent_test::logText(
            QDir(fixture.directory.filePath("handoff/" + developer)).filePath("transcript.md"));
        QVERIFY2(!transcript.contains("Before the refresh"), transcript.constData());
        QCOMPARE(transcript.contains("After the refresh"), turnFirst);
        // With nothing said since the refresh there is no transcript to point at.
        QCOMPARE(!transcript.isEmpty(), turnFirst);
        const auto handoff = agent_test::logText(destinationLog).mid(logStart);
        QCOMPARE(handoff.contains("[FaifoCode handoff]"), turnFirst);
        QVERIFY(!handoff.contains("old_round_fixture_target"));
        if (exposed) {
            const auto old = agent_test::logText(fixture.codexLog).size();
            const auto switchedBack = command(agent_test::request(
                "team.provider.set",
                {{"team_id", teamId}, {"provider", "codex"}, {"members", QJsonArray{developer}}}));
            QVERIFY2(switchedBack["ok"].toBool(), qPrintable(agent_test::text(switchedBack)));
            wake("Back on Codex");
            QCOMPARE(storedSession(*fixture.journal, developer)->adapter, QStringLiteral("codex"));
            QVERIFY(!agent_test::logText(fixture.codexLog)
                         .mid(old)
                         .contains("old_round_fixture_target"));
        }
    }

    // An unreadable list of media references releases nothing and keeps the cut for later.
    void unreadableMediaReferencesKeepTheCut() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        QString error;
        QVERIFY2(fixture.journal->writeHistoryCut(
                     {.sessionId = "gone", .teamId = 7, .cutAt = "now"}, {}, &error),
                 qPrintable(error));
        // The index on the payload refuses a broken one; without it the read is what fails.
        sql(path, "DROP INDEX replay_events_item_transfer");
        sql(path, "INSERT INTO replay_events (session_id, generation, cursor, event_type, item_id, "
                  "payload, sent_at) VALUES ('gone', 1, 1, 'item.completed', '', '{broken', '')");
        fixture.restart();
        QTest::qWait(500);
        QVERIFY(fixture.journal->hasPendingHistoryCut());
        sql(path, "DELETE FROM replay_events WHERE session_id='gone'");
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->hasPendingHistoryCut(), 8000);
    }

    // A result that is not a list holds no media and must not hold the cut.
    void resultsThatAreNotListsDoNotHoldTheCut() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        QString error;
        QVERIFY2(fixture.journal->writeHistoryCut(
                     {.sessionId = "gone", .teamId = 7, .cutAt = "now"}, {}, &error),
                 qPrintable(error));
        int cursor = 0;
        for (const char* payload :
             {R"({"item":{"result":{"content":"plain text"}}})",
              R"({"item":{"result":{"content":{"type":"text"}}}})",
              R"({"item":{"result":{"content":["plain text"]}}})", R"({"images":"none"})"})
            sql(path, QStringLiteral("INSERT INTO replay_events (session_id, generation, cursor, "
                                     "event_type, item_id, payload, sent_at) VALUES ('gone', 1, "
                                     "%1, 'item.completed', '', '%2', '')")
                          .arg(++cursor)
                          .arg(QLatin1String(payload)));
        QCOMPARE(sql(path, "SELECT COUNT(*) FROM replay_events WHERE session_id='gone'").toInt(),
                 4);
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->hasPendingHistoryCut(), 8000);
    }

    // Passes that run out of time without deleting anything still reach the last table, and
    // the cut behind.
    void passesOutOfTimeStillFinishTheCuts() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        QString error;
        for (const char* id : {"slow", "behind"})
            QVERIFY2(
                fixture.journal->writeHistoryCut(
                    {.sessionId = id, .teamId = 7, .cursor = 1000, .cutAt = "now"}, {}, &error),
                qPrintable(error));
        // One full slice and a row more, in a table in the middle.
        for (int cursor = 1; cursor <= 65; ++cursor)
            sql(path, QStringLiteral("INSERT INTO replay_events (session_id, generation, cursor, "
                                     "event_type, item_id, payload, sent_at) VALUES ('slow', 1, "
                                     "%1, 'item.completed', '', '{}', '')")
                          .arg(cursor));
        HistoryCutPosition position;
        QStringList finished;
        for (int pass = 0; pass < 64 && finished.size() < 2; ++pass) {
            std::optional<HistoryCut> drained;
            QCOMPARE(fixture.journal->purgeHistoryCut(&position, &drained, 0),
                     LocalJournal::HistoryPurge::Progress);
            if (drained) {
                finished.append(drained->sessionId);
                QVERIFY(fixture.journal->finishHistoryCut(*drained));
            }
        }
        QCOMPARE(finished, (QStringList{"slow", "behind"}));
        QCOMPARE(sql(path, "SELECT COUNT(*) FROM replay_events WHERE session_id='slow'").toInt(),
                 0);
    }

    // A cut that takes the row of an unfinished one, for another conversation or for the same
    // one refreshed again, is cut from the first table.
    void aCutInAReusedRowStartsFromTheFirstTable_data() {
        QTest::addColumn<QString>("session");
        QTest::newRow("another conversation") << "second";
        QTest::newRow("the same one, refreshed again") << "first";
    }
    void aCutInAReusedRowStartsFromTheFirstTable() {
        QFETCH(QString, session);
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        const QString row = "SELECT rowid FROM session_history_cut";
        QString error;
        const HistoryCut first{.sessionId = "first", .teamId = 7, .cursor = 10, .cutAt = "now"};
        QVERIFY2(fixture.journal->writeHistoryCut(first, {}, &error), qPrintable(error));
        const qint64 firstRow = sql(path, row).toLongLong();
        HistoryCutPosition position;
        std::optional<HistoryCut> drained;
        for (int pass = 0; pass < 6; ++pass) {
            QCOMPARE(fixture.journal->purgeHistoryCut(&position, &drained, 0),
                     LocalJournal::HistoryPurge::Progress);
            QVERIFY(!drained);
        }
        if (session != first.sessionId)
            QVERIFY(fixture.journal->finishHistoryCut(first));
        QVERIFY2(fixture.journal->writeHistoryCut(
                     {.sessionId = session, .teamId = 7, .cursor = 20, .cutAt = "now"}, {}, &error),
                 qPrintable(error));
        // Another conversation takes the freed row. A replaced cut moves on: SQLite picks its
        // row before the old one goes.
        QCOMPARE(sql(path, row).toLongLong() == firstRow, session != first.sessionId);
        // A row in a table the first cut had already passed.
        sql(path, QStringLiteral("INSERT INTO events (cursor, session_id, generation, "
                                 "event_type, payload, sent_at) VALUES (15, '%1', 1, 'x', "
                                 "'{}', '')")
                      .arg(session));
        const QString left = "SELECT COUNT(*) FROM events WHERE cursor=15";
        QCOMPARE(sql(path, left).toInt(), 1);
        for (int pass = 0; pass < 32 && !drained; ++pass)
            QCOMPARE(fixture.journal->purgeHistoryCut(&position, &drained, 0),
                     LocalJournal::HistoryPurge::Progress);
        QVERIFY(drained);
        QCOMPARE(sql(path, left).toInt(), 0);
    }

    // Cuts that cannot finish, whatever stops them, never hold back the ones behind them.
    void cutsThatCannotFinishDoNotBlockTheRest() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        QString error;
        const auto cut = [&](const QString& id) {
            return fixture.journal->writeHistoryCut({.sessionId = id, .teamId = 7, .cutAt = "now"},
                                                    {}, &error);
        };
        const auto pending = [&] {
            QStringList left = sql(path, "SELECT group_concat(session_id) FROM session_history_cut")
                                   .toString()
                                   .split(u',', Qt::SkipEmptyParts);
            left.sort();
            return left.join(u',');
        };
        QStringList stuck{"media", "finish"}; // Compared sorted.
#ifndef Q_OS_WIN
        // A transcript folder that cannot be read.
        const QString handoff = fixture.directory.filePath("handoff/transcript");
        QVERIFY(QDir().mkpath(handoff));
        QVERIFY(QFile::setPermissions(handoff, {}));
        const auto readable = qScopeGuard([&] {
            QFile::setPermissions(handoff, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                               QFileDevice::ExeOwner);
        });
        stuck.append("transcript");
#endif
        for (const QString& id : std::as_const(stuck))
            QVERIFY2(cut(id), qPrintable(error));
        stuck.sort();
        QVERIFY2(cut("gone"), qPrintable(error));
        sql(path, "DROP INDEX replay_events_item_transfer");
        sql(path, "INSERT INTO replay_events (session_id, generation, cursor, event_type, item_id, "
                  "payload, sent_at) VALUES ('media', 1, 1, 'item.completed', '', '{broken', '')");
        sql(path, "CREATE TRIGGER stuck_finish BEFORE DELETE ON session_history_cut WHEN "
                  "old.session_id='finish' BEGIN SELECT RAISE(ABORT, 'stuck'); END");
        fixture.restart();
        // Sooner than the periodic deletion work would come round.
        QTRY_COMPARE_WITH_TIMEOUT(pending(), stuck.join(u','), 8000);
        QVERIFY2(cut("later"), qPrintable(error));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(pending(), stuck.join(u','), 8000);
    }

    // A deleted conversation whose history cannot drain does not hold the cuts either.
    void aStuckDeletedHistoryDoesNotBlockTheCuts() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const QString path = fixture.directory.filePath("journal.sqlite3");
        QString error;
        QVERIFY2(fixture.journal->writeHistoryCut(
                     {.sessionId = "gone", .teamId = 7, .cutAt = "now"}, {}, &error),
                 qPrintable(error));
        sql(path, "INSERT INTO session_history_purge (session_id, generation) VALUES ('dead', 1)");
        sql(path, "CREATE TRIGGER stuck_purge BEFORE DELETE ON session_history_purge BEGIN "
                  "SELECT RAISE(ABORT, 'stuck'); END");
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->hasPendingHistoryCut(), 8000);
        QCOMPARE(sql(path, "SELECT COUNT(*) FROM session_history_purge").toInt(), 1);
    }

    // A provider that never answers gives its slots back, and deleted conversations waiting on
    // it leave the cut threads their own.
    void aSilentProviderDoesNotHoldTheCleanup() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        QString error;
        for (int index = 0; index < 4; ++index) {
            StoredSession session;
            session.id = QStringLiteral("deleted-%1").arg(index);
            session.worktreePath = directory.path();
            session.adapter = "claude";
            session.state = "ready";
            QVERIFY2(journal.upsertSession(session), qPrintable(journal.errorString()));
            QVERIFY2(journal.deleteSession(
                         session.id, session.generation, session.id, 1, &error,
                         {QJsonObject{{"provider", "claude"}, {"thread_id", session.id}}}),
                     qPrintable(error));
        }
        QList<HistoryCutThread> threads;
        for (int index = 0; index < 5; ++index)
            threads.append({.provider = "claude", .threadId = QString::number(index)});
        QVERIFY2(journal.writeHistoryCut({.sessionId = "gone", .teamId = 7, .cutAt = "now"},
                                         threads, &error),
                 qPrintable(error));
        CodexAdapter codex(directory.filePath("absent-codex"));
        agent_test::HeldAdapter held("claude");
        SessionHost host(&journal, &codex, QList<ProviderAdapter*>{&held});
        host.setProviderCleanupTimeout(200);
        QTRY_COMPARE_WITH_TIMEOUT(held.replies.size(), 8, 8000);
        const auto left = [&] {
            return sql(directory.filePath("journal.sqlite3"),
                       "SELECT COUNT(*) FROM session_history_cut_threads")
                .toInt();
        };
        // Once the slots are back the periodic work reaches the fifth thread, and the answers,
        // late ones too, finish the work.
        QTest::qWait(300);
        for (int round = 0; round < 20 && left() > 0; ++round) {
            runPeriodicWork(host);
            QTest::qWait(50);
            held.answerAll({});
        }
        QCOMPARE(left(), 0);
    }

    // A steer's image is stored before turn.steered names it: a cut in between keeps it.
    void aCutKeepsTheImageOfASteerStillUnanswered() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        LocalJournal journal(directory.filePath("journal.sqlite3"));
        CodexAdapter codex(directory.filePath("absent-codex"));
        agent_test::HeldAdapter held("claude");
        SessionHost host(&journal, &codex, QList<ProviderAdapter*>{&held});
        const QJsonObject started = host.handleCommand(
            agent_test::request("session.start_turn",
                                {{"worktree_path", directory.path()},
                                 {"prompt", "hold"},
                                 {"options", QJsonObject{{"provider", "claude"},
                                                         {"permission", "workspace-write"}}}}),
            "desktop-test");
        const QString id = started.value("session_id").toString();
        QTRY_VERIFY_WITH_TIMEOUT(held.holds("turn/start"), 8000);
        (*held.take("turn/start"))(
            {{"thread", QJsonObject{{"id", "thread"}}}, {"turn", QJsonObject{{"id", "turn"}}}}, {});
        emit held.canonicalEvent(id, "turn.started", {{"turn_id", "turn"}});
        const QString source = directory.filePath("shot.png");
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray::fromBase64(onePixelPng));
        file.close();
        QString error;
        QVERIFY2(journal.writeHistoryCut(
                     {.sessionId = id,
                      .teamId = 7,
                      .cutAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                     {}, &error),
                 qPrintable(error));
        host.handleCommandDeferred(
            agent_test::request(
                "session.steer",
                {{"prompt", "look"},
                 {"input", QJsonArray{QJsonObject{{"type", "localImage"}, {"path", source}}}}},
                id, 1),
            "desktop-test", [](const QJsonObject&) {});
        QVERIFY(held.holds("turn/steer"));
        runPeriodicWork(host);
        QTRY_VERIFY_WITH_TIMEOUT(!journal.hasPendingHistoryCut(), 8000);
        const QDir media(McpMediaStore::directoryForJournal(directory.filePath("journal.sqlite3")));
        QCOMPARE(media.entryList({"*.png"}).size(), 1);
        (*held.take("turn/steer"))({}, {});
        QCOMPARE(media.entryList({"*.png"}).size(), 1);
    }

    // A file that cannot be removed keeps its reference, so a later pass removes it.
    void mediaThatCannotBeRemovedStaysReferenced() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        McpMediaStore store(directory.filePath("media"));
        const QJsonObject image =
            store.storeImage(QByteArray::fromBase64(onePixelPng), "image/png", "session");
        const QString file = store.path(image);
        QVERIFY(!file.isEmpty());
        // A folder with something in it stands where the file was: removing it fails.
        QVERIFY(QFile::remove(file));
        QVERIFY(QDir().mkpath(file + "/held"));
        QVERIFY(!store.retainReferences("session", {}));
        QVERIFY(!store.retainReferences("session", {}));
        QVERIFY(QDir(file).rmdir("held"));
        QVERIFY(QDir().rmdir(file));
        QFile again(file);
        QVERIFY(again.open(QIODevice::WriteOnly));
        again.close();
        QVERIFY(store.retainReferences("session", {}));
        QVERIFY(!QFileInfo::exists(file));
    }

    // A thread no provider can delete now never holds back the ones behind it.
    void threadsThatCannotBeDeletedDoNotBlockTheRest() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        QList<HistoryCutThread> threads;
        for (int index = 0; index < 150; ++index)
            threads.append({.provider = "grok", .threadId = QString::number(index)});
        threads.append({.provider = "codex", .threadId = "behind"});
        QString error;
        QVERIFY2(fixture.journal->writeHistoryCut(
                     {.sessionId = "gone", .teamId = 7, .cutAt = "now"}, threads, &error),
                 qPrintable(error));
        QCOMPARE(fixture.journal->historyCutThreads(0, 64).size(), 64);
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(sql(fixture.directory.filePath("journal.sqlite3"),
                                      "SELECT COUNT(*) FROM session_history_cut_threads")
                                      .toInt(),
                                  150, 8000);
    }

    // delete_history cuts the developer's and reviewer's history at the refresh, keeps the
    // conversations and everything of the leader, and finishes after a restart.
    void deleteHistoryCutsOnlyTheOtherMembers() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        const auto command = [&](const QJsonObject& request) {
            return fixture.host->handleCommand(request, "desktop-test");
        };
        const QJsonObject created = command(agent_test::request(
            "team.create",
            {{"repository", fixture.directory.path()},
             {"name", "Refresh"},
             {"goal", "Ship it"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "claude"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}}));
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString teamId = created["team"]["id"].toString();
        const QString leader = created["team"]["members"][0]["session_id"].toString();
        const QString developer = created["team"]["members"][1]["session_id"].toString();
        const auto ready = [&](const QString& id) {
            const auto session = storedSession(*fixture.journal, id);
            return session && session->state == QStringLiteral("ready");
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(leader, "turn.completed") >= 1, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader), 8000);
        const QJsonObject sent = fixture.agents(
            leader, "agents.send", {{"to", fixture.number(developer)}, {"text", "Secret work"}});
        QVERIFY2(sent.value("ok").toBool(), qPrintable(agent_test::text(sent)));
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") > 0, 8000);
        QTRY_VERIFY_WITH_TIMEOUT(ready(leader) && ready(developer), 8000);
        const StoredSession before = *storedSession(*fixture.journal, developer);
        const QString number = fixture.number(developer);
        const int leaderTurns = fixture.count(leader, "turn.completed");
        const qint64 leaderEarliest = fixture.journal->earliestCursor(
            leader, storedSession(*fixture.journal, leader)->generation);

        const QJsonObject got = command(agent_test::request("team.get", {{"team_id", teamId}}));
        const QJsonObject refreshed = command(agent_test::request(
            "team.refresh", {{"team_id", teamId},
                             {"expected_revision", got["team"]["revision"].toInteger()},
                             {"delete_history", true}}));
        QVERIFY2(refreshed["ok"].toBool(), qPrintable(agent_test::text(refreshed)));

        // Gone for readers at once, before any row is deleted.
        const qint64 floor = fixture.journal->historyFloor(developer, before.generation);
        QCOMPARE(floor, before.lastCursor);
        QCOMPARE(fixture.journal->earliestCursor(developer, before.generation), floor + 1);
        for (const auto& value : fixture.journal->eventsAfter(developer, before.generation, 0, 500))
            QVERIFY(value.toObject()["cursor"].toInteger() > floor);
        const QJsonObject behind = command(agent_test::request(
            "session.events_after", {{"after_cursor", 0}}, developer, before.generation));
        QCOMPARE(behind["error_code"].toString(), "cursor_expired");
        QCOMPARE(fixture.journal->historyFloor(leader,
                                               storedSession(*fixture.journal, leader)->generation),
                 0);
        QVERIFY(command(agent_test::request("team.rounds.list",
                                            {{"team_id", teamId}}))["rounds"][0]["history_deleted"]
                    .toBool());

        // An engine that stops here finishes the work after it starts again.
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.journal->hasPendingHistoryCut(), 8000);
        QCOMPARE(fixture.count(developer, "turn.completed"), 0);
        QCOMPARE(fixture.count(developer, "user.message"), 0);
        QVERIFY(fixture.count(leader, "turn.completed") >= leaderTurns);
        QCOMPARE(fixture.journal->earliestCursor(
                     leader, storedSession(*fixture.journal, leader)->generation),
                 leaderEarliest);
        const StoredSession after = *storedSession(*fixture.journal, developer);
        QCOMPARE(after.generation, before.generation);
        QCOMPARE(after.title, before.title);
        QCOMPARE(fixture.number(developer), number);
        QCOMPARE(after.providerThreads, QStringLiteral("{}"));

        const QJsonObject list = command(agent_test::request("session.list", {}));
        for (const auto& value : list["sessions"].toArray()) {
            const QJsonObject session = value.toObject();
            const QString id = session["session_id"].toString();
            QCOMPARE(session.contains("history_floor"), id != leader);
            if (id == developer)
                QCOMPARE(session["history_floor"]["cursor"].toInteger(), floor);
        }
    }
};

QTEST_GUILESS_MAIN(TeamRefreshTest)
#include "TeamRefreshTest.moc"
