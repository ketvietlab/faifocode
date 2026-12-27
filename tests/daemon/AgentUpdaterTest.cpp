#include "providers/updates/AgentUpdater.h"
#include "TestSymlink.h"
#include "providers/updates/AgentUpdatePlan.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QtTest>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace faifocode::daemon::agent_updates;

namespace {

bool writeFile(const QString& path, const QByteArray& content, const bool executable = false) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return false;
    file.close();
    return !executable ||
           file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QByteArray packageJson(const QString& name, const QString& version,
                       const QString& claudeCode = {}) {
    QJsonObject package{{"name", name}, {"version", version}};
    if (!claudeCode.isEmpty())
        package.insert("claudeCodeVersion", claudeCode);
    return QJsonDocument(package).toJson();
}

// A folder as the updater leaves it: runtime.json names the version it was made for.
bool writeCopy(const QString& path, const QString& version) {
    return writeFile(path + "/index.mjs", "export {};\n") &&
           writeFile(path + "/runtime.json",
                     QJsonDocument(stagingSidecarRuntime(version)).toJson());
}

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

// Answers each command from `answer` after the event loop turns, as a process would.
struct FakeRunner final {
    QList<AgentUpdater::Command> commands;
    std::function<AgentUpdater::Result(const AgentUpdater::Command&)> answer;

    AgentUpdater::Runner runner() {
        return [this](const AgentUpdater::Command& command, AgentUpdater::Done done) {
            commands.append(command);
            const AgentUpdater::Result result = answer(command);
            QTimer::singleShot(0, [done = std::move(done), result] { done(result); });
        };
    }
};

AgentUpdater::Result output(const QString& text, const int exitCode = 0) {
    return {true, exitCode, text};
}

// Keeps the entry itself from being removed, as another program holding it open does on Windows
// and a folder without write access does elsewhere.
class HeldEntry final {
  public:
    explicit HeldEntry(const QString& path) {
#ifdef Q_OS_WIN
        handle_ = CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
#else
        folder_ = QFileInfo(path).path();
        permissions_ = QFile::permissions(folder_);
        held_ =
            geteuid() != 0 && QFile::setPermissions(folder_, QFile::ReadOwner | QFile::ExeOwner);
#endif
    }
    ~HeldEntry() {
#ifdef Q_OS_WIN
        if (holds())
            CloseHandle(handle_);
#else
        if (held_)
            QFile::setPermissions(folder_, permissions_);
#endif
    }
    HeldEntry(const HeldEntry&) = delete;
    HeldEntry& operator=(const HeldEntry&) = delete;
#ifdef Q_OS_WIN
    [[nodiscard]] bool holds() const { return handle_ != INVALID_HANDLE_VALUE; }

  private:
    HANDLE handle_{INVALID_HANDLE_VALUE};
#else
    [[nodiscard]] bool holds() const { return held_; }

  private:
    QString folder_;
    QFile::Permissions permissions_;
    bool held_{false};
#endif
};

} // namespace

class AgentUpdaterTest final : public QObject {
    Q_OBJECT

  private slots:
    void cleanup() { setUpdatedSidecarRoot({}); }

    void anEnvironmentVariableTurnsUpdatesOff() {
        QProcessEnvironment environment;
        QCOMPARE(enabled(environment), compiledIn());
        environment.insert("FAIFOCODE_DISABLE_AGENT_UPDATES", "0");
        QCOMPARE(enabled(environment), compiledIn());
        environment.insert("FAIFOCODE_DISABLE_AGENT_UPDATES", "1");
        QVERIFY(!enabled(environment));
    }

