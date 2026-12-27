// SPDX-License-Identifier: MPL-2.0
// How many `gh` processes one check of every team opens, and what is left of them when the engine
// stops. The real session runtime with a scripted gh; no network.
#include "AgentTestFixture.h"
#include "FakeGitHub.h"
#include "TestPaths.h"
#include "teams/Team.h"

#include <QElapsedTimer>
#include <QtTest>

#ifndef Q_OS_WIN
#include <csignal>
#endif

#include <memory>
#include <numeric>

namespace faifocode::daemon {
using agent_test::Fixture;
using fixtures::FakeGitHub;
using fixtures::FakePullRequest;

class TeamPullRequestRoundTest final : public QObject {
    Q_OBJECT

    static teams::TeamHostPort& port(Fixture& fixture) {
        return (teams::TeamHostPort&)*fixture.host; // NOLINT(google-readability-casting)
    }

    std::unique_ptr<FakeGitHub> github_;
    std::unique_ptr<QTemporaryDir> places_;
    QByteArray path_;

    // Three teams on two repositories. Each has two tasks with a pull request, whose checks
    // passed, and two that work on a branch without one. The second team works in both.
    QList<teams::Team> makeTeams() {
        const QStringList slugs{"octo/widgets", "octo/gadgets"};
        QList<teams::Team> teams;
        int number = 0;
        for (int index = 0; index < 3; ++index) {
            teams::Team team;
            team.id = index + 1;
            team.repository = places_->filePath(index < 2 ? "widgets" : "gadgets");
            team.integrationBranch = "integration";
            for (int count = 1; count <= 4; ++count) {
                teams::Task task;
                task.id = QStringLiteral("T-%1").arg(count);
                task.state = teams::state::inProgress;
                task.branch = QStringLiteral("feat/%1-%2").arg(index).arg(count);
                const bool other = index == 1 && count == 2;
                if (other) {
                    task.repository = places_->filePath("gadgets");
                    task.integrationBranch = "integration";
                }
                if (count <= 2) {
                    FakePullRequest pull;
                    pull.number = ++number;
                    pull.repository = slugs.at(index == 2 || other ? 1 : 0);
                    pull.branch = task.branch;
                    pull.head =
                        QString(40, QChar(u'a' + index)).replace(0, 1, QString::number(count));
                    pull.checks = {QJsonObject{{"status", "COMPLETED"}, {"conclusion", "SUCCESS"}}};
                    pull.runs = {fixtures::fakeRun(number, 2, "completed", "success",
                                                   "2026-12-20T10:00:00Z")};
                    github_->set(pull);
                    task.pullRequest = pull.url();
                }
                team.tasks.append(task);
            }
            teams.append(team);
        }
        return teams;
    }

    // What the timer does for every team.
    QHash<QString, teams::PullRequestFact> check(Fixture& fixture,
                                                 const QList<teams::Team>& teams) {
        QHash<QString, teams::PullRequestFact> all;
        int waiting = 0;
        for (const auto& team : teams) {
            QList<teams::Task> unlinked;
            QStringList urls;
            for (const auto& task : team.tasks)
                if (task.pullRequest.isEmpty())
                    unlinked.append(task);
                else
                    urls.append(task.pullRequest);
            waiting += 2;
            port(fixture).askPullRequestLinks(team, unlinked, [&](const auto&) { --waiting; });
            port(fixture).askPullRequests(team, urls, [&](const auto& facts) {
                all.insert(facts);
                --waiting;
            });
        }
        if (!QTest::qWaitFor([&] { return waiting == 0; }, 60000))
            return {};
        return all;
    }

    static int total(const QMap<QString, int>& calls) {
        const auto counts = calls.values();
        return std::accumulate(counts.cbegin(), counts.cend(), 0);
    }
    static void report(const char* round, const QMap<QString, int>& calls) {
        QStringList parts;
        for (auto it = calls.cbegin(); it != calls.cend(); ++it)
            parts.append(it.key() + ' ' + QString::number(it.value()));
        qInfo().noquote() << round << total(calls) << "gh processes:" << parts.join(", ");
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        FAIFOCODE_SKIP_ON_WINDOWS("The fake gh is a shell script.");
        github_ = std::make_unique<FakeGitHub>();
        places_ = std::make_unique<QTemporaryDir>();
        QStringList branches;
        for (int index = 0; index < 3; ++index)
            for (int count = 1; count <= 4; ++count)
                branches.append(QStringLiteral("feat/%1-%2").arg(index).arg(count));
        QVERIFY(fixtures::fakeCheckout(places_->filePath("widgets"), "octo/widgets", branches));
        QVERIFY(fixtures::fakeCheckout(places_->filePath("gadgets"), "octo/gadgets", branches));
        path_ = qgetenv("PATH");
        qputenv("PATH", github_->path().toUtf8() + ':' + path_);
    }
    void cleanup() {
        if (!path_.isEmpty())
            qputenv("PATH", path_);
        places_.reset();
        github_.reset();
    }

    // Each pull request took three processes and each branch one: 24 for a check of these teams.
    void aCheckOfEveryTeamOpensFewProcesses() {
        const auto teams = makeTeams();
        Fixture fixture;
        QVERIFY(fixture.open());
        (void)github_->takeCalls();

        const auto first = check(fixture, teams);
        QCOMPARE(first.size(), 6);
        const auto firstCalls = github_->takeCalls();
        report("first check:", firstCalls);
        const auto second = check(fixture, teams);
        const auto calls = github_->takeCalls();
        report("next check:", calls);
        for (const auto* facts : {&first, &second}) {
            for (const auto& fact : *facts) {
                QCOMPARE(fact.state, QStringLiteral("open"));
                QCOMPARE(fact.checkRollup.value("succeeded").toInt(), 1);
                QCOMPARE(fact.workflowRuns.size(), 1);
                QCOMPARE(fact.workflowRuns.first().toObject().value("attempt").toInt(), 2);
            }
        }
        QCOMPARE(second.size(), 6);
        QCOMPARE(total(firstCalls), 13);
        QCOMPARE(total(calls), 7);
    }

    void anEngineThatStopsLeavesNoProcess_data() {
        QTest::addColumn<QString>("held");
        QTest::newRow("the batch") << "hold-graphql";
        QTest::newRow("one by one") << "hold-view";
        QTest::newRow("the workflow runs") << "hold-runs";
    }
    void anEngineThatStopsLeavesNoProcess() {
#ifndef Q_OS_WIN
        QFETCH(QString, held);
        const auto team = makeTeams().first();
        github_->mark(held);
        if (held == "hold-view")
            github_->mark("graphql-offline");
        QElapsedTimer clock;
        {
            Fixture fixture;
            QVERIFY(fixture.open());
            port(fixture).askPullRequests(team, {team.tasks.first().pullRequest},
                                          [](const auto&) {});
            QTRY_VERIFY_WITH_TIMEOUT(!github_->lines("held").isEmpty(), 20000);
            clock.start();
        }
        QVERIFY2(clock.elapsed() < 5000, qPrintable(QString::number(clock.elapsed())));
        const auto processes = github_->lines("held");
        QCOMPARE(processes.size(), 1);
        QCOMPARE(::kill(processes.first().toInt(), 0), -1);
#endif
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::TeamPullRequestRoundTest)
#include "TeamPullRequestRoundTest.moc"
