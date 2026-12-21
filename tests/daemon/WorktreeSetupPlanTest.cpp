#include "WorktreeSetupFixture.h"
#include "setup/SetupDriver.h"
#include "setup/SetupPlan.h"
#include "setup/SetupYaml.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QtTest>

#include <csignal>

using namespace faifocode::daemon::setup;
using namespace worktree_setup_test;

namespace {
SetupRequest local(const Fixture& f, const bool build = false, const bool test = false) {
    SetupRequest request;
    request.worktree = f.worktree;
    request.build = build;
    request.test = test;
    return request;
}

struct Ran {
    int code{-1};
    QByteArray output;
    SetupProgress progress;
};
Ran run(const SetupPlan& plan, const bool fresh = false, const QString& directory = {}) {
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setWorkingDirectory(directory.isEmpty() ? plan.worktree.root : directory);
    process.start("/bin/sh", {"-c", driverScript(plan, {"tag", fresh})});
    Ran ran;
    if (!process.waitForFinished(20000))
        return ran;
    ran.code = process.exitCode();
    ran.output = process.readAll();
    ProgressReader reader("tag");
    reader.feed(ran.output);
    ran.progress = reader.progress();
    return ran;
}
} // namespace

class WorktreeSetupPlanTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        qputenv("GIT_CONFIG_GLOBAL", "/dev/null");
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
    }

    void yamlRefusesWhatItDoesNotRead_data() {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<int>("line");
        QTest::newRow("flow") << QByteArray("version: 1\nsetup: {}\n") << 2;
        QTest::newRow("anchor") << QByteArray("a: &x 1\n") << 1;
        QTest::newRow("alias") << QByteArray("a: *x\n") << 1;
        QTest::newRow("tag") << QByteArray("a: !!str 1\n") << 1;
        QTest::newRow("folded") << QByteArray("a: >\n  b\n") << 1;
        QTest::newRow("tab") << QByteArray("a:\n\tb: 1\n") << 2;
        QTest::newRow("twice") << QByteArray("a: 1\na: 2\n") << 2;
        QTest::newRow("open quote") << QByteArray("a: \"b\n") << 1;
    }
    void yamlRefusesWhatItDoesNotRead() {
        QFETCH(QByteArray, text);
        QFETCH(int, line);
        const auto read = parseYaml(text);
        QVERIFY(!read.ok());
        QCOMPARE(read.line, line);
    }

    void configurationIsReadInOrder() {
        const auto read = readSetupConfig(configuration);
        QVERIFY2(read.ok(), qPrintable(read.error));
        QCOMPARE(read.config.timeoutMinutes, 5);
        QCOMPARE(read.config.setup.size(), 2);
        QCOMPARE(read.config.setup.at(0).name, QStringLiteral("Prepare"));
        QCOMPARE(read.config.setup.at(1).run.count('\n'), 1);
        QCOMPARE(read.config.build.size(), 1);
        QCOMPARE(read.config.test.size(), 1);
        QCOMPARE(read.config.files, QStringList{"lock.txt"});
        QCOMPARE(read.config.outputs, QStringList{"made"});
    }
    void configurationRefusesBadValues_data() {
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("no version") << QByteArray("setup:\n  steps:\n    - run: a\n");
        QTest::newRow("newer version")
            << QByteArray("version: 2\nsetup:\n  steps:\n    - run: a\n");
        QTest::newRow("unknown key")
            << QByteArray("version: 1\nautorun: true\nsetup:\n  steps:\n    - run: a\n");
        QTest::newRow("no command") << QByteArray("version: 1\nsetup:\n  steps:\n    - name: a\n");
        QTest::newRow("escaping directory")
            << QByteArray("version: 1\nsetup:\n  steps:\n    - run: a\n      directory: ../b\n");
        QTest::newRow("absolute file")
            << QByteArray("version: 1\nsetup:\n  files:\n    - /etc/passwd\n"
                          "  steps:\n    - run: a\n");
        QTest::newRow("too large") << QByteArray(64 * 1024 + 1, '#');
    }
    void configurationRefusesBadValues() {
        QFETCH(QByteArray, text);
        const auto read = readSetupConfig(text);
        QVERIFY(!read.ok());
        QVERIFY(!read.error.isEmpty());
    }

    void theConfigurationComesFromTheBaseRef() {
        Fixture f;
        // What the worktree itself says does not count until it is on the base branch.
        QVERIFY(write(f.worktree + "/.faifocode/worktree.yaml", "version: 1\n"));
        auto plan = buildPlan(local(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        QCOMPARE(plan.base->ref, QStringLiteral("refs/heads/main"));
        QCOMPARE(plan.steps.size(), 2);
        // The base recorded when the worktree was made comes first.
        QVERIFY(git(f.repository, {"branch", "release"}));
        QVERIFY(git(f.repository, {"config", "branch.feature.faifocode-base", "release"}));
        plan = buildPlan(local(f));
        QCOMPARE(plan.base->ref, QStringLiteral("refs/heads/release"));
        QCOMPARE(plan.base->reason, QStringLiteral("recorded"));
    }
    void missingAndInvalidConfigurationsAreSaid() {
        const Fixture none{QByteArray()};
        const auto missing = buildPlan(local(none));
        QCOMPARE(missing.errorCode, QStringLiteral("config_missing"));
        QCOMPARE(planJson(missing).value("config").toObject().value("state").toString(),
                 QStringLiteral("missing"));
        const Fixture bad{"version: 1\nsetup: {}\n"};
        const auto invalid = buildPlan(local(bad));
        QCOMPARE(invalid.errorCode, QStringLiteral("config_invalid"));
        QCOMPARE(invalid.errorLine, 2);
        QCOMPARE(planJson(invalid).value("config").toObject().value("state").toString(),
                 QStringLiteral("invalid"));
        SetupRequest other;
        other.worktree = none.root;
        QCOMPARE(buildPlan(other).errorCode, QStringLiteral("not_a_worktree"));
    }
    void aRefOutsideTheBranchesIsRefused() {
        const Fixture f;
        auto request = local(f);
        for (const auto* ref : {"HEAD", "main", "refs/tags/x", "--help", "refs/heads/none"}) {
            request.baseRef = ref;
            QCOMPARE(buildPlan(request).errorCode, QStringLiteral("base_unavailable"));
        }
    }

    void theDigestCoversEveryApprovedFact() {
        Fixture f;
        const auto before = buildPlan(local(f));
        QVERIFY2(before.ok(), qPrintable(before.error));
        QCOMPARE(buildPlan(local(f)).digest, before.digest);
        QStringList paths;
        for (const auto& file : before.files)
            paths.append(file.path);
        QVERIFY(paths.contains("scripts/prepare.sh"));
        QVERIFY(paths.contains("lock.txt"));

        QStringList digests{before.digest};
        const auto changed = [&](const SetupRequest& request) {
            const auto plan = buildPlan(request);
            const bool is = plan.ok() && !digests.contains(plan.digest);
            digests.append(plan.digest);
            return is;
        };
        QVERIFY(changed(local(f, true)));
        auto runner = local(f);
        runner.labels = QStringList{"os:linux"};
        QVERIFY(changed(runner));
        runner.labels = QStringList{"os:macos"};
        QVERIFY(changed(runner));
        QVERIFY(write(f.worktree + "/scripts/prepare.sh", "echo other\n"));
        QVERIFY(changed(local(f)));
        QVERIFY(write(f.worktree + "/lock.txt", "two\n"));
        QVERIFY(changed(local(f)));
        QVERIFY(f.configure(QByteArray(configuration).replace("echo test", "echo tested")));
        QVERIFY(changed(local(f)));
        // The same path made again is another worktree.
        QVERIFY(git(f.repository, {"worktree", "remove", "--force", f.worktree}));
        QVERIFY(git(f.repository, {"branch", "-D", "feature"}));
        QVERIFY(git(f.repository, {"worktree", "add", "-q", "-b", "feature", f.worktree, "main"}));
        QVERIFY(changed(local(f)));
    }

    void nothingLeadsOutOfTheWorktree() {
        const auto config = [](const QByteArray& step) {
            return QByteArray("version: 1\nsetup:\n  steps:\n    - " + step);
        };
        const auto codeOf = [](const Fixture& f) { return buildPlan(local(f)).errorCode; };
        {
            const Fixture f(config("run: sh ../outside.sh\n"));
            QVERIFY(write(f.root + "/outside.sh", "true\n"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
        {
            const Fixture f(config("run: sh linked.sh\n"));
            QVERIFY(write(f.root + "/outside.sh", "true\n"));
            QVERIFY(QFile::link(f.root + "/outside.sh", f.worktree + "/linked.sh"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
        {
            const Fixture f(config("run: true\n      directory: linked\n"));
            QCOMPARE(codeOf(f), QStringLiteral("directory_missing"));
            QVERIFY(QFile::link(f.root, f.worktree + "/linked"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
        {
            Fixture f;
            QVERIFY(QFile::remove(f.worktree + "/lock.txt"));
            QVERIFY(QFile::link("/etc/hosts", f.worktree + "/lock.txt"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
    }
    void aRunnersProgressPathMustBeFree() {
        Fixture f;
        auto request = local(f);
        request.labels = QStringList{"os:linux"};
        QVERIFY(buildPlan(request).ok());
        QVERIFY(write(f.worktree + "/.faifocode/.setup-state", "v1\n"));
        QCOMPARE(buildPlan(request).errorCode, QStringLiteral("state_path_taken"));
    }

    void theDriverRunsInOrderAndRemembersSetup() {
        Fixture f;
        auto plan = buildPlan(local(f, true, true));
        QCOMPARE(localState(plan).completed, 0);
        auto ran = run(plan);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.outcome, QStringLiteral("done"));
        QCOMPARE(ran.progress.step, 4);
        QCOMPARE(ran.progress.total, 4);
        QCOMPARE(ran.progress.name, QStringLiteral("Check"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install", "build", "test"}));
        plan = buildPlan(local(f, true));
        QVERIFY(localState(plan).complete());
        // Setup counts, build runs again.
        ran = run(plan);
        QCOMPARE(ran.progress.reused, 2);
        QCOMPARE(f.runs().mid(4), QStringList{"build"});
        // An output that is gone means setting up again.
        QVERIFY(QDir(f.worktree + "/made").removeRecursively());
        QCOMPARE(localState(plan).completed, 0);
        ran = run(buildPlan(local(f)));
        QCOMPARE(ran.progress.reused, 0);
        QCOMPARE(f.runs().mid(5), (QStringList{"prepare", "install"}));
        // So does asking for it, and a changed input.
        ran = run(buildPlan(local(f)), true);
        QCOMPARE(ran.progress.reused, 0);
        QVERIFY(write(f.worktree + "/lock.txt", "two\n"));
        QCOMPARE(localState(buildPlan(local(f))).completed, 0);
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 0);
        // The progress is not a change in the worktree.
        QByteArray status;
        QVERIFY(git(f.worktree, {"status", "--porcelain"}, &status));
        QCOMPARE(status, QByteArray(" M lock.txt\n"));
    }

    void aFailedStepStopsTheRestAndIsWhereRetryStarts() {
        Fixture f(QByteArray(configuration).replace("mkdir -p made", "[ -e go ] && mkdir made"));
        auto ran = run(buildPlan(local(f, true)));
        QCOMPARE(ran.code, 1);
        QCOMPARE(ran.progress.outcome, QStringLiteral("failed"));
        QCOMPARE(ran.progress.step, 2);
        QCOMPARE(ran.progress.name, QStringLiteral("Install"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install"})); // no build
        QCOMPARE(localState(buildPlan(local(f))).completed, 1);
        QVERIFY(write(f.worktree + "/go", ""));
        ran = run(buildPlan(local(f, true)));
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 1);
        QCOMPARE(f.runs().mid(2), (QStringList{"install", "build"}));
    }

    void anOutputTheSetupDidNotMakeFailsIt() {
        const Fixture f(QByteArray(configuration).replace("mkdir -p made", "true"));
        const auto ran = run(buildPlan(local(f, true)));
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("output"));
        QCOMPARE(ran.progress.detail, QStringLiteral("made"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install"}));
    }

    void theDriverRunsNothingWhenAFileChanged() {
        const Fixture f;
        const auto plan = buildPlan(local(f));
        QVERIFY(write(f.worktree + "/scripts/prepare.sh", "echo swapped >> runs.txt\n"));
        const auto ran = run(plan);
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("changed"));
        QCOMPARE(ran.progress.detail, QStringLiteral("scripts/prepare.sh"));
        QVERIFY(f.runs().isEmpty());
    }
    void aStepCannotSwapALaterScript() {
        const Fixture f("version: 1\nsetup:\n  steps:\n"
                        "    - run: echo true > scripts/prepare.sh\n"
                        "    - run: sh scripts/prepare.sh\n");
        const auto ran = run(buildPlan(local(f)));
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("changed"));
        QCOMPARE(ran.progress.step, 1);
    }

    void aRunnersWorkspaceKeepsItsOwnProgress() {
        Fixture f;
        auto request = local(f, true);
        request.labels = QStringList{"os:linux"};
        const auto plan = buildPlan(request);
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        // The snapshot a Runner gets: the files without a git directory.
        const auto copy = [&](const QString& name) {
            const QString target = f.root + '/' + name;
            QProcess::execute("/bin/cp", {"-R", f.worktree, target});
            QFile::remove(target + "/.git");
            return target;
        };
        const auto first = copy("runner-one");
        QCOMPARE(run(plan, false, first).code, 0);
        QCOMPARE(run(plan, false, first).progress.reused, 2);
        // Another Runner starts over; so does this one when its files are gone.
        QCOMPARE(run(plan, false, copy("runner-two")).progress.reused, 0);
        QVERIFY(QDir(first + "/made").removeRecursively());
        QCOMPARE(run(plan, false, first).progress.reused, 0);
        QCOMPARE(localState(buildPlan(local(f))).completed, 0);
    }

    void aStopIsSaidAndKeepsFinishedSteps() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: true\n    - run: sleep 5\n");
        const auto plan = buildPlan(local(f));
        QProcess process;
        process.setWorkingDirectory(f.worktree);
        process.start("/bin/sh", {"-c", driverScript(plan, {"tag", false})});
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += process.readAll(), output.contains("step 2/2")), 5000);
        ::kill(static_cast<pid_t>(process.processId()), SIGTERM);
        QVERIFY(process.waitForFinished(10000));
        output += process.readAll();
        ProgressReader reader("tag");
        reader.feed(output);
        QCOMPARE(reader.progress().outcome, QStringLiteral("cancelled"));
        QCOMPARE(process.exitCode(), 143);
        QCOMPARE(localState(plan).completed, 1);
    }

    void progressReadsAcrossPagesAndOnlyItsOwnLines() {
        ProgressReader reader("tag");
        reader.feed("[faifocode setup other] step 9/9 setup x\n[faifocode set");
        reader.feed("up tag] step 1/3 setup One two\n");
        reader.feed(QByteArray(100000, 'x'));
        reader.feed("\n[faifocode setup tag] reused 1/2\n");
        QCOMPARE(reader.progress().step, 1);
        QCOMPARE(reader.progress().total, 3);
        QCOMPARE(reader.progress().name, QStringLiteral("One two"));
        QCOMPARE(reader.progress().reused, 1);
        QVERIFY(reader.progress().outcome.isEmpty());
    }

    void wordsOfACommand() {
        QCOMPARE(commandWords("FOO=a.sh ./x.sh --in=b/c.txt 'd e' | sh \"f.sh\" https://x.y/z"),
                 (QStringList{"FOO", "a.sh", "./x.sh", "b/c.txt", "d", "e", "sh", "f.sh"}));
    }
};

QTEST_GUILESS_MAIN(WorktreeSetupPlanTest)
#include "WorktreeSetupPlanTest.moc"