    void theInstallerIsReadFromTheResolvedPath() {
#if defined(Q_OS_WIN)
        QSKIP("npm and Homebrew installs are not updated on Windows");
#else
        const InstallMethod npm = installMethod(
            "/home/me/.nvm/versions/node/v24/lib/node_modules/@openai/codex/bin/codex.js",
            "@openai/codex");
        QCOMPARE(npm.kind, InstallMethod::Kind::NpmGlobal);
        QCOMPARE(npm.prefix, QString("/home/me/.nvm/versions/node/v24"));
        QCOMPARE(
            installMethod("/usr/lib/node_modules/@github/copilot/index.js", "@openai/codex").kind,
            InstallMethod::Kind::Unknown);

        const InstallMethod formula =
            installMethod("/opt/homebrew/Cellar/copilot-cli/1.2.0/bin/copilot", "@github/copilot");
        QCOMPARE(formula.kind, InstallMethod::Kind::HomebrewFormula);
        QCOMPARE(formula.name, QString("copilot-cli"));
        QCOMPARE(formula.prefix, QString("/opt/homebrew"));

        const InstallMethod cask = installMethod(
            "/opt/homebrew/Caskroom/codex/0.160.0/codex-aarch64-apple-darwin", "@openai/codex");
        QCOMPARE(cask.kind, InstallMethod::Kind::HomebrewCask);
        QCOMPARE(cask.name, QString("codex"));

        QCOMPARE(installMethod("/home/me/.local/share/cursor-agent/versions/1/agent", {}).kind,
                 InstallMethod::Kind::Unknown);
        QCOMPARE(installMethod({}, "@openai/codex").kind, InstallMethod::Kind::Unknown);
#endif
    }

    void aResolvedCliUpdatesOnlyWhenAPathComesBack() {
        QString found;
        FakeRunner fake;
        fake.answer = [](const AgentUpdater::Command&) { return output("ok"); };
        AgentUpdater::Options options;
        options.clis.append({"cursor", {}, {}, {"update"}, [&](auto done) {
                                 QTimer::singleShot(0, [&, done] { done(found); });
                             }});
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        updater.runPass();
        QVERIFY(finished.wait(5000));
        QVERIFY(fake.commands.isEmpty());

        found = "/somewhere/cursor-agent";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 1);
        QCOMPARE(fake.commands.at(0).program, found);
        QCOMPARE(fake.commands.at(0).arguments, QStringList{"update"});
    }

    void versionsCompareByNumber() {
        QCOMPARE(compareVersions("0.160.0", "0.154.0"), 1);
        QCOMPARE(compareVersions("0.99.0", "0.100.0"), -1);
        QCOMPARE(compareVersions("1.0", "1.0.0"), 0);
        QCOMPARE(compareVersions("1.0.0-beta.1", "1.0.0"), -1);
        QCOMPARE(compareVersions("1.0.0", "1.0.0-beta.1"), 1);
        QCOMPARE(compareVersions("1.0.0+build.5", "1.0.0"), 0);
        QCOMPARE(compareVersions("2026.10.02", "2026.09.18"), 1);
        QCOMPARE(parsedVersion("npm notice something\n0.160.0\n"), QString("0.160.0"));
        QCOMPARE(parsedVersion("'0.3.400'\n"), QString("0.3.400"));
        QCOMPARE(parsedVersion("npm error 404 Not Found"), QString());
    }

    void anNpmCliIsReinstalledAtTheNewestVersion() {
#if defined(Q_OS_WIN)
        QSKIP("npm installs are not updated on Windows");
#else
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString prefix = QFileInfo(directory.path()).canonicalFilePath();
        const QString package = prefix + "/lib/node_modules/@openai/codex";
        QVERIFY(writeFile(package + "/package.json", packageJson("@openai/codex", "0.150.0")));
        QVERIFY(writeFile(package + "/bin/codex.js", "#!/usr/bin/env node\n", true));
        QVERIFY(writeFile(prefix + "/bin/npm", "#!/bin/sh\n", true));
        QVERIFY(QFile::link(package + "/bin/codex.js", prefix + "/bin/codex"));

        QString newest = "0.160.0";
        bool busy = false;
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            return command.arguments.value(0) == "view" ? output(newest + "\n") : output("ok");
        };
        AgentUpdater::Options options;
        options.clis.append(
            {"codex", "@openai/codex", [&] { return QString(prefix + "/bin/codex"); }});
        options.busy = [&] { return busy; };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 2);
        QCOMPARE(fake.commands.at(0).program, prefix + "/bin/npm");
        QCOMPARE(fake.commands.at(0).arguments, QStringList({"view", "@openai/codex", "version"}));
        QCOMPARE(fake.commands.at(1).arguments,
                 QStringList({"install", "--global", "--prefix", prefix, "@openai/codex@0.160.0"}));
        // npm's own Node comes first, as a terminal using that prefix would find it.
        QVERIFY(fake.commands.at(1).environment.value("PATH").startsWith(prefix + "/bin"));

        // Already current: only the lookup runs.
        fake.commands.clear();
        newest = "0.150.0";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 1);

        // A running turn holds the install back.
        fake.commands.clear();
        newest = "0.170.0";
        busy = true;
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 1);
        QCOMPARE(fake.commands.at(0).arguments.value(0), QString("view"));
