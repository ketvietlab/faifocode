#include "WorktreeSetupFixture.h"
#include "cloud/WorktreeBranches.h"
#include "runtime/TeamGit.h"
#include "setup/SetupCommand.h"
#include "setup/SetupDriver.h"
#include "setup/SetupPlan.h"
#include "setup/SetupYaml.h"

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
// The snapshot a Runner gets: the files without a git directory.
QString copyOf(const Fixture& f, const QString& name) {
    const QString target = f.root + "/runner-" + name;
    QProcess::execute("/bin/cp", {"-R", f.worktree, target});
    QFile::remove(target + "/.git");
    return target;
}

// As installers do, `leave NAME TEXT` adds a line to NAME.local, a file no command names, and
// `note TEXT` one to a log that is not in the worktree.
class Tools final {
  public:
    explicit Tools(const Fixture& f) : log(f.root + "/log.txt"), path_(qgetenv("PATH")) {
        const auto folder = f.root + "/tools";
        for (const auto& [name, script] :
             {std::pair{"leave", "#!/bin/sh\necho \"$2\" >> \"$1.local\"\n"},
              std::pair{"note", "#!/bin/sh\necho \"$1\" >> \"$NOTES\"\n"}}) {
            const auto file = folder + '/' + name;
            if (!write(file, script) ||
                !QFile::setPermissions(file,
                                       QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
                qFatal("tools");
        }
        qputenv("PATH", folder.toUtf8() + ':' + path_);
        qputenv("NOTES", log.toUtf8());
    }
    ~Tools() {
        qputenv("PATH", path_);
        qunsetenv("NOTES");
    }
    Q_DISABLE_COPY_MOVE(Tools)
    const QString log;

  private:
    const QByteArray path_;
};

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
        QVERIFY2(plan.ok(), qPrintable(plan.error));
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
    void aScriptIsFollowedHoweverItIsWritten_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::addColumn<QString>("path");
        QTest::newRow("quoted") << QByteArray("sh 'scripts/prepare file.sh'")
                                << "scripts/prepare file.sh";
        QTest::newRow("part quoted")
            << QByteArray("sh scripts/\"prepare file\".sh") << "scripts/prepare file.sh";
        QTest::newRow("escaped") << QByteArray("sh scripts/prepare\\ file.sh")
                                 << "scripts/prepare file.sh";
        QTest::newRow("nested") << QByteArray("sh -c \"sh 'scripts/prepare file.sh'\"")
                                << "scripts/prepare file.sh";
        QTest::newRow("from the working folder")
            << QByteArray("sh \"$PWD/scripts/prepare file.sh\"") << "scripts/prepare file.sh";
        QTest::newRow("after cd") << QByteArray("cd scripts && sh 'prepare file.sh'")
                                  << "scripts/prepare file.sh";
        QTest::newRow("up again") << QByteArray("cd scripts && sh ../top.sh") << "top.sh";
        QTest::newRow("the same folder twice")
            << QByteArray("cd src && cd src && sh generate.sh") << "src/src/generate.sh";
        QTest::newRow("after a subshell")
            << QByteArray("(cd a && true); cd src && sh generate.sh") << "src/generate.sh";
        QTest::newRow("cd with an option")
            << QByteArray("cd -P -- src && sh generate.sh") << "src/generate.sh";
        QTest::newRow("in a loop")
            << QByteArray("while true; do cd src; sh generate.sh; done") << "src/src/generate.sh";
        QTest::newRow("eval") << QByteArray("eval cd src && sh generate.sh") << "src/generate.sh";
        QTest::newRow("trap") << QByteArray("trap 'cd src && sh generate.sh' EXIT")
                              << "src/generate.sh";
        QTest::newRow("a module") << QByteArray("python3 -m tools.gen") << "tools/gen.py";
        QTest::newRow("a module's package")
            << QByteArray("python3 -m tools.gen") << "tools/__init__.py";
        QTest::newRow("a package run as a module")
            << QByteArray("python3 -m tools.gen") << "tools/gen/__init__.py";
        QTest::newRow("a module after options")
            << QByteArray("python3 -W ignore -Im tools.gen") << "tools/__init__.py";
        QTest::newRow("a module in one word")
            << QByteArray("python3 -mtools.gen") << "tools/__init__.py";
        QTest::newRow("a module from PYTHONPATH")
            << QByteArray("export PYTHONPATH=\"lib:src:$PYTHONPATH\"; python3 -m tools.gen")
            << "src/tools/__init__.py";
        QTest::newRow("a module by another tool")
            << QByteArray("uv run python -m tools.gen") << "tools/__init__.py";
        QTest::newRow("a module a module runs")
            << QByteArray("python3 -m unittest tools.gen") << "tools/__init__.py";
        QTest::newRow("a folder python runs") << QByteArray("python3 tools") << "tools/__main__.py";
        QTest::newRow("a folder node runs") << QByteArray("node ./tools") << "tools/index.js";
        QTest::newRow("make -C") << QByteArray("make -C scripts") << "scripts/Makefile";
    }
    void aScriptIsFollowedHoweverItIsWritten() {
        QFETCH(QByteArray, command);
        QFETCH(QString, path);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: |\n        " + command + "\n");
        QVERIFY(write(f.worktree + '/' + path, "true\n"));
        // Here and on a Runner.
        const QList<SetupRequest> requests{local(f), remote(f)};
        QList<SetupPlan> before;
        for (const SetupRequest& request : requests) {
            before.append(buildPlan(request));
            QVERIFY2(before.last().ok(), qPrintable(before.last().error));
            QVERIFY(std::any_of(before.last().files.cbegin(), before.last().files.cend(),
                                [&](const PlanFile& file) { return file.path == path; }));
        }
        QVERIFY(write(f.worktree + '/' + path, "false\n"));
        for (qsizetype i = 0; i < requests.size(); ++i) {
            const auto after = buildPlan(requests.at(i));
            QVERIFY(after.digest != before.at(i).digest);
            QVERIFY(after.setupKey != before.at(i).setupKey);
            // The plan approved before runs nothing.
            QCOMPARE(run(before.at(i), false, i == 0 ? QString() : copyOf(f, "one")).code, 90);
        }
    }

