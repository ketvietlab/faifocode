// ADR 0118: the pull request checks compare each task's pull request with the origin of its
// repository. A worker reads it, once for each repository in a check, and the daemon's event loop
// never waits for that git. The real session runtime with fake git, gh and provider programs; no
// network and no provider quota.
#include "AgentTestFixture.h"
#include "TestPaths.h"
#include "runtime/TeamRepositoryOrigins.h"
#include "teams/Team.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtTest>

#include <memory>
#include <optional>

namespace faifocode::daemon {
namespace {
using agent_test::Fixture;
using agent_test::logText;
using agent_test::request;

const QString firstPullRequest = QStringLiteral("https://github.com/octo/widgets/pull/4");
const QString secondPullRequest = QStringLiteral("https://github.com/octo/widgets/pull/5");
const QString otherPullRequest = QStringLiteral("https://github.com/octo/other/pull/6");

bool git(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("git",
                  QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} + arguments);
    return process.waitForFinished(15000) && process.exitCode() == 0;
}

} // namespace

class TeamPullRequestOriginsTest final : public QObject {
    Q_OBJECT

    // The coordinator's view of the host, which only the host itself may take.
    static teams::TeamHostPort& port(Fixture& fixture) {
        return (teams::TeamHostPort&)*fixture.host; // NOLINT(google-readability-casting)
    }

    std::unique_ptr<QTemporaryDir> bin_;
    QByteArray path_;

