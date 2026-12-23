#include "TestPaths.h"
#include "WorktreeSetupFixture.h"
#include "cloud/WorktreeBranches.h"
#include "runtime/TeamGit.h"
#include "setup/SetupDriver.h"
#include "setup/SetupPlan.h"
#include "setup/SetupYaml.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QtTest>

#include <algorithm>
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

SetupRequest remote(const Fixture& f, const bool build = false) {
    auto request = local(f, build);
    request.labels = QStringList{"os:linux"};
    return request;
}
// What this machine can run is a plan that may run. Windows reads all of it and then says that it
// cannot run it here.
bool usable(const SetupPlan& plan) {
#ifdef Q_OS_WIN
    if (!plan.remote())
        return plan.errorCode == u"unsupported_platform";
#endif
    return plan.ok();
}
// The snapshot a Runner gets: the files without a git directory.
QString copyOf(const Fixture& f, const QString& name) {
    const QString target = f.root + "/runner-" + name;
    QProcess::execute("/bin/cp", {"-R", f.worktree, target});
    QFile::remove(target + "/.git");
    return target;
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
    if (!process.waitForFinished(60000))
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
        QCOMPARE(read.config.outputs, (QStringList{"made", "runs.txt"}));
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
        QVERIFY2(usable(plan), qPrintable(plan.error));
        QCOMPARE(plan.base->ref, QStringLiteral("refs/heads/main"));
        QCOMPARE(plan.steps.size(), 2);
        // The base recorded when the worktree was made comes first.
        QVERIFY(git(f.repository, {"branch", "release"}));
        QVERIFY(git(f.repository, {"config", "branch.feature.faifocode-base", "release"}));
        plan = buildPlan(local(f));
        QCOMPARE(plan.base->ref, QStringLiteral("refs/heads/release"));
        QCOMPARE(plan.base->reason, QStringLiteral("recorded"));
    }
    // The daemon makes worktrees too: for a team's tasks, and for a branch a phone chose.
    void aWorktreeTheDaemonMakesKeepsWhereItStarted_data() {
        QTest::addColumn<QString>("maker");
        QTest::addColumn<QString>("base");
        QTest::newRow("team, fetched") << "team" << "refs/remotes/origin/work";
        QTest::newRow("team, local only") << "team" << "refs/heads/local";
        QTest::newRow("team, no branch") << "team" << "refs/heads/current";
        QTest::newRow("team, a task's own repository") << "task" << "refs/remotes/origin/work";
        QTest::newRow("phone, remote") << "phone" << "refs/remotes/origin/work";
        QTest::newRow("phone, local") << "phone" << "refs/heads/local";
    }
    void aWorktreeTheDaemonMakesKeepsWhereItStarted() {
        QFETCH(QString, maker);
        QFETCH(QString, base);
        namespace teams = faifocode::daemon::teams;
        const Fixture f;
        // Every branch names itself in its configuration; main is what origin calls its default.
        for (const auto* branch : {"work", "local", "current"}) {
            QVERIFY(git(f.repository, {"switch", "-q", "-c", branch, "main"}));
            QVERIFY(f.configure("version: 1\nsetup:\n  steps:\n    - run: echo " +
                                QByteArray(branch) + "\n"));
        }
        QVERIFY(git(f.repository, {"remote", "add", "origin", f.root + "/none"}));
        QVERIFY(git(f.repository, {"update-ref", "refs/remotes/origin/main", "main"}));
        QVERIFY(git(f.repository, {"update-ref", "refs/remotes/origin/work", "work"}));
        QVERIFY(git(f.repository,
                    {"symbolic-ref", "refs/remotes/origin/HEAD", "refs/remotes/origin/main"}));
        const QString name = base.section('/', -1);
        SetupRequest request;
        if (maker == "phone") {
            const auto added = faifocode::daemon::addWorktree(
                f.repository, "feat/phone", name == "work" ? "origin/work" : name);
            QVERIFY2(added.errorCode.isEmpty(), qPrintable(added.message));
            request.worktree = added.path;
        } else {
            teams::Team team;
            team.id = 1;
            teams::Task task;
            task.id = "T-1";
            const QString branch = name == "current" ? QString() : name;
            team.repository = maker == "task" ? f.root : f.repository;
            team.integrationBranch = maker == "task" ? "elsewhere" : branch;
            if (maker == "task") {
                task.repository = f.repository;
                task.integrationBranch = branch;
            }
            const auto made = faifocode::daemon::team_git::createWorktree(team, task);
            QVERIFY2(made.worktree.has_value(), qPrintable(made.error));
            request.worktree = made.worktree->worktree;
        }
        const auto plan = buildPlan(request);
        QVERIFY2(usable(plan), qPrintable(plan.error));
        QCOMPARE(plan.base->ref, base);
        QCOMPARE(plan.base->reason, QStringLiteral("recorded"));
        QCOMPARE(plan.steps.first().run, "echo " + name);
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

    // One approval covers every worktree of the repository on this computer.
    void theApprovalNamesTheRepositoryTheContentAndThePlace() {
        const Fixture f;
        const auto first = buildPlan(local(f));
        QVERIFY2(usable(first), qPrintable(first.error));
        const auto digest = first.approval.digest();
        QVERIFY(!digest.isEmpty());
        QCOMPARE(planJson(first).value("digest").toString(), digest);
        // Work in the worktree, more to run after setup and another worktree need no new one.
        QVERIFY(write(f.worktree + "/scripts/prepare.sh", "echo other\n"));
        QVERIFY(write(f.worktree + "/lock.txt", "two\n"));
        QCOMPARE(buildPlan(local(f)).approval.digest(), digest);
        QCOMPARE(buildPlan(local(f, true, true)).approval.digest(), digest);
        const auto other = f.root + "/other";
        QVERIFY(git(f.repository, {"worktree", "add", "-q", "-b", "other", other, "main"}));
        auto request = local(f);
        request.worktree = other;
        QCOMPARE(buildPlan(request).approval.digest(), digest);
        // Another place, another content and another repository do.
        QStringList digests{digest};
        const auto isNew = [&](const SetupPlan& plan) {
            const auto next = plan.approval.digest();
            const bool is = usable(plan) && !next.isEmpty() && !digests.contains(next);
            digests.append(next);
            return is;
        };
        QVERIFY(isNew(buildPlan(remote(f))));
        request = local(f);
        request.labels = QStringList{"os:macos"};
        QVERIFY(isNew(buildPlan(request)));
        QVERIFY(f.configure(QByteArray(configuration).replace("echo test", "echo tested")));
        QVERIFY(isNew(buildPlan(local(f))));
        const Fixture elsewhere;
        QVERIFY(isNew(buildPlan(local(elsewhere))));
    }
    // A team's task reads the commit it started at, wherever its branch is by now.
    void theCommitOfATaskDecidesItsConfiguration() {
        const Fixture f;
        const auto before = buildPlan(local(f));
        QVERIFY(f.configure("version: 1\nsetup:\n  steps:\n    - run: echo later\n"));
        auto request = local(f);
        request.baseCommit = before.base->commit;
        const auto plan = buildPlan(request);
        QVERIFY2(usable(plan), qPrintable(plan.error));
        QCOMPARE(plan.steps.size(), 2);
        QCOMPARE(plan.base->commit, before.base->commit);
        QCOMPARE(plan.approval.digest(), before.approval.digest());
        QVERIFY(buildPlan(local(f)).approval.digest() != before.approval.digest());
    }

    void nothingNamedLeadsOutOfTheWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("Windows makes shortcuts, not symbolic links");
        const auto codeOf = [](const Fixture& f) { return buildPlan(local(f)).errorCode; };
        {
            const Fixture f("version: 1\nsetup:\n  steps:\n    - run: true\n"
                            "      directory: linked\n");
            QCOMPARE(codeOf(f), QStringLiteral("directory_missing"));
            QVERIFY(QFile::link(f.root, f.worktree + "/linked"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
        {
            const Fixture f;
            QVERIFY(QFile::remove(f.worktree + "/lock.txt"));
            QVERIFY(QFile::link("/etc/hosts", f.worktree + "/lock.txt"));
            QCOMPARE(codeOf(f), QStringLiteral("outside_worktree"));
        }
        // What a command names is the user's to judge: they read it before they approve.
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh ../outside.sh\n");
        QCOMPARE(codeOf(f), QString());
    }

    void aWorktreeIsUntouchedUntilItsFilesOrCommitChange() {
        const Fixture f;
        QByteArray out;
        QVERIFY(git(f.worktree, {"rev-parse", "HEAD"}, &out));
        const auto commit = QString::fromLatin1(out.trimmed());
        QVERIFY(untouchedSince(f.worktree, commit));
        QVERIFY(!untouchedSince(f.worktree, {}));
        // Git ignores this one: it is no work of the member.
        QVERIFY(write(f.worktree + "/runs.txt", "x\n"));
        QVERIFY(untouchedSince(f.worktree, commit));
        QVERIFY(write(f.worktree + "/new.txt", "x\n"));
        QVERIFY(!untouchedSince(f.worktree, commit));
        QVERIFY(QFile::remove(f.worktree + "/new.txt"));
        QVERIFY(write(f.worktree + "/lock.txt", "two\n"));
        QVERIFY(!untouchedSince(f.worktree, commit));
        QVERIFY(git(f.worktree, {"commit", "-qam", "work"}));
        QVERIFY(!untouchedSince(f.worktree, commit));
        QVERIFY(!untouchedSince(f.root + "/none", commit));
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
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f;
        auto plan = buildPlan(local(f, true, true));
        QCOMPARE(localState(plan).completed, 0);
        auto ran = run(plan);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.outcome, QStringLiteral("done"));
        QCOMPARE(ran.progress.step, 4);
        QCOMPARE(ran.progress.total, 4);
        QCOMPARE(ran.progress.name, QStringLiteral("Check"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install", "build", "test"}));
        // Setup counts, build runs again; other files of the worktree do not matter.
        QVERIFY(write(f.worktree + "/scripts/prepare.sh", "echo other >> runs.txt\n"));
        plan = buildPlan(local(f, true));
        QVERIFY(localState(plan).complete());
        ran = run(plan);
        QCOMPARE(ran.progress.reused, 2);
        QCOMPARE(f.runs().mid(4), QStringList{"build"});
        // Asked for, every setup step runs again.
        ran = run(buildPlan(local(f)), true);
        QCOMPARE(ran.progress.reused, 0);
        QCOMPARE(f.runs().mid(5), (QStringList{"other", "install"}));
        // The progress is not a change in the worktree.
        QByteArray status;
        QVERIFY(git(f.worktree, {"status", "--porcelain"}, &status));
        QCOMPARE(status, QByteArray(" M scripts/prepare.sh\n"));
    }
    void whatMakesFinishedSetupCountNoMore_data() {
        QTest::addColumn<QString>("change");
        for (const auto* change : {"output", "input", "input gone", "content"})
            QTest::newRow(change) << QString(change);
    }
    void whatMakesFinishedSetupCountNoMore() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        QFETCH(QString, change);
        const Fixture f;
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
        if (change == "output")
            QVERIFY(QDir(f.worktree + "/made").removeRecursively());
        else if (change == "input")
            QVERIFY(write(f.worktree + "/lock.txt", "two\n"));
        else if (change == "input gone")
            QVERIFY(QFile::remove(f.worktree + "/lock.txt"));
        else
            QVERIFY(f.configure(QByteArray(configuration).replace("minutes: 5", "minutes: 6")));
        const auto plan = buildPlan(local(f));
        QCOMPARE(localState(plan).completed, 0);
        const auto ran = run(plan);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
    }

    // The folder of a step is checked where the step runs too: an earlier one may have changed it.
    void aStepsFolderStaysInTheWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f("version: 1\nsetup:\n  steps:\n"
                        "    - run: rm -r scripts; ln -s \"$TARGET\" scripts\n"
                        "    - run: echo x > new.txt\n      directory: scripts\n");
        const auto outside = f.root + "/other";
        QVERIFY(QDir().mkpath(outside));
        qputenv("TARGET", outside.toUtf8());
        const auto there = run(buildPlan(remote(f)), false, copyOf(f, "one"));
        const auto here = run(buildPlan(local(f)));
        qunsetenv("TARGET");
        for (const auto& ran : {here, there}) {
            QCOMPARE(ran.code, 90);
            QCOMPARE(ran.progress.outcome, QStringLiteral("directory"));
            QCOMPARE(ran.progress.detail, QStringLiteral("scripts"));
        }
        QVERIFY(QDir(outside).isEmpty());
    }

    void anOutputOutsideTheWorktreeIsNone_data() {
        QTest::addColumn<bool>("file");
        QTest::newRow("folder") << false;
        QTest::newRow("file") << true;
    }
    void anOutputOutsideTheWorktreeIsNone() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        QFETCH(bool, file);
        const Fixture f;
        const auto target = f.root + (file ? "/kept.txt" : "/kept");
        QVERIFY(write(f.root + "/kept/a.txt", "a\n") && write(f.root + "/kept.txt", "a\n"));
        const auto workspace = copyOf(f, "one");
        const auto there = buildPlan(remote(f));
        const auto here = buildPlan(local(f));
        QCOMPARE(run(here).code, 0);
        QCOMPARE(run(there, false, workspace).code, 0);
        QCOMPARE(run(there, false, workspace).progress.reused, 2);
        QVERIFY(localState(buildPlan(local(f))).complete());
        // A finished setup whose output now leads elsewhere does not count, here or on a Runner,
        // and nothing is run on it from here; a setup that leaves such an output fails.
        for (const auto& tree : {f.worktree, workspace})
            QVERIFY(QDir(tree + "/made").removeRecursively() &&
                    QFile::link(target, tree + "/made"));
        QCOMPARE(localState(here).completed, 0);
        QCOMPARE(buildPlan(local(f)).errorCode, QStringLiteral("outside_worktree"));
        const Fixture other(
            QByteArray(configuration).replace("mkdir -p made", "ln -s \"$TARGET\" made"));
        QCOMPARE(run(there, false, workspace).progress.reused, 0);
        qputenv("TARGET", target.toUtf8());
        const auto ran = run(buildPlan(local(other)));
        qunsetenv("TARGET");
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("output"));
        // Without that link it goes on at the step that failed.
        QVERIFY(QFile::remove(other.worktree + "/made"));
        QCOMPARE(localState(buildPlan(local(other))).completed, 1);
        QVERIFY(QFile::exists(target));
    }
    // A link that stays in the worktree is an output like any other.
    void anOutputMayBeALinkInTheWorktree() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f(
            QByteArray(configuration)
                .replace("mkdir -p made", "mkdir -p store/x; ln -s store/../store/x made"));
        const auto ran = run(buildPlan(local(f)));
        QVERIFY2(ran.code == 0, ran.output);
        QVERIFY(localState(buildPlan(local(f))).complete());
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 2);
    }

    // A snapshot can hold links where the progress is drafted: they are never written through.
    void theProgressIsNotWrittenThroughALink() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f;
        auto request = local(f);
        request.labels = QStringList{"os:linux"};
        const auto victim = f.root + "/victim.txt";
        QVERIFY(write(victim, "kept\n"));
        QVERIFY(QDir(f.worktree).mkpath(".faifocode"));
        for (const auto* name : {".setup-state.tmp", ".setup-state.XXXXXXXX"})
            QVERIFY(QFile::link(victim, f.worktree + "/.faifocode/" + name));
        const auto plan = buildPlan(request);
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        QCOMPARE(run(plan).code, 0);
        QCOMPARE(run(plan).progress.reused, 2);
        QCOMPARE(read(victim), QByteArray("kept\n"));
        const QFileInfo state(f.worktree + "/.faifocode/.setup-state");
        QVERIFY(state.isFile() && !state.isSymLink());
        // No draft is left behind: these are the progress and the two links.
        QCOMPARE(QDir(state.path())
                     .entryList({".setup-state*"}, QDir::AllEntries | QDir::Hidden | QDir::System)
                     .size(),
                 3);
    }

    // A record that lost a part, or is not what was written, proves nothing: setup starts over. The
    // whole one counts, also after a middle step, when an output of a later one is not there yet.
    void onlyAWholeRecordCounts_data() {
        QTest::addColumn<bool>("runner");
        QTest::addColumn<bool>("middle");
        QTest::newRow("here, finished") << false << false;
        QTest::newRow("here, after a middle step") << false << true;
        QTest::newRow("on a Runner, finished") << true << false;
        QTest::newRow("on a Runner, after a middle step") << true << true;
    }
    void onlyAWholeRecordCounts() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        QFETCH(bool, runner);
        QFETCH(bool, middle);
        const Fixture f(middle ? QByteArray(configuration).replace("mkdir -p made", "exit 3")
                               : QByteArray(configuration));
        const auto tree = runner ? copyOf(f, "one") : f.worktree;
        const auto plan = buildPlan(runner ? remote(f) : local(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        const auto path =
            runner ? tree + "/.faifocode/.setup-state" : localStatePath(plan.worktree);
        const int steps = middle ? 1 : 2;
        const int code = middle ? 3 : 0;
        QCOMPARE(run(plan, false, tree).code, code);
        const auto whole = read(path);
        QCOMPARE(QFileInfo::exists(tree + "/made"), !middle);
        // What the driver goes on after, and what this machine says of it before.
        const auto counted = [&](const QByteArray& record) {
            if (!write(path, record))
                return -1;
            const int said = localState(plan).completed;
            const auto ran = run(plan, false, tree);
            if (ran.code != code || (!runner && said != ran.progress.reused)) {
                qWarning() << "said" << said << "reused" << ran.progress.reused << ran.output;
                return -1;
            }
            return ran.progress.reused;
        };
        QCOMPARE(counted(whole), steps);

        QHash<QString, QByteArray> broken{
            {"empty", {}},
            {"twice", whole + whole},
            {"more", whole + "output made\n"},
            {"an empty line more", whole + '\n'},
            {"more without a line end", whole + "x"},
            {"other line ends", QByteArray(whole).replace("\n", "\r\n")},
            {"garbage", QByteArray(400, '\xff')},
            {"zeros", QByteArray(whole.size(), '\0')},
            // A shell reads these as if the zeros were not there.
            {"a zero before it", '\0' + whole},
            {"a zero after it", whole + '\0'},
            {"zeros after it", whole + QByteArray(32, '\0')}};
        // Cut inside, at and after every line.
        for (qsizetype end = whole.indexOf('\n'); end >= 0; end = whole.indexOf('\n', end + 1))
            for (const auto size : {end - 1, end, end + 1})
                if (size < whole.size())
                    broken.insert(QStringLiteral("cut at %1").arg(size), whole.first(size));
        auto lines = whole.split('\n');
        lines.removeLast();
        for (qsizetype i = 0; i < lines.size(); ++i) {
            auto changed = lines;
            changed.removeAt(i);
            broken.insert(QStringLiteral("without line %1").arg(i), changed.join('\n') + '\n');
            changed.insert(i, lines.at(i));
            changed.insert(i, lines.at(i));
            broken.insert(QStringLiteral("line %1 twice").arg(i), changed.join('\n') + '\n');
            for (const qsizetype at : {qsizetype{1}, lines.at(i).size() / 2, lines.at(i).size()}) {
                changed = lines;
                changed[i].insert(at, '\0');
                broken.insert(QStringLiteral("a zero in line %1 at %2").arg(i).arg(at),
                              changed.join('\n') + '\n');
            }
            changed = lines;
            changed[i] += 'x';
            broken.insert(QStringLiteral("line %1 changed").arg(i), changed.join('\n') + '\n');
            if (i > 0 && lines.at(i) != lines.at(i - 1)) {
                changed = lines;
                changed.swapItemsAt(i, i - 1);
                broken.insert(QStringLiteral("line %1 moved").arg(i), changed.join('\n') + '\n');
            }
        }
        // Another number of finished steps, which would leave one out.
        auto counts = lines;
        counts[3] = middle ? "2" : "1";
        broken.insert("another count", counts.join('\n') + '\n');
        // Closed with the right digest, but not as the driver writes it: both readers refuse it.
        const auto closed = [](const QByteArray& body) -> QByteArray {
            return body + "end " +
                   QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex() + '\n';
        };
        const QByteArray body = lines.first(lines.size() - 1).join('\n') + '\n';
        QCOMPARE(closed(body), whole);
        broken.insert("closed, an empty line more", closed(body + '\n'));
        broken.insert("closed, an empty line first", closed('\n' + body));
        broken.insert("closed, a zero more", closed(body + '\0'));
        for (const auto* const count : {"", "+1", " 1", "1 ", "-1", "0", "99999999999999999999"}) {
            counts = lines.first(lines.size() - 1);
            counts[3] = count;
            broken.insert(QStringLiteral("closed, count '%1'").arg(QLatin1String(count)),
                          closed(counts.join('\n') + '\n'));
        }
        for (auto it = broken.cbegin(); it != broken.cend(); ++it)
            QVERIFY2(counted(it.value()) == 0, qPrintable(it.key()));
        // Every other place to cut it or to put a zero, for the reader that starts no process.
        for (qsizetype size = 0; size < whole.size() && !runner; ++size) {
            QVERIFY(write(path, whole.first(size)));
            QVERIFY2(localState(plan).completed == 0, qPrintable(QString::number(size)));
            QVERIFY(write(path, QByteArray(whole).insert(size, '\0')));
            QVERIFY2(localState(plan).completed == 0, qPrintable(QString::number(size)));
        }
        QCOMPARE(counted(whole), steps);
    }

    void aConfigurationWithOnlyABuildCanBeBuilt() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f("version: 1\nbuild:\n  steps:\n    - run: echo build >> runs.txt\n");
        const auto nothing = buildPlan(local(f));
        QCOMPARE(nothing.errorCode, QStringLiteral("no_setup"));
        const auto shown = planJson(nothing);
        QCOMPARE(shown.value("config").toObject().value("state").toString(),
                 QStringLiteral("ready"));
        QVERIFY(shown.value("has_build").toBool() && !shown.value("has_setup").toBool());
        const auto ran = run(buildPlan(local(f, true)));
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(f.runs(), QStringList{"build"});
    }

    void aFailedStepStopsTheRestAndIsWhereRetryStarts() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        Fixture f(QByteArray(configuration).replace("mkdir -p made", "[ -e made/go ]"));
        auto ran = run(buildPlan(local(f, true)));
        QCOMPARE(ran.code, 1);
        QCOMPARE(ran.progress.outcome, QStringLiteral("failed"));
        QCOMPARE(ran.progress.step, 2);
        QCOMPARE(ran.progress.name, QStringLiteral("Install"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install"})); // no build
        QCOMPARE(localState(buildPlan(local(f))).completed, 1);
        QVERIFY(write(f.worktree + "/made/go", ""));
        ran = run(buildPlan(local(f, true)));
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 1);
        QCOMPARE(f.runs().mid(2), (QStringList{"install", "build"}));
    }

    void anOutputTheSetupDidNotMakeFailsIt() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f(QByteArray(configuration).replace("mkdir -p made", "true"));
        const auto ran = run(buildPlan(local(f, true)));
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("output"));
        QCOMPARE(ran.progress.detail, QStringLiteral("made"));
        QCOMPARE(f.runs(), (QStringList{"prepare", "install"}));
    }

    void aRunnersWorkspaceKeepsItsOwnProgress() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        Fixture f;
        auto request = local(f, true);
        request.labels = QStringList{"os:linux"};
        const auto plan = buildPlan(request);
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        const auto first = copyOf(f, "one");
        QCOMPARE(run(plan, false, first).code, 0);
        QCOMPARE(run(plan, false, first).progress.reused, 2);
        // Another Runner starts over; so does this one when its files are gone.
        QCOMPARE(run(plan, false, copyOf(f, "two")).progress.reused, 0);
        QVERIFY(QDir(first + "/made").removeRecursively());
        QCOMPARE(run(plan, false, first).progress.reused, 0);
        QCOMPARE(localState(buildPlan(local(f))).completed, 0);
    }

    void aStopIsSaidAndKeepsFinishedSteps() {
        FAIFOCODE_SKIP_ON_WINDOWS("the driver runs with /bin/sh");
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: true\n    - run: sleep 5\n");
        const auto plan = buildPlan(local(f));
        QProcess process;
        process.setWorkingDirectory(f.worktree);
        process.start("/bin/sh", {"-c", driverScript(plan, {"tag", false})});
        QByteArray output;
        QTRY_VERIFY_WITH_TIMEOUT((output += process.readAll(), output.contains("step 2/2")), 5000);
#ifndef Q_OS_WIN
        ::kill(static_cast<pid_t>(process.processId()), SIGTERM);
#endif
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
};

QTEST_GUILESS_MAIN(WorktreeSetupPlanTest)
#include "WorktreeSetupPlanTest.moc"