#endif
    }

    void aBusyPassIsRetriedSooner() {
        bool busy = true;
        FakeRunner fake;
        fake.answer = [](const AgentUpdater::Command&) { return output("ok"); };
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString agent = directory.filePath("agent");
        QVERIFY(writeFile(agent, "#!/bin/sh\n", true));
        AgentUpdater::Options options;
        options.clis.append({"cursor", {}, [&] { return agent; }, {"update"}});
        options.busy = [&] { return busy; };
        options.runner = fake.runner();
        options.firstDelayMs = 10;
        options.busyRetryMs = 50;
        options.intervalMs = 60 * 60 * 1000;
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        updater.start();
        QVERIFY(finished.wait(5000));
        QVERIFY(fake.commands.isEmpty());
        busy = false;
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 1);
        QCOMPARE(fake.commands.at(0).program, agent);
        QCOMPARE(fake.commands.at(0).arguments, QStringList({"update"}));
    }

    void aMissingCliOrNpmRunsNothing() {
        FakeRunner fake;
        fake.answer = [](const AgentUpdater::Command&) { return output("1.0.0"); };
        AgentUpdater::Options options;
        options.clis.append({"codex", "@openai/codex", [] { return QString(); }});
        options.bundledSidecar = [] { return QString("/nowhere/claude-sidecar/index.mjs"); };
        options.sidecarRoot = QDir::tempPath() + "/kp-au-unused";
        options.findTool = [](const QString&) { return QString(); };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QVERIFY(fake.commands.isEmpty());
        QVERIFY(!QFileInfo::exists(options.sidecarRoot));
    }

    void theSidecarIsUpdatedInACopyOfTheBundle() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/app/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "import './input.mjs';\n"));
        QVERIFY(writeFile(bundled + "/input.mjs", "export {};\n"));
        QVERIFY(
            writeFile(bundled + "/package.json", packageJson("faifocode-claude-sidecar", "0.1.0")));
        QVERIFY(writeFile(bundled + "/package-lock.json", "{}\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"0.3.322"})"));
        QVERIFY(writeFile(bundled + "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                          packageJson("@anthropic-ai/claude-agent-sdk", "0.3.322")));
        const QString npm = base + "/tools/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/state/agent-updates/claude-sidecar";
        setUpdatedSidecarRoot(root);

        QString newest = "0.3.400";
        QString installs = newest;
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            if (command.arguments.value(0) == "view")
                return output(newest + "\n");
            // npm installs the SDK into the copy it runs in.
            writeFile(command.workingDirectory +
                          "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                      packageJson("@anthropic-ai/claude-agent-sdk", installs, "2.5.0"));
            return output("added 3 packages");
        };
        int updates = 0;
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.sidecarUpdated = [&] { ++updates; };
        options.findTool = [&](const QString& name) { return name == "npm" ? npm : QString(); };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), QString());
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 2);
        QCOMPARE(fake.commands.at(1).arguments,
                 QStringList({"install", "--omit=dev", "--save-exact",
                              "@anthropic-ai/claude-agent-sdk@0.3.400"}));
        QCOMPARE(fake.commands.at(1).workingDirectory, root + "/0.3.400.partial");
        QCOMPARE(updates, 1);
        QCOMPARE(readText(root + "/current"), QString("0.3.400"));
        QVERIFY(!QFileInfo::exists(root + "/0.3.400.partial"));
        QVERIFY(!QFileInfo::exists(root + "/0.3.400/runtime.json.partial"));
        QCOMPARE(readText(root + "/0.3.400/input.mjs"), QString("export {};"));
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), root + "/0.3.400/index.mjs");
        QCOMPARE(sidecarSdkVersion(root + "/0.3.400"), QString("0.3.400"));
        // The bundle itself is never touched.
        QCOMPARE(sidecarSdkVersion(bundled), QString("0.3.322"));

        // The copy is current: the next pass only looks.
        fake.commands.clear();
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 1);

        // npm installing something else leaves the current copy in place.
        fake.commands.clear();
        newest = "0.3.500";
        installs = "0.3.499";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(fake.commands.size(), 2);
        QCOMPARE(updates, 1);
        QCOMPARE(readText(root + "/current"), QString("0.3.400"));
        QVERIFY(!QFileInfo::exists(root + "/0.3.500.partial"));
        QVERIFY(!QFileInfo::exists(root + "/0.3.500"));

        // A newer app ships other sidecar files: the copy made from the old ones is not used.
        QVERIFY(writeFile(bundled + "/index.mjs", "import './input.mjs'; // v2\n"));
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), QString());
        // Nor is a copy whose SDK the bundle has caught up with.
        QVERIFY(writeFile(bundled + "/index.mjs", "import './input.mjs';\n"));
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), root + "/0.3.400/index.mjs");
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"0.3.400"})"));
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), QString());
        // Nothing is used without a root: staging and production daemons never set one.
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"0.3.322"})"));
        setUpdatedSidecarRoot({});
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), QString());
    }

    void aPackageWithoutTheSdkGetsNoneAndUsesNoDownloadedCopy() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"name":"faifocode-claude-sidecar"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/updates";
        setUpdatedSidecarRoot(root);
        // What an earlier build with the SDK had downloaded.
        QVERIFY(writeFile(root + "/current", "1.0.0\n"));
        QVERIFY(writeFile(root + "/1.0.0/index.mjs", "export {};\n"));
        QVERIFY(
            writeFile(root + "/1.0.0/runtime.json",
                      QJsonDocument(updatedSidecarRuntime(root + "/1.0.0", sidecarSource(bundled)))
                          .toJson()));
        QVERIFY(writeFile(root + "/1.0.0/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                          packageJson("@anthropic-ai/claude-agent-sdk", "1.0.0")));
        FakeRunner fake;
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString& name) { return name == "npm" ? npm : QString(); };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        updater.runPass();
        QVERIFY(finished.count() == 1 || finished.wait(5000));
        QCOMPARE(fake.commands.size(), 0);
        QCOMPARE(updatedSidecarEntry(bundled + "/index.mjs"), QString());
        setUpdatedSidecarRoot({});
    }

    void onlyTheCurrentAndPreviousSidecarsAreKept() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"1.0.0"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/updates";
        setUpdatedSidecarRoot(root);
        QString newest;
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            if (command.arguments.value(0) == "view")
                return output(newest);
            writeFile(command.workingDirectory +
                          "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                      packageJson("@anthropic-ai/claude-agent-sdk", newest));
            return output("ok");
        };
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString&) { return npm; };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        const QString kept = base + "/linked-from-a-copy";
        QVERIFY(writeFile(kept + "/keep.txt", "keep"));
        for (const QString& version : {"1.1.0", "1.2.0", "1.3.0"}) {
            newest = version;
            updater.runPass();
            QVERIFY(finished.wait(5000));
            QCOMPARE(readText(root + "/current"), version);
            // npm may link packages; pruning this copy later must not reach through them.
            if (version == "1.1.0")
                QCOMPARE(faifocode::test::createFolderLink(kept, root + "/1.1.0/node_modules/link"),
                         QString());
        }
        QCOMPARE(QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot),
                 QStringList({"1.2.0", "1.3.0"}));
        QCOMPARE(readText(kept + "/keep.txt"), QString("keep"));
    }

    // A staging folder that is a link and cannot be removed must not be filled: the copies
    // would replace files where it leads.
    void aStagingLinkThatCannotBeRemovedStopsTheUpdate() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"1.0.0"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString outside = base + "/outside";
        QVERIFY(writeFile(outside + "/index.mjs", "keep"));
        const QString root = base + "/updates";
        const QString staging = root + "/1.1.0.partial";
        QVERIFY(QDir().mkpath(root));
        QCOMPARE(faifocode::test::createFolderLink(outside, staging), QString());
        setUpdatedSidecarRoot(root);
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            if (command.arguments.value(0) == "view")
                return output("1.1.0");
            writeFile(command.workingDirectory +
                          "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                      packageJson("@anthropic-ai/claude-agent-sdk", "1.1.0"));
            return output("ok");
        };
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString&) { return npm; };
        options.runner = fake.runner();
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        {
            const HeldEntry held(staging);
            if (!held.holds())
                QSKIP("This account can remove the link whatever holds it.");
            updater.runPass();
            QVERIFY(finished.wait(5000));
        }
        QCOMPARE(readText(outside + "/index.mjs"), QString("keep"));
        QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                 QStringList({"index.mjs"}));
        QCOMPARE(fake.commands.size(), 1);
        QCOMPARE(readText(root + "/current"), QString());

        // Once it can be removed the update goes through.
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(readText(root + "/current"), QString("1.1.0"));
        QCOMPARE(readText(outside + "/index.mjs"), QString("keep"));
    }

    // The running sidecar loads its SDK's files long after it started, so its copy is never
    // removed; an idle one moves to the current copy, and a busy one waits for the next pass.
    void theRunningSidecarsCopyStaysUntilItMovesToTheCurrentOne() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"1.0.0"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/updates";
        setUpdatedSidecarRoot(root);
        QString newest;
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            if (command.arguments.value(0) == "view")
                return output(newest);
            writeFile(command.workingDirectory +
                          "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                      packageJson("@anthropic-ai/claude-agent-sdk", newest));
            return output("ok");
        };
        // The sidecar, as ClaudeAdapter runs it: from a copy, restarted only when it agrees.
        QString running;
        bool turnRuns = false;
        bool workInSidecar = false;
        int restarts = 0;
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString&) { return npm; };
        options.runner = fake.runner();
        options.busyRetryMs = 60 * 60 * 1000;
        options.busy = [&] { return turnRuns; };
        options.runningSidecar = [&] { return running; };
        options.restartSidecar = [&] {
            if (workInSidecar)
                return false;
            ++restarts;
            running.clear(); // The next call starts the current copy.
            return true;
        };
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        const auto update = [&](const QString& version) {
            newest = version;
            updater.runPass();
            return finished.wait(5000) && readText(root + "/current") == version;
        };
        const auto copies = [&] { return QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot); };

        // Started from the bundle, the idle sidecar moves to the first copy.
        running = bundled + "/index.mjs";
        QVERIFY(update("1.1.0"));
        QCOMPARE(restarts, 1);
        running = root + "/1.1.0/index.mjs";

        // A background task keeps it on 1.1.0 through two updates: that copy stays.
        workInSidecar = true;
        QVERIFY(update("1.2.0"));
        QVERIFY(update("1.3.0"));
        QCOMPARE(restarts, 1);
        QCOMPARE(copies(), QStringList({"1.1.0", "1.2.0", "1.3.0"}));

        // While a turn runs nothing restarts, and the pass is retried sooner.
        workInSidecar = false;
        turnRuns = true;
        newest = "1.3.0";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(restarts, 1);
        // Once idle, the next pass moves it to the current copy before looking for updates.
        turnRuns = false;
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(restarts, 2);
        running = root + "/1.3.0/index.mjs";
        // The next update moves it again and removes the copies nobody runs.
        QVERIFY(update("1.4.0"));
        QCOMPARE(restarts, 3);
        running = root + "/1.4.0/index.mjs";
        QCOMPARE(copies(), QStringList({"1.3.0", "1.4.0"}));
    }

    // An engine that always has a turn running still removes old copies: right after an install,
    // and on a later pass that installs nothing.
    void oldCopiesGoWhileTurnsKeepRunning() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"1.0.0"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/updates";
        setUpdatedSidecarRoot(root);
        QString newest;
        int installs = 0;
        FakeRunner fake;
        fake.answer = [&](const AgentUpdater::Command& command) {
            if (command.arguments.value(0) == "view")
                return output(newest);
            ++installs;
            writeFile(command.workingDirectory +
                          "/node_modules/@anthropic-ai/claude-agent-sdk/package.json",
                      packageJson("@anthropic-ai/claude-agent-sdk", newest));
            return output("ok");
        };
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString&) { return npm; };
        options.runner = fake.runner();
        options.busy = [] { return true; };
        QString running = bundled + "/index.mjs";
        options.runningSidecar = [&] { return running; };
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        const auto copies = [&] { return QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot); };
        for (const QString& version : {"1.8.0", "1.9.0", "1.10.0"}) {
            newest = version;
            updater.runPass();
            QVERIFY(finished.wait(5000));
            QCOMPARE(readText(root + "/current"), version);
        }
        QCOMPARE(copies(), QStringList({"1.10.0", "1.9.0"}));

        // What earlier builds left behind goes on a pass that finds nothing newer, except the copy
        // the sidecar still runs from.
        for (const QString& version : {"1.5.0", "1.6.0", "1.7.0"})
            QVERIFY(writeCopy(root + "/" + version, version));
        running = root + "/1.6.0/index.mjs";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(copies(), QStringList({"1.10.0", "1.6.0", "1.9.0"}));
        // Once it runs from another copy, the next pass removes that one too.
        running = root + "/1.10.0/index.mjs";
        updater.runPass();
        QVERIFY(finished.wait(5000));
        QCOMPARE(copies(), QStringList({"1.10.0", "1.9.0"}));
        QCOMPARE(installs, 3);
        QCOMPARE(readText(root + "/current"), QString("1.10.0"));
    }

    void onlyCopiesNobodyNeedsAreListed() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/updates";
        for (const QString& version : {"1.0.0", "1.1.0", "1.2.0", "1.3.0", "1.4.0"})
            QVERIFY(writeCopy(root + "/" + version, version));
        for (const QString& version : {"1.1.0", "1.5.0-beta.1"})
            QVERIFY(writeCopy(root + "/" + version + ".partial", version));
        // A person's folders: without runtime.json, copied from a copy, or of something else.
        for (const QString& name : {"1.0.5", "1.0.0-notes", "1.2.5-mine.partial", "notes", "1"})
            QVERIFY(writeFile(root + "/" + name + "/index.mjs", "export {};\n"));
        QVERIFY(writeCopy(root + "/1.0.0-backup", "1.0.0"));
        QVERIFY(writeCopy(root + "/1.3.0-backup", "1.3.0"));
        QVERIFY(writeCopy(root + "/1.0.0-backup.partial", "1.0.0"));
        QVERIFY(
            writeFile(root + "/1.0.7/runtime.json", R"({"name":"other","sdkVersion":"1.0.7"})"));
        QVERIFY(writeFile(root + "/0.9.0", "a file"));
        QVERIFY(writeFile(base + "/outside/index.mjs", "keep"));
        QCOMPARE(faifocode::test::createFolderLink(base + "/outside", root + "/0.8.0"), QString());
        QCOMPARE(faifocode::test::createFolderLink(base + "/outside", root + "/0.8.0.partial"),
                 QString());
        const auto listed = [&](const QString& running = {}) {
            QStringList names = unneededSidecarCopies(root, running);
            names.sort();
            return names;
        };

        // Without a readable `current` that names a copy, nothing is known to be old.
        QCOMPARE(listed(), QStringList());
        QVERIFY(QDir().mkpath(root + "/current"));
        QCOMPARE(listed(), QStringList());
        QVERIFY(QDir().rmdir(root + "/current"));
        for (const QByteArray& content :
             {"", "../1.3.0\n", "9.9.9\n", "0.8.0\n", "0.9.0\n", "1.0.5\n", "1.3.0-backup\n"}) {
            QVERIFY(writeFile(root + "/current", content));
            QCOMPARE(listed(), QStringList());
        }

        // 1.4.0 is newer than the current copy: npm took it back, and it was the previous one.
        QVERIFY(writeFile(root + "/current", "1.3.0\n"));
        const QStringList old{"1.0.0", "1.1.0", "1.1.0.partial", "1.5.0-beta.1.partial"};
        QCOMPARE(listed(), old);
        QCOMPARE(listed(base + "/outside/index.mjs"), old);
        QCOMPARE(listed(root + "/1.0.0/index.mjs"), old.mid(1));
        // The daemon's folder may be reached through a link, and the sidecar named without it.
        QCOMPARE(faifocode::test::createFolderLink(root, base + "/linked"), QString());
        QCOMPARE(unneededSidecarCopies(base + "/linked", root + "/1.0.0/index.mjs").size(), 3);
        // A running sidecar that cannot be placed might be in any of them.
        QCOMPARE(listed(root + "/1.0.0/gone.mjs"), QStringList());
    }

    void aPassLeavesEverythingWhenTheCurrentCopyIsUnknown() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/updates";
        QVERIFY(writeFile(base + "/claude-sidecar/index.mjs", "export {};\n"));
        QVERIFY(writeFile(base + "/outside/keep.txt", "keep"));
        for (const QString& version : {"1.0.0", "1.1.0", "1.2.0"})
            QVERIFY(writeCopy(root + "/" + version, version));
        QVERIFY(writeFile(root + "/1.0.0/node_modules/package/index.js", "export {};\n"));
        // 1.2.0-backup sorts between the previous copy and the current one, 1.0.0-backup before
        // both.
        for (const QString& name : {"notes", "1.0.0-backup", "1.2.0-backup"})
            QVERIFY(writeFile(root + "/" + name + "/index.mjs", "export {};\n"));
        QCOMPARE(faifocode::test::createFolderLink(base + "/outside", root + "/0.9.0"), QString());
        QVERIFY(writeFile(root + "/current", "unreadable\n"));
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(base + "/claude-sidecar/index.mjs"); };
        options.sidecarRoot = root;
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        const auto entries = [&] {
            return QDir(root).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
        };
        const QStringList before = entries();
        updater.runPass();
        QVERIFY(finished.count() == 1 || finished.wait(5000));
        QCOMPARE(entries(), before);

        // With it known, only the old copy goes: not the link, the other folder or `current`.
        QVERIFY(writeFile(root + "/current", "1.2.0\n"));
        finished.clear();
        updater.runPass();
        QVERIFY(finished.count() == 1 || finished.wait(5000));
        QStringList after = before;
        after.removeAll("1.0.0");
        QCOMPARE(entries(), after);
        QCOMPARE(readText(base + "/outside/keep.txt"), QString("keep"));
        QCOMPARE(readText(root + "/current"), QString("1.2.0"));
    }

    // The removal runs later than the listing, on another thread.
    void aFolderReplacedAfterItWasListedStays() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString root = base + "/updates";
        QVERIFY(writeFile(base + "/claude-sidecar/index.mjs", "export {};\n"));
        const QString module = "/node_modules/package/index.js";
        for (const QString& version : {"0.8.0", "0.9.0", "1.0.0", "1.1.0", "1.2.0"}) {
            QVERIFY(writeCopy(root + "/" + version, version));
            QVERIFY(writeFile(root + "/" + version + module, "export {};\n"));
        }
        QVERIFY(writeFile(root + "/current", "1.2.0\n"));
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(base + "/claude-sidecar/index.mjs"); };
        options.sidecarRoot = root;
        int listings = 0;
        options.runningSidecar = [&] {
            ++listings;
            return QString();
        };
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);

        // The pool's only thread is taken, so the removal waits.
        auto* pool = QThreadPool::globalInstance();
        const int threads = pool->maxThreadCount();
        QVERIFY(pool->waitForDone(5000));
        pool->setMaxThreadCount(1);
        QSemaphore gate;
        const auto restore = qScopeGuard([&] {
            gate.release();
            pool->waitForDone();
            pool->setMaxThreadCount(threads);
        });
        pool->start([&] { gate.acquire(); });
        updater.runPass();
        QTRY_COMPARE(listings, 1);
        QCOMPARE(finished.count(), 0);

        // A copy moved elsewhere with a link in its place, and a person's folder in place of
        // another.
        QVERIFY(QDir().rename(root + "/1.0.0", base + "/moved"));
        QCOMPARE(faifocode::test::createFolderLink(base + "/moved", root + "/1.0.0"), QString());
        QVERIFY(QDir(root + "/0.9.0").removeRecursively());
        QVERIFY(writeFile(root + "/0.9.0" + module, "mine"));
        gate.release();
        QVERIFY(finished.wait(5000));

        QVERIFY(!QFileInfo::exists(root + "/0.8.0"));
        QVERIFY(QFileInfo(base + "/moved" + module).isFile());
        QVERIFY(QFileInfo(base + "/moved/runtime.json").isFile());
        QVERIFY(QFileInfo(root + "/1.0.0" + module).isFile());
        QCOMPARE(readText(root + "/0.9.0" + module), QString("mine"));
    }

    // An install cut short, by the engine quitting for example, leaves a folder a later pass knows.
    void theStagingFolderOfAnInterruptedInstallIsRemoved() {
        QTemporaryDir directory(QDir::tempPath() + "/kp-au-XXXXXX");
        QVERIFY(directory.isValid());
        const QString base = QFileInfo(directory.path()).canonicalFilePath();
        const QString bundled = base + "/claude-sidecar";
        QVERIFY(writeFile(bundled + "/index.mjs", "export {};\n"));
        QVERIFY(writeFile(bundled + "/runtime.json", R"({"sdkVersion":"1.0.0"})"));
        const QString npm = base + "/npm";
        QVERIFY(writeFile(npm, "#!/bin/sh\n", true));
        const QString root = base + "/updates";
        AgentUpdater::Options options;
        options.bundledSidecar = [&] { return QString(bundled + "/index.mjs"); };
        options.sidecarRoot = root;
        options.findTool = [&](const QString&) { return npm; };
        bool installing = false;
        options.runner = [&](const AgentUpdater::Command& command, AgentUpdater::Done done) {
            if (command.arguments.value(0) == "view")
                QTimer::singleShot(0, [done = std::move(done)] { done(output("1.1.0")); });
            else
                installing = true; // npm never comes back.
        };
        {
            AgentUpdater updater(options);
            updater.runPass();
            QTRY_VERIFY(installing);
        }
        QVERIFY(QFileInfo(root + "/1.1.0.partial/index.mjs").isFile());

        QVERIFY(writeCopy(root + "/1.2.0", "1.2.0"));
        QVERIFY(writeFile(root + "/current", "1.2.0\n"));
        options.findTool = nullptr;
        AgentUpdater updater(options);
        QSignalSpy finished(&updater, &AgentUpdater::passFinished);
        updater.runPass();
        QVERIFY(finished.count() == 1 || finished.wait(5000));
        QCOMPARE(QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList({"1.2.0"}));
    }
};

QTEST_GUILESS_MAIN(AgentUpdaterTest)
#include "AgentUpdaterTest.moc"