    bool program(const QString& name, const QByteArray& body) const {
        QFile file(bin_->filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(body) == body.size() &&
               file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    bool write(const QString& name, const QByteArray& body = {}) const {
        QFile file(bin_->filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(body) == body.size();
    }
    QList<QByteArray> lines(const QString& name) const {
        QList<QByteArray> found = logText(bin_->filePath(name)).split('\n');
        found.removeAll(QByteArray{});
        return found;
    }

    // `git` notes every read of an origin and answers none while the file "hold" is there; all
    // else goes to the real one. `gh` knows three open pull requests and listens without events.
    bool installPrograms() const {
        const QByteArray realGit = QStandardPaths::findExecutable("git").toUtf8();
        const QByteArray root = bin_->path().toUtf8();
        const auto pullRequest = [](const QByteArray& branch, const QString& url) {
            return QByteArray("{\"state\":\"OPEN\",\"headRefName\":\"") + branch +
                   "\",\"baseRefName\":\"integration\",\"headRefOid\":\"" + QByteArray(40, 'a') +
                   "\",\"url\":\"" + url.toUtf8() + "\",\"statusCheckRollup\":[]}";
        };
        return !realGit.isEmpty() &&
               program("git", "#!/bin/sh\n"
                              "case \" $* \" in *' remote get-url origin '*)\n"
                              "    echo \"$3\" >> '" +
                                  root +
                                  "/reads'\n"
                                  "    if test -f '" +
                                  root +
                                  "/hold'; then exec sleep 30; fi ;;\n"
                                  "esac\n"
                                  "exec '" +
                                  realGit + "' \"$@\"\n") &&
               program("gh", "#!/bin/sh\n"
                             "cd '" +
                                 root +
                                 "' || exit 1\n"
                                 "case \"$1\" in\n"
                                 "event) echo \"$4\" >> routes; exec sleep 30 ;;\n"
                                 "pr) case \"$5\" in *statusCheckRollup*) echo \"$3\" >> monitored "
                                 ";; esac\n"
                                 "    exec cat \"pr-${3##*/}.json\" ;;\n"
                                 "esac\n"
                                 "exit 1\n") &&
               write("pr-4.json", pullRequest("feat/a", firstPullRequest)) &&
               write("pr-5.json", pullRequest("feat/b", secondPullRequest)) &&
               write("pr-6.json", pullRequest("feat/c", otherPullRequest));
    }

    // A team with three open tasks that have a branch and a pull request, one of them of another
    // repository than the team's, in a journal the next host reads.
    static std::optional<teams::Team> makeTeam(Fixture& fixture) {
        const QString repository = fixture.directory.filePath("shop");
        if (!QDir().mkpath(repository) || !git(repository, {"init", "-q", "-b", "integration"}) ||
            !git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}) ||
            !git(repository, {"remote", "add", "origin", "https://github.com/octo/widgets.git"}))
            return std::nullopt;
        const QJsonObject provider{{"provider", "claude"}};
        fixture.host->handleCommand(
            request("team.create",
                    {{"repository", repository},
                     {"name", "Shop"},
                     {"integration_branch", "integration"},
                     {"plan",
                      QJsonObject{{"leader", provider},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "claude"}}},
                                  {"reviewer", provider}}}}),
            "desktop-test");
        const auto documents = fixture.journal->teamDocuments();
        if (documents.size() != 1)
            return std::nullopt;
        teams::Team team = teams::teamFromJson(documents.first());
        const auto add = [&team](const QString& id, const QString& branch, const QString& url) {
            teams::Task task;
            task.id = id;
            task.title = id;
            task.state = teams::state::inProgress;
            task.owner = team.memberWithRole(teams::role::developer)->sessionId;
            task.branch = branch;
            task.pullRequest = url;
            team.tasks.append(task);
        };
        add("T-1", "feat/a", firstPullRequest);
        add("T-2", "feat/b", secondPullRequest);
        add("T-3", "feat/c", otherPullRequest);
        if (!fixture.journal->saveTeam(team.id, team.revision, teams::toJson(team),
                                       team.memberSessions()))
            return std::nullopt;
        return team;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        FAIFOCODE_SKIP_ON_WINDOWS("The fake git and gh are shell scripts.");
        bin_ = std::make_unique<QTemporaryDir>();
        QVERIFY(bin_->isValid());
        path_ = qgetenv("PATH");
        QVERIFY(installPrograms());
        qputenv("PATH", bin_->path().toUtf8() + ':' + path_);
    }
    void cleanup() {
        if (!path_.isEmpty())
            qputenv("PATH", path_);
        bin_.reset();
    }

    void workersShareOneRead() {
        QSemaphore started;
        QSemaphore release;
        QAtomicInt reads;
        TeamRepositoryOrigins origins([&](const QString& repository) {
            reads.ref();
            started.release();
            release.acquire();
            return std::optional<QString>(repository + "-origin");
        });
        QMutex mutex;
        QStringList answers;
        QThreadPool pool;
        pool.setMaxThreadCount(4);
        for (int i = 0; i < 4; ++i)
            pool.start([&] {
                const QString answer = origins.origin("/shop");
                const QMutexLocker lock(&mutex);
                answers.append(answer);
            });
        QVERIFY(started.tryAcquire(1, 10000));
        release.release(4);
        QVERIFY(pool.waitForDone(10000));
        QCOMPARE(answers, QStringList(4, "/shop-origin"));
        QCOMPARE(reads.loadRelaxed(), 1);
        QCOMPARE(origins.origin("/other"), QString("/other-origin"));
        QCOMPARE(reads.loadRelaxed(), 2);
    }

    void anAnswerIsNotKeptForever() {
        std::optional<QString> answer;
        int reads = 0;
        const auto read = [&](const QString&) {
            ++reads;
            return answer;
        };
        // A git that did not answer is asked again; one that found no origin did answer.
        TeamRepositoryOrigins kept(read, 60 * 60 * 1000);
        QCOMPARE(kept.origin("/shop"), QString());
        answer = QString();
        QCOMPARE(kept.origin("/shop"), QString());
        QCOMPARE(kept.origin("/shop"), QString());
        QCOMPARE(reads, 2);
        // The next check sees an origin that changed.
        TeamRepositoryOrigins expired(read, 0);
        QCOMPARE(expired.origin("/shop"), QString());
        answer = QString("changed");
        QCOMPARE(expired.origin("/shop"), QString("changed"));
    }

    void aCheckReadsEachRepositoryOnce() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto team = makeTeam(fixture);
        QVERIFY(team.has_value());
        QVERIFY(QFile::remove(bin_->filePath("reads")) || lines("reads").isEmpty());
        fixture.restart(); // Checks the team's pull requests once it is loaded.

        // Only the pull requests of the repository's own origin are followed.
        QTRY_VERIFY_WITH_TIMEOUT(lines("routes").size() >= 2, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(lines("monitored").size() >= 2, 20000);
        std::optional<QHash<QString, teams::PullRequestFact>> facts;
        port(fixture).watchPullRequests(*team);
        port(fixture).askPullRequests(
            *team, {firstPullRequest, secondPullRequest, otherPullRequest},
            [&](const QHash<QString, teams::PullRequestFact>& answer) { facts = answer; });
        QTRY_VERIFY_WITH_TIMEOUT(facts.has_value(), 20000);
        QVERIFY(fixture.host->waitForTeamGitForTest(10000));
        QCOMPARE(facts->size(), 3);
        for (const teams::PullRequestFact& fact : std::as_const(*facts))
            QCOMPARE(fact.state, QString("open"));
        const QList<QByteArray> routes = lines("routes");
        QCOMPARE(QSet<QByteArray>(routes.cbegin(), routes.cend()),
                 (QSet<QByteArray>{firstPullRequest.toUtf8(), secondPullRequest.toUtf8()}));
        QVERIFY(!lines("monitored").contains(otherPullRequest.toUtf8()));

        const QList<QByteArray> reads = lines("reads");
        QCOMPARE(reads, QList<QByteArray>{team->repository.toUtf8()});
    }

    void aGitThatDoesNotAnswerNeverHoldsTheEventLoop() {
        Fixture fixture;
        QVERIFY(fixture.open());
        const auto team = makeTeam(fixture);
        QVERIFY(team.has_value());
        QVERIFY(write("hold"));
        fixture.restart();
        QTRY_VERIFY_WITH_TIMEOUT(!lines("reads").isEmpty(), 20000);

        // On the event loop each of the two would wait a second for the git that hangs.
        std::optional<QHash<QString, teams::PullRequestFact>> facts;
        QElapsedTimer clock;
        clock.start();
        port(fixture).watchPullRequests(*team);
        port(fixture).askPullRequests(
            *team, {firstPullRequest},
            [&](const QHash<QString, teams::PullRequestFact>& answer) { facts = answer; });
        const qint64 held = clock.elapsed();
        QVERIFY2(held < 900, qPrintable(QStringLiteral("held for %1 ms").arg(held)));

        // The pull request is still read without the origin, and followed once git answers.
        QTRY_VERIFY_WITH_TIMEOUT(facts.has_value(), 30000);
        QCOMPARE(facts->value(firstPullRequest).state, QString("open"));
        QVERIFY(lines("routes").isEmpty());
        QVERIFY(QFile::remove(bin_->filePath("hold")));
        QTRY_VERIFY_WITH_TIMEOUT(
            (port(fixture).watchPullRequests(*team), !lines("routes").isEmpty()), 20000);
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::TeamPullRequestOriginsTest)
#include "TeamPullRequestOriginsTest.moc"
