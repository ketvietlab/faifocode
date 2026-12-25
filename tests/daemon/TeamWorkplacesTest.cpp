// ADR 0140: where a task's members worked, reported for the leader to clean up after the merge.
// The coordinator runs on a real journal with a fake runtime; no provider is started.
#include "teams/TeamWorkplaces.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamRemoteView.h"
#include "teams/TeamRoutingEvidence.h"

#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

class TeamWorkplacesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString task_;

    const Team& team() { return *teams_->team(team_); }
    const Task& task() { return *team().task(task_); }
    // Const, so that reading a missing key gives an undefined value.
    const QJsonObject place(const int index) { return task().workplaces.at(index).toObject(); }
    // The refusal's code, or empty.
    QString report(const QJsonObject& changes, const QString& actor = "dev1") {
        const TeamResult result = teams_->reportPlaces(team_, task_, changes, actor);
        return result.ok() ? QString() : result.error->code;
    }
    static QJsonObject places(const QJsonArray& list) { return {{"places", list}}; }
    static QJsonObject build(const QString& path, const QString& machine = "builder") {
        return {{"machine", machine}, {"path", path}, {"kind", "build"}};
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2", "dev3"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->load();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Cart", .lane = "Web", .criteria = {"Works"}},
                                 "lead", &task_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, task_, "dev1", "lead").ok());
        QVERIFY(!task().worktree.isEmpty());
        host_.messages.clear();
    }

    void theWorktreeIsRecordedByFaifoCode() {
        QCOMPARE(task().workplaces.size(), 1);
        QCOMPARE(place(0)["id"].toString(), QStringLiteral("W-1"));
        QCOMPARE(place(0)["machine"].toString(), QStringLiteral("local"));
        QCOMPARE(place(0)["path"].toString(), task().worktree);
        QCOMPARE(place(0)["kind"].toString(), QStringLiteral("checkout"));
        QCOMPARE(place(0)["reported_by"].toString(), QStringLiteral("daemon"));
        // A member that names it too changes nothing, and nobody rewrites the daemon's record.
        QCOMPARE(report(places({QJsonObject{{"path", task().worktree}, {"kind", "build"}}})),
                 QString());
        QCOMPARE(task().workplaces.size(), 1);
        QCOMPARE(place(0)["kind"].toString(), QStringLiteral("checkout"));
        QCOMPARE(report({{"withdraw", QJsonArray{"W-1"}}}, "lead"), QStringLiteral("not_owner"));
        QCOMPARE(report({{"cleaned", QJsonArray{QJsonObject{{"id", "W-1"}, {"state", "removed"}}}}},
                        "lead"),
                 QStringLiteral("not_owner"));
    }

    void aReportedPlaceIsKeptAcrossARestart() {
        QCOMPARE(report(places({QJsonObject{{"machine", "builder"},
                                            {"path", "/work/t1//build/"},
                                            {"kind", "build"},
                                            {"shared", true}}})),
                 QString());
        QCOMPARE(place(1)["id"].toString(), QStringLiteral("W-2"));
        QCOMPARE(place(1)["path"].toString(), QStringLiteral("/work/t1/build"));
        QCOMPARE(place(1)["shared"].toBool(), true);
        QCOMPARE(place(1)["reported_by"].toString(), QStringLiteral("dev1"));
        QVERIFY(!place(1)["reported_at"].toString().isEmpty());
        const QJsonArray before = task().workplaces;
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        QCOMPARE(task().workplaces, before);
        // Named again it is updated, and what is not named stays.
        QCOMPARE(report(places({QJsonObject{
                     {"machine", "builder"}, {"path", "/work/t1/build"}, {"kind", "temp"}}})),
                 QString());
        QCOMPARE(task().workplaces.size(), 2);
        QCOMPARE(place(1)["kind"].toString(), QStringLiteral("temp"));
        QCOMPARE(place(1)["shared"].toBool(), true);
    }

    void onlyAnExactPlaceIsAccepted_data() {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("stored"); // Empty: refused.
        const auto row = [](const char* name, const char* machine, const QString& path,
                            const char* kind, const QString& stored) {
            QTest::newRow(name) << machine << path << kind << stored;
        };
        row("unix", "builder", "/work/a b/build", "build", "/work/a b/build");
        row("windows", "win", "D:\\work\\t1\\", "checkout", "D:\\work\\t1");
        row("windows slashes", "win", "D:/work/t1", "checkout", "D:/work/t1");
        row("network share", "win", "\\\\host\\share\\t1", "log", "\\\\host\\share\\t1");
        row("simulator", "local", "0f2b9c1e-1111-2222-3333-0123456789ab", "simulator",
            "0F2B9C1E-1111-2222-3333-0123456789AB");
        row("home", "builder", "~/work", "build", {});
        row("relative", "builder", "work/t1", "build", {});
        row("parent", "builder", "/work/../etc", "build", {});
        row("wildcard", "builder", "/work/t1*", "build", {});
        row("line break", "builder", "/work/t1\n/etc", "build", {});
        row("root", "builder", "/", "build", {});
        row("windows root", "win", "C:\\", "build", {});
        row("share root", "win", "\\\\host\\share", "build", {});
        row("long", "builder", "/" + QString(1100, 'a'), "build", {});
        row("unknown kind", "builder", "/work/t1", "folder", {});
        row("option as machine", "-oProxyCommand=x", "/work/t1", "build", {});
        row("account in machine", "me@host", "/work/t1", "build", {});
        row("simulator by path", "local", "/work/t1", "simulator", {});
        row("udid as folder", "local", "0F2B9C1E-1111-2222-3333-0123456789AB", "build", {});
    }

    void onlyAnExactPlaceIsAccepted() {
        QFETCH(QString, machine);
        QFETCH(QString, path);
        QFETCH(QString, kind);
        QFETCH(QString, stored);
        const QString code =
            report(places({QJsonObject{{"machine", machine}, {"path", path}, {"kind", kind}}}));
        QCOMPARE(code, stored.isEmpty() ? QStringLiteral("invalid_payload") : QString());
        QCOMPARE(task().workplaces.size(), stored.isEmpty() ? 1 : 2);
        if (!stored.isEmpty())
            QCOMPARE(place(1)["path"].toString(), stored);
    }

    // The task's owner, its reviewer and the leader report; the reporter or the leader withdraws.
    void whoMayReport() {
        QCOMPARE(report(places({build("/work/a")}), "dev2"), QStringLiteral("not_owner"));
        QCOMPARE(report(places({build("/work/a")}), "rev"), QStringLiteral("not_owner"));
        QCOMPARE(report(places({build("/work/a")}), "user"), QStringLiteral("not_owner"));
        QCOMPARE(report(places({build("/work/a")})), QString());
        QCOMPARE(report(places({build("/work/b")}), "lead"), QString());
        QCOMPARE(report({{"withdraw", QJsonArray{"W-3"}}}), QStringLiteral("not_owner"));
        QCOMPARE(report({{"withdraw", QJsonArray{"W-2"}}}, "lead"), QString());
        QCOMPARE(task().workplaces.size(), 2);
        QCOMPARE(task().history.last().kind, QStringLiteral("workplaces"));
        // A number is never given again.
        QCOMPARE(report(places({build("/work/c")})), QString());
        QCOMPARE(place(2)["id"].toString(), QStringLiteral("W-4"));

        QVERIFY(teams_->moveTask(team_, task_, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, task_, state::inReview, "dev1", {}, QString(40, 'a')).ok());
        QTRY_COMPARE(task().reviewer, QStringLiteral("rev"));
        QCOMPARE(report(places({build("/work/review")}), "rev"), QString());
    }

    void aReportIsAllOrNothing() {
        QCOMPARE(report(places({build("/work/a"), build("relative")})),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(task().workplaces.size(), 1);
        QJsonArray many;
        for (int index = 0; index <= workplaces::maximumPerReporter; ++index)
            many.append(build(QStringLiteral("/work/%1").arg(index)));
        QCOMPARE(report(places(many)), QStringLiteral("too_many_places"));
        QCOMPARE(task().workplaces.size(), 1);
        many.removeLast();
        QCOMPARE(report(places(many)), QString());
        // Another member has a limit of its own.
        QCOMPARE(report(places({build("/work/more")}), "lead"), QString());
    }

    void onlyTheLeaderMarksWhatIsCleaned() {
        QTemporaryDir folder;
        QCOMPARE(report(places({build("/work/a"), build(folder.path(), "local")})), QString());
        const auto cleaned = [](const QString& id, const QString& state, const QString& reason) {
            return QJsonObject{{"cleaned", QJsonArray{QJsonObject{
                                               {"id", id}, {"state", state}, {"reason", reason}}}}};
        };
        QCOMPARE(report(cleaned("W-2", "removed", {})), QStringLiteral("role_forbidden"));
        QCOMPARE(report(cleaned("W-2", "kept", {}), "lead"), QStringLiteral("invalid_payload"));
        QCOMPARE(report(cleaned("W-9", "removed", {}), "lead"), QStringLiteral("place_not_found"));
        QCOMPARE(report(cleaned("W-2", "unreachable", "No answer."), "lead"), QString());
        QCOMPARE(place(1)["cleanup"]["state"].toString(), QStringLiteral("unreachable"));
        QCOMPARE(place(1)["cleanup"]["by"].toString(), QStringLiteral("lead"));
        QCOMPARE(report(cleaned("W-2", "removed", {}), "lead"), QString());
        // What is still on this computer is not recorded as removed.
        QCOMPARE(report(cleaned("W-3", "removed", {}), "lead"),
                 QStringLiteral("place_still_there"));
        // A late report keeps the mark; reopening it is said and written down.
        QCOMPARE(report(places({build("/work/a")})), QString());
        QCOMPARE(place(1)["cleanup"]["state"].toString(), QStringLiteral("removed"));
        QJsonObject again = build("/work/a");
        again.insert("reopen", true);
        QCOMPARE(report(places({again})), QString());
        QVERIFY(!place(1).contains("cleanup"));
        QCOMPARE(task().history.last().kind, QStringLiteral("workplaces"));
    }

    void aMemberConfirmsForItself() {
        QCOMPARE(workplaces::unconfirmed(task()), QStringList{"dev1"});
        QCOMPARE(report({{"confirm", true}}, "lead"), QString());
        QCOMPARE(workplaces::unconfirmed(task()), QStringList{"dev1"});
        QCOMPARE(report({{"confirm", true}}), QString());
        QVERIFY(workplaces::unconfirmed(task()).isEmpty());
        // A task from before places were recorded asks nobody.
        Task old;
        old.owner = "dev1";
        QVERIFY(workplaces::unconfirmed(old).isEmpty());
    }

    // It wakes nobody, changes no proof of the work and reaches no phone.
    void theListStaysWithTheTeam() {
        const QString head(40, 'a');
        const QString proof = RoutingEvidence::semanticRevision(team(), task(), head);
        host_.messages.clear();
        QCOMPARE(report(places({build("/secret-folder/a", "secret-machine")})), QString());
        QCOMPARE(report({{"withdraw", QJsonArray{"W-2"}}}), QString());
        QCOMPARE(report(places({build("/secret-folder/b", "secret-machine")})), QString());
        QCOMPARE(RoutingEvidence::semanticRevision(team(), task(), head), proof);
        teams_->memberTurnEnded("lead");
        QTest::qWait(30);
        QVERIFY(host_.of("digest").isEmpty());
        const QByteArray phone = QJsonDocument(remote::taskDetail(taskPageJson(task(), 50, -1),
                                                                  teams_->teamJson(team()), {}))
                                     .toJson();
        QVERIFY(!phone.isEmpty());
        QVERIFY(!phone.contains("secret-folder"));
        QVERIFY(!phone.contains("secret-machine"));
    }
};

QTEST_GUILESS_MAIN(TeamWorkplacesTest)
#include "TeamWorkplacesTest.moc"