    // node and bun run what package.json names in the folder they are given, however it is written.
    void theMainOfAFolderIsFollowed_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::addColumn<QString>("folder");
        QTest::addColumn<QByteArray>("field");
        QTest::addColumn<QString>("path");
        QTest::newRow("node ./tools")
            << QByteArray("node ./tools") << "tools" << QByteArray("main") << "lib/start.js";
        QTest::newRow("node ./tools/")
            << QByteArray("node ./tools/") << "tools" << QByteArray("main") << "lib/start.js";
        QTest::newRow("without its ending")
            << QByteArray("node tools") << "tools" << QByteArray("main") << "run";
        QTest::newRow("node ./") << QByteArray("node ./") << "." << QByteArray("main")
                                 << "start.js";
        QTest::newRow("node .") << QByteArray("node .") << "." << QByteArray("main") << "start.js";
        QTest::newRow("bun's module")
            << QByteArray("bun ./tools") << "tools" << QByteArray("module") << "esm/index.mjs";
    }
    void theMainOfAFolderIsFollowed() {
        QFETCH(QByteArray, command);
        QFETCH(QString, folder);
        QFETCH(QByteArray, field);
        QFETCH(QString, path);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: " + command + "\n");
        const QString file = QDir::cleanPath(
            folder + '/' + (path.contains('.') ? path : path + QStringLiteral(".js")));
        QVERIFY(write(f.worktree + '/' + file, "true\n"));
        QVERIFY(write(f.worktree + '/' + folder + "/package.json",
                      "{\"" + field + "\": \"./" + path.toUtf8() + "\"}\n"));
        const QList<SetupRequest> requests{local(f), remote(f)};
        QList<SetupPlan> before;
        for (const SetupRequest& request : requests) {
            before.append(buildPlan(request));
            QVERIFY2(before.last().ok(), qPrintable(before.last().error));
            QVERIFY(std::any_of(before.last().files.cbegin(), before.last().files.cend(),
                                [&](const PlanFile& named) { return named.path == file; }));
        }
        QVERIFY(write(f.worktree + '/' + file, "false\n"));
        for (qsizetype i = 0; i < requests.size(); ++i) {
            const auto after = buildPlan(requests.at(i));
            QVERIFY(after.digest != before.at(i).digest);
            QVERIFY(after.setupKey != before.at(i).setupKey);
            const auto ran = run(before.at(i), false, i == 0 ? QString() : copyOf(f, "one"));
            QCOMPARE(ran.code, 90);
            QCOMPARE(ran.progress.detail, file);
        }
    }

    // The approval holds every file Git does not ignore, also one that no command names, such as a
    // module a script imports. A step can read any of them, so setup has to run again as well.
    void everyFileOfTheWorktreeIsApproved() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh scripts/prepare.sh\n");
        const auto unchanged = buildPlan(local(f));
        QVERIFY2(unchanged.ok(), qPrintable(unchanged.error));
        QCOMPARE(buildPlan(local(f)).digest, unchanged.digest);
        QCOMPARE(buildPlan(local(f)).setupKey, unchanged.setupKey);
        QStringList digests{unchanged.digest};
        QStringList keys{unchanged.setupKey};
        const auto changed = [&] {
            const auto plan = buildPlan(local(f));
            if (!plan.ok() || digests.contains(plan.digest) || keys.contains(plan.setupKey))
                return false;
            digests.append(plan.digest);
            keys.append(plan.setupKey);
            return true;
        };
        QVERIFY(write(f.worktree + "/lib/helper.js", "one\n"));
        QVERIFY(changed());
        QVERIFY(write(f.worktree + "/lib/helper.js", "two\n"));
        QVERIFY(changed());
        QVERIFY(git(f.worktree, {"add", "lib/helper.js"}));
        QVERIFY(changed());
        QVERIFY(write(f.worktree + "/.gitignore", "made\nruns.txt\ngo\nextra\n"));
        QVERIFY(changed());
        QVERIFY(QFile::link("lib", f.worktree + "/lib-link"));
        QVERIFY(changed());
        QVERIFY(QFile::remove(f.worktree + "/lib-link") &&
                QFile::link("scripts", f.worktree + "/lib-link"));
        QVERIFY(changed());
        QVERIFY(QFile::remove(f.worktree + "/lock.txt"));
        QVERIFY(changed());
        // What Git ignores is not in it.
        QVERIFY(write(f.worktree + "/runs.txt", "x\n"));
        QCOMPARE(buildPlan(local(f)).digest, digests.last());
        QCOMPARE(buildPlan(local(f)).setupKey, keys.last());
    }
    // What setup makes is approved like any other file, but does not start setup again.
    void anOutputIsApprovedButNoInputOfSetup() {
        const Fixture f(
            "version: 1\nsetup:\n  outputs:\n    - out\n  steps:\n    - run: mkdir out\n");
        const auto before = buildPlan(local(f));
        QVERIFY2(before.ok(), qPrintable(before.error));
        QVERIFY(write(f.worktree + "/out/a.txt", "one\n"));
        const auto after = buildPlan(local(f));
        QVERIFY(after.digest != before.digest);
        QCOMPARE(after.setupKey, before.setupKey);
        // Only below the output itself, not what merely starts like it.
        QVERIFY(write(f.worktree + "/output.txt", "one\n"));
        QVERIFY(buildPlan(local(f)).setupKey != before.setupKey);
    }
    // What cannot be read file by file is not approved blindly.
    void aWorktreeThatCannotBeReadIsRefused() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh scripts/prepare.sh\n");
        QVERIFY(QDir().mkpath(f.worktree + "/nested"));
        QVERIFY(git(f.worktree + "/nested", {"init", "-q"}));
        QVERIFY(write(f.worktree + "/nested/a.txt", "a\n"));
        for (const auto& request : {local(f), remote(f)}) {
            const auto plan = buildPlan(request);
            QCOMPARE(plan.errorCode, QStringLiteral("worktree_unconfirmed"));
            QVERIFY2(plan.error.contains("nested"), qPrintable(plan.error));
        }
    }

    // A name in the worktree that a link there takes out of it is refused, whatever the word is.
    void aLinkOutOfTheWorktreeIsNoMereArgument_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::newRow("argument") << QByteArray("cp lock.txt selected");
        QTest::newRow("below an argument") << QByteArray("cp lock.txt selected/copy.txt");
        QTest::newRow("not there yet") << QByteArray("mkdir -p selected/child/sub");
        QTest::newRow("read") << QByteArray("cat selected/a.txt");
    }
    void aLinkOutOfTheWorktreeIsNoMereArgument() {
        QFETCH(QByteArray, command);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: " + command + "\n");
        const auto outside = f.root + "/other";
        QVERIFY(write(outside + "/a.txt", "a\n"));
        QVERIFY(QFile::link(outside, f.worktree + "/selected"));
        for (const auto& request : {local(f), remote(f)}) {
            const auto plan = buildPlan(request);
            QCOMPARE(plan.errorCode, QStringLiteral("outside_worktree"));
            QVERIFY2(plan.error.contains("selected"), qPrintable(plan.error));
        }
    }

    // Where only running decides the path, the step cannot be checked and does not run.
    void whatOnlyRunningDecidesIsRefused_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::addColumn<bool>("refused");
        QTest::newRow("cd") << QByteArray("cd \"$DIR\" && make") << true;
        QTest::newRow("make -C") << QByteArray("make -C \"$DIR\"") << true;
        QTest::newRow("script") << QByteArray("sh \"$SCRIPT\"") << true;
        QTest::newRow("in a loop")
            << QByteArray("for f in scripts/*.sh; do sh \"$f\"; done") << true;
        QTest::newRow("written") << QByteArray("echo x > \"$OUT\"") << true;
        QTest::newRow("program") << QByteArray("\"$TOOL\" build") << true;
        QTest::newRow("output") << QByteArray("cd $(cat where.txt) && make") << true;
        QTest::newRow("an argument") << QByteArray("echo \"$PATH\"") << false;
        QTest::newRow("a value") << QByteArray("export PATH=\"$PWD/bin:$PATH\"") << false;
    }
    void whatOnlyRunningDecidesIsRefused() {
        QFETCH(QByteArray, command);
        QFETCH(bool, refused);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: |\n        " + command + "\n");
        for (const auto& request : {local(f), remote(f)}) {
            const auto plan = buildPlan(request);
            QCOMPARE(plan.errorCode, refused ? QStringLiteral("unconfirmed_path") : QString());
        }
    }

    // After a linked folder, .. is the parent of the folder it links to.
    void aScriptBehindALinkedFolderIsFollowed_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::newRow("after cd") << QByteArray("cd link && sh ../go.sh");
        QTest::newRow("in the path") << QByteArray("sh link/../go.sh");
        QTest::newRow("below the link") << QByteArray("cd link && sh go.sh");
    }
    void aScriptBehindALinkedFolderIsFollowed() {
        QFETCH(QByteArray, command);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: " + command + "\n");
        QVERIFY(QDir(f.worktree).mkpath("deep/inner"));
        QVERIFY(QFile::link("deep/inner", f.worktree + "/link"));
        const QString path = command.contains("..") ? "deep/go.sh" : "deep/inner/go.sh";
        QVERIFY(write(f.worktree + '/' + path, "echo one >> \"$OLDPWD/runs.txt\"\n"));
        const auto before = buildPlan(local(f));
        QVERIFY2(before.ok(), qPrintable(before.error));
        QVERIFY(std::any_of(before.files.cbegin(), before.files.cend(),
                            [&](const PlanFile& file) { return file.path == path; }));
        QVERIFY(write(f.worktree + '/' + path, "true\n"));
        QVERIFY(buildPlan(local(f)).digest != before.digest);
    }

    // The same command through a link that leads elsewhere now is another one, also when every file
    // it finds there has the same content.
    void whereALinkLeadsIsApproved_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::newRow("cd") << QByteArray("cd selected && pwd");
        QTest::newRow("cd below") << QByteArray("cd selected/inner && pwd");
        QTest::newRow("make -C") << QByteArray("make -C selected");
        QTest::newRow("script") << QByteArray("sh selected/go.sh");
        QTest::newRow("linked script") << QByteArray("sh go.sh");
        QTest::newRow("written") << QByteArray("echo x > selected/out.txt");
        QTest::newRow("argument") << QByteArray("cp lock.txt selected");
    }
    void whereALinkLeadsIsApproved() {
        QFETCH(QByteArray, command);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: " + command + "\n");
        for (const QString name : {"a", "b"})
            QVERIFY(write(f.worktree + '/' + name + "/go.sh", "pwd >> \"$OLDPWD/runs.txt\"\n") &&
                    write(f.worktree + '/' + name + "/inner/Makefile", "all:\n") &&
                    write(f.worktree + '/' + name + "/Makefile", "all:\n"));
        const auto select = [&](const QString& name) {
            QFile::remove(f.worktree + "/selected");
            QFile::remove(f.worktree + "/go.sh");
            return QFile::link(name, f.worktree + "/selected") &&
                   QFile::link(name + "/go.sh", f.worktree + "/go.sh");
        };
        QVERIFY(select("a"));
        for (const auto& request : {local(f), remote(f)}) {
            QVERIFY(select("a"));
            const auto before = buildPlan(request);
            QVERIFY2(before.ok(), qPrintable(before.error));
            const auto same = buildPlan(request);
            QCOMPARE(same.digest, before.digest);
            QVERIFY(select("b"));
            const auto after = buildPlan(request);
            QVERIFY2(after.ok(), qPrintable(after.error));
            QVERIFY(after.digest != before.digest);
            QVERIFY(after.setupKey != before.setupKey);
            // The script says so too, on whichever machine it runs.
            const auto ran = run(before, false, f.worktree);
            QCOMPARE(ran.code, 90);
            QCOMPARE(ran.progress.outcome, QStringLiteral("changed"));
            QCOMPARE(ran.progress.step, 0);
        }
    }

    void whatRunsFromOutsideIsRefused_data() {
        QTest::addColumn<QString>("command"); // %1 is a folder outside the worktree
        QTest::addColumn<bool>("remote");
        QTest::addColumn<bool>("allowed");
        QTest::newRow("script") << "sh %1/outside.sh" << false << false;
        QTest::newRow("quoted script") << "sh '%1/out side.sh'" << false << false;
        QTest::newRow("program") << "%1/outside.sh" << false << false;
        QTest::newRow("sourced") << ". %1/outside.sh" << false << false;
        QTest::newRow("input") << "cp %1/outside.sh x" << false << false;
        QTest::newRow("redirected input") << "sh < %1/outside.sh" << false << false;
        QTest::newRow("folder") << "cd %1 && sh outside.sh" << false << false;
        QTest::newRow("home folder") << "cd && sh outside.sh" << false << false;
        QTest::newRow("folder above") << "cd .. && sh outside.sh" << false << false;
        QTest::newRow("make elsewhere") << "make -C %1" << false << false;
        QTest::newRow("written") << "echo x > %1/new.txt" << false << false;
        QTest::newRow("written above") << "echo x > ../new.txt" << false << false;
        // It cannot be seen from here what a Runner has there.
        QTest::newRow("unseen on a Runner") << "sh /srv/none/setup.sh" << true << false;
        QTest::newRow("unseen program on a Runner") << "/srv/none/setup" << true << false;
        QTest::newRow("installed tools")
            << "/usr/bin/env SHELL=/bin/sh /bin/sh -c true" << false << true;
        QTest::newRow("tools on a Runner") << "/usr/bin/env /opt/tools/bin/x" << true << true;
        QTest::newRow("no output") << "echo x > /dev/null 2>&1" << true << true;
        QTest::newRow("pattern") << "awk '/^a/ {print}' lock.txt" << true << true;
        QTest::newRow("up twice") << "cd scripts && cd .. && cd .. && sh outside.sh" << false
                                  << false;
        QTest::newRow("up twice at once") << "cd .. && cd .. && true" << false << false;
        QTest::newRow("up in a loop") << "for i in 1 2; do cd ..; done" << false << false;
        QTest::newRow("up in a function")
            << "up() { cd ..; }; cd scripts; up; up" << false << false;
        QTest::newRow("up after a skipped cd") << "false && cd scripts; cd .." << false << false;
        QTest::newRow("up after a subshell") << "(cd scripts); cd .." << false << false;
        QTest::newRow("up after a pipe") << "cd scripts | true; cd .." << false << false;
        QTest::newRow("up after a background cd") << "cd scripts & cd .." << false << false;
        QTest::newRow("up after sh -c") << "sh -c 'cd scripts'; cd .." << false << false;
        QTest::newRow("up after make -C") << "make -C scripts; cd .." << false << false;
        QTest::newRow("up after a negated cd")
            << "cd scripts; ! cd .. && cd scripts\n        cd .." << false << false;
        QTest::newRow("up by eval") << "eval cd .." << false << false;
        QTest::newRow("up with an option") << "cd -P .. && sh outside.sh" << false << false;
        QTest::newRow("written above, then cd")
            << "echo x > ../new.txt; mkdir -p b; cd b" << false << false;
        QTest::newRow("written behind a link") << "echo x > linked/../out.log" << false << false;
        QTest::newRow("written in a linked folder") << "echo x > linked/out.log" << false << false;
        QTest::newRow("written through a new link") << "echo x > nowhere" << false << false;
        QTest::newRow("script behind a link") << "sh linked/../outside.sh" << false << false;
        QTest::newRow("absolute on a Runner") << "sh %2/scripts/prepare.sh" << true << false;
        QTest::newRow("absolute folder on a Runner") << "cd %2 && true" << true << false;
        QTest::newRow("absolute here") << "cd %2 && sh %2/scripts/prepare.sh" << false << true;
        QTest::newRow("there and back")
            << "cd scripts && true && cd .. && cd scripts\n        cd ..; sh scripts/prepare.sh"
            << false << true;
        QTest::newRow("a folder made first")
            << "mkdir -p b/c\n        cd b/c || exit 1\n        cd ../.. && true" << false << true;
        QTest::newRow("written up from a folder")
            << "cd scripts && echo x > ../new.txt" << false << true;
        QTest::newRow("folder of a build") << "mkdir -p b && cd b && ls ../" << false << true;
    }
    void whatRunsFromOutsideIsRefused() {
        QFETCH(QString, command);
        QFETCH(bool, remote);
        QFETCH(bool, allowed);
        const Fixture f("version: 1\n");
        QVERIFY(write(f.root + "/outside.sh", "true\n"));
        QVERIFY(write(f.root + "/out side.sh", "true\n"));
        QVERIFY(QDir(f.root).mkpath("elsewhere/inner"));
        QVERIFY(QFile::link(f.root + "/elsewhere/inner", f.worktree + "/linked"));
        QVERIFY(QFile::link(f.root + "/none.txt", f.worktree + "/nowhere"));
        QVERIFY(write(f.root + "/elsewhere/outside.sh", "true\n"));
        command.replace("%1", f.root).replace("%2", f.worktree);
        QVERIFY(f.configure("version: 1\nsetup:\n  steps:\n    - run: |\n        " +
                            command.toUtf8() + "\n"));
        auto request = local(f);
        if (remote)
            request.labels = QStringList{"os:linux"};
        const auto plan = buildPlan(request);
        QCOMPARE(plan.errorCode, allowed ? QString() : QStringLiteral("outside_worktree"));
    }

    // A listed input counts on a Runner too, although an ignored file is not sent there.
    void anIgnoredInputCountsForARunner() {
        const Fixture f(QByteArray(configuration).replace("- lock.txt", "- go"));
        QVERIFY(write(f.worktree + "/go", "one\n"));
        auto request = local(f);
        request.labels = QStringList{"os:linux"};
        const auto before = buildPlan(request);
        QVERIFY2(before.ok(), qPrintable(before.error));
        QCOMPARE(before.files.constFirst().state, PlanFile::State::Ignored);
        QVERIFY(write(f.worktree + "/go", "two\n"));
        const auto after = buildPlan(request);
        QVERIFY(after.digest != before.digest);
        QVERIFY(after.setupKey != before.setupKey);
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

    // Git ignores the script, so it may be the setup's own; changed after it ran, it is not done.
    void aChangedIgnoredScriptIsRunAgain() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: echo one >> runs.txt\n"
                        "    - run: sh go\n    - run: echo made > made.txt; cat made.txt\n");
        QVERIFY(write(f.repository + "/.git/info/exclude", "made.txt\n"));
        QVERIFY(write(f.worktree + "/go", "echo go >> runs.txt\n"));
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        // What the setup made itself does not start it again.
        QVERIFY(localState(buildPlan(local(f))).complete());
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 3);
        QVERIFY(write(f.worktree + "/go", "echo other >> runs.txt\n"));
        const auto changed = buildPlan(local(f));
        QCOMPARE(localState(changed).completed, 0);
        QCOMPARE(run(changed).progress.reused, 0);
        QCOMPARE(f.runs(), (QStringList{"one", "go", "one", "other"}));
    }

    // Git ignores the script and nothing lists it, so the approval says nothing about its content:
    // what the workspace has from another run is not run.
    void aRunnerRunsNoScriptItKept() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh go\n");
        for (const bool known : {true, false}) {
            // Whether or not this machine has one as well.
            if (known)
                QVERIFY(write(f.worktree + "/go", "echo here >> runs.txt\n"));
            else
                QVERIFY(QFile::remove(f.worktree + "/go"));
            const auto plan = buildPlan(remote(f));
            QVERIFY2(plan.ok(), qPrintable(plan.error));
            const auto workspace = copyOf(f, known ? "one" : "two");
            for (const auto* script : {"echo first >> runs.txt\n", "echo second >> runs.txt\n"}) {
                QVERIFY(write(workspace + "/go", script));
                const auto ran = run(plan, false, workspace);
                QCOMPARE(ran.progress.outcome, QStringLiteral("failed"));
                QCOMPARE(read(workspace + "/runs.txt"), QByteArray());
                QVERIFY(!QFile::exists(workspace + "/go"));
            }
        }
    }
    // A listed input has an approved content.
    void aRunnerMayKeepAnApprovedInput() {
        const Fixture f("version: 1\nsetup:\n  files:\n    - go\n  steps:\n    - run: sh go\n");
        QVERIFY(write(f.worktree + "/go", "echo here >> runs.txt\n"));
        const auto workspace = copyOf(f, "one");
        QCOMPARE(run(buildPlan(remote(f)), false, workspace).code, 0);
        QCOMPARE(read(workspace + "/runs.txt"), QByteArray("here\n"));
        QVERIFY(write(workspace + "/go", "echo other >> runs.txt\n"));
        QVERIFY(run(buildPlan(remote(f)), false, workspace).code != 0);
        QCOMPARE(read(workspace + "/runs.txt"), QByteArray("here\n"));
    }
    void whatSetupMadeOnARunnerCountsWhileItIsTheSame() {
        const Fixture f("version: 1\nsetup:\n  outputs:\n    - made\n  steps:\n"
                        "    - run: |\n        note setup\n"
                        "        mkdir -p made\n"
                        "        [ -e made/tool ] || echo 'note tool' > made/tool\n"
                        "    - run: sh made/tool\n"
                        "build:\n  steps:\n    - run: |\n        note build\n"
                        "        sh made/tool\n"
                        "        echo 'note app' >> go\n        sh go\n");
        const Tools tools(f);
        const auto plan = buildPlan(remote(f, true));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        QCOMPARE(plan.unsentOutputs, QStringList{"made"});
        const auto workspace = copyOf(f, "one");
        // A tool that was there before is not taken for the setup's own.
        QVERIFY(write(workspace + "/made/tool", "note planted\n"));
        const auto runsOf = [&] {
            const auto all = QString::fromUtf8(read(tools.log));
            QFile::remove(tools.log);
            return all.split('\n', Qt::SkipEmptyParts);
        };
        const QStringList everything{"setup", "tool", "build", "tool", "app"};
        auto ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(runsOf(), everything);
        // The tool counts as setup left it, and what the build made is made again.
        ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 2);
        QCOMPARE(runsOf(), (QStringList{"build", "tool", "app"}));
        // Another tool since then means setting up again, from nothing.
        QVERIFY(write(workspace + "/made/tool", "note planted\n"));
        ran = run(plan, false, workspace);
        QCOMPARE(ran.progress.reused, 0);
        QCOMPARE(runsOf(), everything);
    }
    void aRunnerRemovesNothingBehindALink() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh made/tool\n");
        const auto workspace = copyOf(f, "one");
        QVERIFY(write(f.root + "/other/tool", "true\n"));
        QVERIFY(QFile::link(f.root + "/other", workspace + "/made"));
        // The link itself goes, so its script is not run either.
        const auto ran = run(buildPlan(remote(f)), false, workspace);
        QCOMPARE(ran.progress.outcome, QStringLiteral("failed"));
        QVERIFY(!QFileInfo(workspace + "/made").isSymbolicLink());
        QVERIFY(QFile::exists(f.root + "/other/tool"));
    }

    // A link that an earlier run left in the workspace sends no command elsewhere.
    void aRunnerFollowsNoLinkItKept_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::addColumn<QString>("link");
        QTest::addColumn<bool>("works");
        QTest::newRow("cd") << QByteArray("cd made && echo x > new.txt") << "made" << false;
        QTest::newRow("cd below") << QByteArray("mkdir -p made; cd made/sub && echo x > new.txt")
                                  << "made/sub" << false;
        QTest::newRow("made first")
            << QByteArray("mkdir -p made && cd made && echo x > new.txt") << "made" << true;
        QTest::newRow("written") << QByteArray("mkdir -p made; echo x > made/new.txt") << "made"
                                 << true;
        QTest::newRow("written through") << QByteArray("echo x > new.txt") << "new.txt" << true;
        QTest::newRow("argument") << QByteArray("mkdir -p made && cp lock.txt made") << "made"
                                  << true;
    }
    void aRunnerFollowsNoLinkItKept() {
        QFETCH(QByteArray, command);
        QFETCH(QString, link);
        QFETCH(bool, works);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: |\n        " + command + "\n");
        const auto plan = buildPlan(remote(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        const auto outside = f.root + "/other";
        QVERIFY(QDir().mkpath(outside));
        // Outside the workspace, and to a folder of the snapshot.
        for (const auto& target : {outside, QString("scripts")}) {
            const auto workspace = copyOf(f, target == outside ? "one" : "two");
            const auto place = workspace + '/' + link;
            QVERIFY(QDir().mkpath(QFileInfo(place).path()));
            const auto leads = target == outside ? target : workspace + "/scripts";
            QVERIFY(QFile::link(link.endsWith(".txt") ? leads + "/new.txt" : leads, place));
            const auto ran = run(plan, false, workspace);
            QVERIFY2((ran.code == 0) == works, ran.output);
            QVERIFY(!QFileInfo(place).isSymbolicLink());
            QVERIFY(QDir(outside).isEmpty());
            QCOMPARE(
                QDir(workspace + "/scripts").entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                QStringList{"prepare.sh"});
        }
    }
    // Clearing what earlier runs left never takes a file the snapshot brought.
    void aRunnerKeepsTheSnapshotsFiles() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: sh made/prepare.sh\n");
        for (const bool known : {false, true}) {
            // Whether or not this machine has the link that Git ignores as well.
            if (known)
                QVERIFY(QFile::link("scripts", f.worktree + "/made"));
            const auto plan = buildPlan(remote(f));
            QVERIFY2(plan.ok(), qPrintable(plan.error));
            const auto workspace = copyOf(f, known ? "one" : "two");
            QFile::remove(workspace + "/made");
            QVERIFY(QFile::link("scripts", workspace + "/made"));
            const auto ran = run(plan, false, workspace);
            QCOMPARE(ran.progress.outcome, QStringLiteral("failed"));
            QCOMPARE(read(workspace + "/runs.txt"), QByteArray());
            QVERIFY(!QFileInfo(workspace + "/made").isSymbolicLink());
            QCOMPARE(read(workspace + "/scripts/prepare.sh"),
                     read(f.worktree + "/scripts/prepare.sh"));
        }
    }
    // A link that finished setup made counts while it leads to the same place in the workspace.
    void aLinkTheSetupMadeOnARunnerCounts() {
        const Fixture f("version: 1\nsetup:\n  steps:\n"
                        "    - run: ln -sfn scripts made\n"
                        "    - run: cd made && sh ../made/prepare.sh\n"
                        "build:\n  steps:\n    - run: cd made && echo build >> ../runs.txt\n");
        const auto plan = buildPlan(remote(f, true));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        const auto workspace = copyOf(f, "one");
        auto ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 2);
        for (const auto& target : {workspace + "/.faifocode", f.root}) {
            QVERIFY(QFile::remove(workspace + "/made") && QFile::link(target, workspace + "/made"));
            ran = run(plan, false, workspace);
            QVERIFY2(ran.code == 0, ran.output);
            QCOMPARE(ran.progress.reused, 0);
            QCOMPARE(QFileInfo(workspace + "/made").readSymLink(), QStringLiteral("scripts"));
        }
        QVERIFY(QFile::exists(workspace + "/scripts/prepare.sh"));
    }
    // A link in the snapshot is used on a Runner, also to a folder a step makes there.
    void aLinkOfTheSnapshotWorksOnARunner() {
        const Fixture f("version: 1\nsetup:\n  steps:\n"
                        "    - run: mkdir -p made; cd selected && sh prepare.sh\n"
                        "    - run: cd later && echo later > new.txt\n");
        QVERIFY(QDir(f.worktree).mkpath("made"));
        QVERIFY(QFile::link("scripts", f.worktree + "/selected"));
        QVERIFY(QFile::link("made", f.worktree + "/later"));
        const auto plan = buildPlan(remote(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        const auto workspace = copyOf(f, "one");
        QVERIFY(QDir(workspace + "/made").removeRecursively());
        const auto ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QVERIFY(QFile::exists(workspace + "/made/new.txt"));
        QCOMPARE(run(plan, false, workspace).progress.reused, 2);
    }
    // Here as well: Git ignores the link, so only the record of the finished steps knows it.
    void aLinkTheSetupMadeHereCounts() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: ln -sfn scripts made\n"
                        "    - run: cd made && true\n");
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        // The link gives the folder a second name, so the commands are read anew once.
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 2);
        QVERIFY(QFile::remove(f.worktree + "/made") &&
                QFile::link(".faifocode", f.worktree + "/made"));
        const auto moved = buildPlan(local(f));
        QVERIFY2(moved.ok(), qPrintable(moved.error));
        QCOMPARE(localState(moved).completed, 0);
        QCOMPARE(run(moved).progress.reused, 0);
    }
    // The machine that runs a step says where its folders are, whatever an earlier step made: a
    // link made there does not lead a word out, whatever the word is to its program.
    void aStepStaysInTheWorktreeWhereItRuns_data() {
        QTest::addColumn<QByteArray>("command");
        QTest::newRow("cd") << QByteArray("cd made && echo x > new.txt");
        QTest::newRow("argument") << QByteArray("cp lock.txt made");
        QTest::newRow("below an argument") << QByteArray("cp lock.txt made/copy.txt");
        QTest::newRow("written") << QByteArray("echo x > made/new.txt");
        QTest::newRow("not there yet") << QByteArray("mkdir -p made/child/sub");
        QTest::newRow("written below") << QByteArray("echo x > made/child/new.txt");
    }
    void aStepStaysInTheWorktreeWhereItRuns() {
        QFETCH(QByteArray, command);
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: ln -sfn \"$TARGET\" made\n"
                        "    - run: " +
                        command + "\n");
        const auto outside = f.root + "/other";
        QVERIFY(QDir().mkpath(outside));
        qputenv("TARGET", outside.toUtf8());
        const auto there = run(buildPlan(remote(f)), false, copyOf(f, "one"));
        const auto here = run(buildPlan(local(f)));
        qunsetenv("TARGET");
        for (const auto& ran : {here, there}) {
            QCOMPARE(ran.code, 90);
            QCOMPARE(ran.progress.outcome, QStringLiteral("directory"));
            QCOMPARE(ran.progress.detail, QStringLiteral("made"));
        }
        QVERIFY(QDir(outside).isEmpty());
    }

    // macOS finds one Makefile under two names; the approval names the one that is there.
    void aMakefileIsNamedAsItsFolderListsIt() {
        const Fixture f("version: 1\nsetup:\n  steps:\n    - run: make\n");
        QVERIFY(write(f.worktree + "/Makefile", "all:\n\t@echo made >> runs.txt\n"));
        const auto plan = buildPlan(remote(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        QCOMPARE(plan.files.size(), 1);
        QCOMPARE(plan.files.constFirst().path, QStringLiteral("Makefile"));
        QCOMPARE(plan.unsent, (QStringList{"GNUmakefile", "makefile"}));
        // One that make would prefer, left in the workspace, is not used.
        const auto workspace = copyOf(f, "one");
        QVERIFY(write(workspace + "/GNUmakefile", "all:\n\t@echo other >> runs.txt\n"));
        const auto ran = run(plan, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(read(workspace + "/runs.txt"), QByteArray("made\n"));
        QVERIFY(QFile::exists(workspace + "/Makefile"));
    }

    void anOutputOutsideTheWorktreeIsNone_data() {
        QTest::addColumn<bool>("file");
        QTest::newRow("folder") << false;
        QTest::newRow("file") << true;
    }
    void anOutputOutsideTheWorktreeIsNone() {
        QFETCH(bool, file);
        const Fixture f;
        const auto target = f.root + (file ? "/kept.txt" : "/kept");
        QVERIFY(write(f.root + "/kept/a.txt", "a\n") && write(f.root + "/kept.txt", "a\n"));
        const auto made = f.worktree + "/made";
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
        // A finished setup whose output now leads elsewhere does not count.
        QVERIFY(QDir(made).removeRecursively() && QFile::link(target, made));
        QCOMPARE(localState(buildPlan(local(f))).completed, 0);
        // A command names the output: a link out of the worktree is refused before anything runs.
        QCOMPARE(buildPlan(local(f)).errorCode, QStringLiteral("outside_worktree"));
        // Nor on a Runner, where only the script can tell.
        const Fixture there;
        const auto workspace = copyOf(there, "one");
        QCOMPARE(run(buildPlan(remote(there)), false, workspace).code, 0);
        QCOMPARE(run(buildPlan(remote(there)), false, workspace).progress.reused, 2);
        QVERIFY(QDir(workspace + "/made").removeRecursively() &&
                QFile::link(target, workspace + "/made"));
        auto ran = run(buildPlan(remote(there)), false, workspace);
        QCOMPARE(ran.progress.reused, 0);
        QVERIFY(QFile::exists(target));
        // Nor does a setup that leaves such a link.
        const Fixture other(
            QByteArray(configuration).replace("mkdir -p made", "ln -s \"$TARGET\" made"));
        qputenv("TARGET", target.toUtf8());
        ran = run(buildPlan(local(other)));
        qunsetenv("TARGET");
        QCOMPARE(ran.code, 90);
        QCOMPARE(ran.progress.outcome, QStringLiteral("output"));
        // The next plan is refused, as above.
        QCOMPARE(buildPlan(local(other)).errorCode, QStringLiteral("outside_worktree"));
        QCOMPARE(localState(buildPlan(local(other))).completed, 0);
    }
    // A link that stays in the worktree is an output like any other.
    void anOutputMayBeALinkInTheWorktree() {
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
        // No draft is left behind.
        QCOMPARE(QDir(state.path())
                     .entryList({".setup-state*"}, QDir::AllEntries | QDir::Hidden | QDir::System)
                     .size(),
                 4);
    }

    void aConfigurationWithOnlyABuildCanBeBuilt() {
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

    // A step can read any file, so finished setup counts only while all of them are as it left
    // them, whether or not a command names them or Git ignores them.
    void aFileNoCommandNamesIsAnInput_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QByteArray>("content"); // null removes it
        QTest::newRow("tracked, changed") << "src/module.txt" << QByteArray("two\n");
        QTest::newRow("tracked, removed") << "src/module.txt" << QByteArray();
        QTest::newRow("new") << "src/other.txt" << QByteArray("new\n");
        QTest::newRow("ignored, changed") << "kept.local" << QByteArray("two\n");
        QTest::newRow("ignored, same content") << "kept.local" << QByteArray("one\n");
        QTest::newRow("ignored, removed") << "kept.local" << QByteArray();
        QTest::newRow("ignored, new") << "src/new.local" << QByteArray("new\n");
        QTest::newRow("left by setup") << "left.local" << QByteArray("two\n");
    }
    void aFileNoCommandNamesIsAnInput() {
        QFETCH(QString, path);
        QFETCH(QByteArray, content);
        const Fixture f(
            QByteArray(configuration).replace("mkdir -p made", "mkdir -p made; leave left one"));
        const Tools tools(f);
        QVERIFY(write(f.repository + "/.git/info/exclude", "*.local\n"));
        QVERIFY(write(f.worktree + "/src/module.txt", "one\n"));
        QVERIFY(git(f.worktree, {"add", "src"}) && git(f.worktree, {"commit", "-qm", "module"}));
        QVERIFY(write(f.worktree + "/kept.local", "one\n"));
        const auto change = [&](const QString& root) {
            const auto file = root + '/' + path;
            return content.isNull() ? QFile::remove(file) : write(file, content);
        };
        const auto there = buildPlan(remote(f));
        QVERIFY2(there.ok(), qPrintable(there.error));
        const auto workspace = copyOf(f, "one");
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 2);
        QVERIFY(change(f.worktree));
        const auto plan = buildPlan(local(f));
        QVERIFY2(plan.ok(), qPrintable(plan.error));
        QCOMPARE(localState(plan).completed, 0);
        auto ran = run(plan);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 0);
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 2);
        // The same in a Runner's workspace.
        QCOMPARE(run(there, false, workspace).code, 0);
        QCOMPARE(run(there, false, workspace).progress.reused, 2);
        QVERIFY(change(workspace));
        ran = run(there, false, workspace);
        QVERIFY2(ran.code == 0, ran.output);
        QCOMPARE(ran.progress.reused, 0);
    }
    // Another commit with the same files is another input: a step can ask Git for it.
    void anotherCommitSetsUpAgain() {
        const Fixture f;
        QCOMPARE(run(buildPlan(local(f))).code, 0);
        QVERIFY(localState(buildPlan(local(f))).complete());
        QVERIFY(git(f.worktree, {"commit", "-q", "--allow-empty", "-m", "next"}));
        QCOMPARE(localState(buildPlan(local(f))).completed, 0);
        QCOMPARE(run(buildPlan(local(f))).progress.reused, 0);
    }
    // What a build adds is its own. When it changes a file that setup left, setup runs again.
    void aBuildMayAddFilesButNotChangeThoseOfSetup_data() {
        QTest::addColumn<QByteArray>("build");
        QTest::addColumn<bool>("counts");
        QTest::newRow("adds") << QByteArray("leave app x") << true;
        QTest::newRow("adds and fails") << QByteArray("leave app x; exit 3") << true;
        QTest::newRow("changes") << QByteArray("leave left x") << false;
        QTest::newRow("changes and fails") << QByteArray("leave left x; exit 3") << false;
    }
    void aBuildMayAddFilesButNotChangeThoseOfSetup() {
        QFETCH(QByteArray, build);
        QFETCH(bool, counts);
        const Fixture f("version: 1\nsetup:\n  steps:\n"
                        "    - run: leave left one\n"
                        "build:\n  steps:\n    - run: |\n        " +
                        build + '\n');
        const Tools tools(f);
        QVERIFY2(buildPlan(local(f, true)).ok(), qPrintable(buildPlan(local(f, true)).error));
        QVERIFY(write(f.repository + "/.git/info/exclude", "*.local\n"));
        const auto workspace = copyOf(f, "one");
        for (int i = 0; i < 3; ++i) {
            const int reused = i > 0 && counts ? 1 : 0;
            QCOMPARE(localState(buildPlan(local(f))).completed, reused);
            auto ran = run(buildPlan(local(f, true)));
            QVERIFY2(ran.progress.step == 2, ran.output);
            QCOMPARE(ran.progress.reused, reused);
            ran = run(buildPlan(remote(f, true)), false, workspace);
            QVERIFY2(ran.progress.step == 2, ran.output);
            QCOMPARE(ran.progress.reused, reused);
        }
    }
    // Where the files cannot all be told apart or followed, setup runs every time.
    void whatCannotBeCheckedIsSetUpAgain_data() {
        QTest::addColumn<QString>("kind");
        QTest::newRow("a link out of the worktree") << "link";
        QTest::newRow("a name of two lines") << "lines";
        QTest::newRow("a folder that cannot be read") << "folder";
    }
    void whatCannotBeCheckedIsSetUpAgain() {
        QFETCH(QString, kind);
        const Fixture f;
        QVERIFY(write(f.repository + "/.git/info/exclude", "*.local\n"));
        const auto workspace = copyOf(f, "one");
        QStringList closed;
        const auto open = qScopeGuard([&] {
            for (const auto& path : closed)
                QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });
        for (const auto& root : {f.worktree, workspace}) {
            if (kind == "link") {
                QVERIFY(QFile::link(f.root, root + "/out.local"));
            } else if (kind == "lines") {
                QVERIFY(write(root + "/a\nb.local", "x\n"));
            } else {
                QVERIFY(write(root + "/closed.local/a", "x\n"));
                closed.append(root + "/closed.local");
                QVERIFY(QFile::setPermissions(closed.constLast(), QFile::Permissions()));
                if (QDir(closed.constLast()).isReadable())
                    QSKIP("This account reads every folder.");
            }
        }
        const auto here = buildPlan(local(f));
        QVERIFY2(here.ok(), qPrintable(here.error));
        for (int i = 0; i < 2; ++i) {
            auto ran = run(here);
            QVERIFY2(ran.code == 0, ran.output);
            QCOMPARE(ran.progress.reused, 0);
            QCOMPARE(localState(buildPlan(local(f))).completed, 0);
            ran = run(buildPlan(remote(f)), false, workspace);
            QVERIFY2(ran.code == 0, ran.output);
            QCOMPARE(ran.progress.reused, 0);
        }
    }
    // The list of files is what says that nothing changed: without the one setup left, nothing
    // does.
    void theListOfFilesIsPartOfTheProgress() {
        const Fixture f;
        QVERIFY(write(f.repository + "/.git/info/exclude", "*.local\n"));
        const auto plan = buildPlan(local(f));
        const auto list = localStatePath(plan.worktree) + ".files";
        QCOMPARE(run(plan).code, 0);
        QVERIFY(localState(plan).complete());
        const auto kept = read(list);
        QVERIFY(!kept.isEmpty());
        QVERIFY(write(f.worktree + "/a.local", "x\n"));
        for (const QByteArray& other : {QByteArray(), kept + "b 1 1 1.000000000 ./b.local\n"}) {
            QVERIFY(write(list, other));
            QCOMPARE(localState(plan).completed, 0);
            QCOMPARE(run(plan).progress.reused, 0);
        }
        QVERIFY(QFile::remove(list));
        QCOMPARE(localState(plan).completed, 0);
        QCOMPARE(run(plan).progress.reused, 0);
        QCOMPARE(run(plan).progress.reused, 2);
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
        const auto texts = [](const QString& command) {
            QStringList found;
            for (const auto& word : commandWords(command))
                if (word.mark == CommandWord::Mark::Word)
                    found.append(word.text);
            return found;
        };
        QCOMPARE(texts("FOO=a.sh ./x.sh --in=b/c.txt 'd e' | sh \"f.sh\" https://x.y/z # sh g.sh"),
                 (QStringList{"a.sh", "./x.sh", "b/c.txt", "d e", "d", "e", "sh", "f.sh"}));
        QCOMPARE(texts("sh scripts/'a b'.sh c\\ d"),
                 (QStringList{"sh", "scripts/a b.sh", "scripts/a", "b.sh", "c d", "c", "d"}));
        QCOMPARE(texts("sh \"$PWD/a.sh\" $HOME/b.sh \"$X/c.sh\""),
                 (QStringList{"sh", "./a.sh", "~/b.sh"}));
        // A lone quote in a here-document does not hide what comes after it.
        QVERIFY(texts("cat <<E\ndon't\nE\nsh 'a b.sh'\n").contains("a b.sh"));
        QVERIFY(texts("X=$(sh \"a b.sh\")").contains("a b.sh"));

        const auto wordOf = [](const QString& command, const QString& text) {
            for (const auto& word : commandWords(command))
                if (word.text == text)
                    return word;
            return CommandWord{};
        };
        QVERIFY(wordOf("env A=1 /x/run y", "/x/run").command);
        QVERIFY(wordOf("true && sh -e x.sh", "x.sh").script);
        QVERIFY(wordOf(". ./x.sh", "./x.sh").script);
        QVERIFY(!wordOf("python3 -c 'y'", "y").script);
        QVERIFY(wordOf("sh -c \"sh 'a b.sh'\"", "a b.sh").script);
        QVERIFY(wordOf("sh -c ./x.sh", "./x.sh").command);
        QVERIFY(wordOf("a 2>&1 >out.txt", "out.txt").written);
        QVERIFY(wordOf("cd web && make", "web").directory);
        QVERIFY(wordOf("make -C web", "web").directory);
        QVERIFY(wordOf("npm --prefix=web ci", "web").directory);
        QVERIFY(!wordOf("./configure --prefix=web", "web").directory);
    }
};

QTEST_GUILESS_MAIN(WorktreeSetupPlanTest)
#include "WorktreeSetupPlanTest.moc"
