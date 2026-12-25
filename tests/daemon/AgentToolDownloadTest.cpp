// The failure table of docs/decisions/2026-12-25-agent-tool-downloads.md, and the rules around it.
#include "AgentToolFixtures.h"

#include "providers/downloads/ToolArchive.h"
#include "providers/downloads/ToolFetch.h"
#include "providers/downloads/ToolInstall.h"
#include "providers/downloads/ToolManager.h"
#include "providers/downloads/ToolVerify.h"

#include <QSignalSpy>
#include <QSslSocket>
#include <QtTest>

#if !defined(Q_OS_WIN)
#include <sys/resource.h>

#include <csignal>
#endif

using namespace faifocode::daemon::downloads;
using namespace agent_tool_fixtures;

namespace {

const QString claude = QStringLiteral("claude");

class AgentToolDownloadTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> directory_;
    std::unique_ptr<Server> server_;

    ToolManager::Options options(const QByteArray& list) const {
        ToolManager::Options options;
        options.root = directory_->filePath(QStringLiteral("agent-tools"));
        options.list = parsed(list);
        options.pollMs = 20;
        options.networkRetryMs = 60 * 1000;
        return options;
    }
    static std::unique_ptr<ToolManager> make(ToolManager::Options options) {
        auto manager = std::make_unique<ToolManager>(std::move(options));
        manager->start();
        return manager;
    }
    static QString state(const ToolManager& manager) { return manager.status(claude).state; }
    static bool settled(const ToolManager& manager) {
        const ToolStatus status = manager.status(claude);
        return !status.updating && status.state != QStringLiteral("downloading") &&
               status.state != QStringLiteral("installing");
    }
    static CopyUse acquire(ToolManager& manager) {
        CopyUse result;
        bool answered = false;
        manager.acquire(claude, [&](const CopyUse& use) {
            result = use;
            answered = true;
        });
        if (!QTest::qWaitFor([&] { return answered; }, 20000))
            result.outcome = {Failure::Io, QStringLiteral("no answer")};
        return result;
    }
    static void installAndWait(ToolManager& manager) {
        QVERIFY(manager.install(claude).ok());
        QTRY_VERIFY_WITH_TIMEOUT(settled(manager), 20000);
    }

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        server_ = std::make_unique<Server>();
    }
    void cleanup() {
        server_.reset();
        directory_.reset();
    }

    void aListNeedsHttpsAndDigests() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        ToolList list;
        QString error;
        // Plain HTTP is for tests only.
        QVERIFY(!parseToolList(listJson(pair), &list, &error));
        QVERIFY(parseToolList(listJson(pair), &list, &error, true));
        for (const QByteArray key : {"sha512", "tree_sha256", "size", "url"}) {
            QByteArray broken = listJson(pair);
            broken.replace('"' + key + '"', "\"unused\"");
            QVERIFY2(!parseToolList(broken, &list, &error, true), key.constData());
        }
    }

    void aSwitchIsPerAgentAndPerSystem() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        const ToolList list = parsed(listJson(pair, {}, {QStringLiteral("macos")}));
        const QString arch = Host::current().arch;
        ToolList everywhere = list;
        auto& platforms = everywhere.agents[claude].current.platforms;
        const Package package = platforms.first();
        for (const QString system : {"macos", "linux", "windows"})
            platforms.insert(system + u'-' + arch, package);
        QVERIFY(downloadEnabled(everywhere, claude, {"macos", arch}));
        QVERIFY(!downloadEnabled(everywhere, claude, {"linux", arch}));
        QVERIFY(!downloadEnabled(everywhere, claude, {"windows", arch}));
        QVERIFY(!downloadEnabled(everywhere, "codex", {"macos", arch}));
        // No entry for the architecture: off, even where the system is on.
        QVERIFY(!downloadEnabled(everywhere, claude, {"macos", "riscv64"}));
        // The override is for development builds only.
        QVERIFY(downloadEnabled(everywhere, claude, {"linux", arch}, "codex, claude", true));
        QVERIFY(!downloadEnabled(everywhere, claude, {"linux", arch}, "claude", false));
        // The list that ships enables nothing.
        for (const AgentEntry& entry : builtInListFromSource().agents)
            QVERIFY(entry.enabledOn.isEmpty());
    }

    void theShippedListNamesOnlyTestedVersions() {
        const AgentEntry entry = builtInListFromSource().agents.value(claude);
        QFile package(QStringLiteral(FAIFOCODE_CLAUDE_SIDECAR_PACKAGE));
        QVERIFY(package.open(QIODevice::ReadOnly));
        QVERIFY(entry.current.sdk.has_value());
        // The current pair is the one the sidecar is written against.
        QCOMPARE(entry.current.sdk->version, QJsonDocument::fromJson(package.readAll())
                                                 .object()["dependencies"]
                                                 .toObject()["@anthropic-ai/claude-agent-sdk"]
                                                 .toString());
        QList<Release> releases{entry.current};
        releases.append(entry.alsoSupported);
        QFile compatibility(QStringLiteral(FAIFOCODE_COMPATIBILITY_MANIFEST));
        QVERIFY(compatibility.open(QIODevice::ReadOnly));
        const QJsonArray tested = QJsonDocument::fromJson(compatibility.readAll())
                                      .object()["providers"]
                                      .toObject()["claude"]
                                      .toObject()["tested"]
                                      .toArray();
        for (const Release& release : std::as_const(releases))
            QVERIFY2(tested.contains(release.sdk->version), qPrintable(release.sdk->version));
    }

    void aConsentedInstallRunsFromTheVerifiedCopy() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair)));
        QCOMPARE(state(*manager), "not_installed");
        QSignalSpy changes(manager.get(), &ToolManager::changed);
        installAndWait(*manager);
        QCOMPARE(state(*manager), "ready");
        QCOMPARE(manager->status(claude).version, "2.0.0");
        QVERIFY(!changes.isEmpty());
        const CopyUse use = acquire(*manager);
        QVERIFY2(use.outcome.ok(), qPrintable(use.outcome.message));
        QVERIFY(QFileInfo(use.executable).isExecutable());
        QVERIFY(QFileInfo::exists(use.directory +
                                  "/node_modules/@anthropic-ai/claude-agent-sdk/sdk.mjs"));
        QCOMPARE(manager->status(claude).toJson().value("percent").toInt(), 0);
    }

    // Upgrade from a release that carried Claude: nothing is fetched until someone agrees.
    void withoutConsentNothingIsDownloaded() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair)));
        const CopyUse use = acquire(*manager);
        QCOMPARE(use.outcome.failure, Failure::NoConsent);
        QVERIFY(use.outcome.message.contains("faifoctl tools install claude"));
        QVERIFY(server_->requests.isEmpty());
    }

    void aLostNetworkKeepsThePartialFileAndResumes() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        server_->cutAfter = 100;
        auto manager = make(options(listJson(pair)));
        installAndWait(*manager);
        QCOMPARE(state(*manager), "waiting_for_network");
        QCOMPARE(manager->status(claude).failure, "network");
        QCOMPARE(acquire(*manager).outcome.failure, Failure::None);
        QVERIFY(server_->requests.contains("/sdk-0.3.0.tgz 100"));
        QCOMPARE(state(*manager), "ready");
    }

    void theEngineRetriesByItselfOnceTheNetworkIsBack() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        server_->cutAfter = 100;
        auto quick = options(listJson(pair));
        quick.networkRetryMs = 50;
        auto manager = make(std::move(quick));
        QVERIFY(manager->install(claude).ok());
        QTRY_COMPARE_WITH_TIMEOUT(state(*manager), QStringLiteral("ready"), 20000);
    }

    // The digest check: without it this file would be unpacked and run.
    void aWrongDigestIsDeletedAndNotFetchedAgain() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        QByteArray changed = server_->files.value("/platform-0.3.0.tgz");
        changed[changed.size() / 2] = char(changed.at(changed.size() / 2) ^ 1);
        server_->files.insert("/platform-0.3.0.tgz", changed);
        auto manager = make(options(listJson(pair)));
        installAndWait(*manager);
        QCOMPARE(state(*manager), "failed");
        QCOMPARE(manager->status(claude).failure, "mismatch");
        const QDir staging(manager->store().stagingPath());
        QVERIFY(!staging.exists(
            QString::fromLatin1(hex(pair.platformArchive, QCryptographicHash::Sha512).left(32)) +
            ".part"));
        const qsizetype requests = server_->requests.size();
        QCOMPARE(acquire(*manager).outcome.failure, Failure::Mismatch);
        auto again = make(options(listJson(pair)));
        QCOMPARE(state(*again), "failed");
        QCOMPARE(server_->requests.size(), requests);
    }

    void aServerThatLostTheFileIsReported() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        server_->files.remove("/sdk-0.3.0.tgz");
        auto manager = make(options(listJson(pair)));
        installAndWait(*manager);
        QCOMPARE(manager->status(claude).failure, "file_gone");
    }

    void tooLittleSpaceStopsBeforeTheDownload() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto small = options(listJson(pair));
        small.freeSpace = [](const QString&) { return qint64(1000); };
        auto manager = make(std::move(small));
        installAndWait(*manager);
        QCOMPARE(manager->status(claude).failure, "disk_space");
        QVERIFY(server_->requests.isEmpty());
    }

    // The lock between processes: without it both would download.
    void twoProcessesInstallingDownloadOnce() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        server_->stall = true;
        auto first = make(options(listJson(pair)));
        auto second = make(options(listJson(pair)));
        QVERIFY(first->install(claude).ok());
        QTRY_COMPARE(server_->requests.size(), 1);
        QVERIFY(second->install(claude).ok());
        QTest::qWait(200);
        QCOMPARE(server_->requests.size(), 1);
        QCOMPARE(state(*second), "downloading");
        server_->release();
        QTRY_COMPARE_WITH_TIMEOUT(state(*first), QStringLiteral("ready"), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(settled(*second), 20000);
        QCOMPARE(second->status(claude).version, "2.0.0");
        QCOMPARE(server_->requests.size(), 2); // one for each file
    }

    void quittingDuringTheDownloadLeavesNoHalfCopy() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        server_->stall = true;
        {
            auto manager = make(options(listJson(next, {old})));
            QTRY_VERIFY(server_->requests.size() >= 3);
        }
        server_->release();
        auto manager = make(options(listJson(next, {old})));
        QCOMPARE(manager->store().state(claude).current.version, "2.0.0");
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).version, QStringLiteral("2.1.0"), 20000);
    }

    // The switch: a copy is moved into place first and state.json replaced afterwards. A quit
    // between the two leaves the old copy named and runnable.
    void quittingBeforeTheSwitchKeepsTheOldCopy() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        auto hold = options(listJson(next, {old}));
        std::atomic_bool held{false};
        hold.held = [&held] { return held.load(); };
        QString root = hold.root;
        {
            auto manager = make(std::move(hold));
            // Held as soon as the new copy is in place, before state.json names it.
            QTimer watch;
            connect(&watch, &QTimer::timeout, this, [&] {
                if (QFileInfo::exists(root + "/claude/0.3.1-" + Host::current().platform()))
                    held = true;
            });
            watch.start(0);
            ToolStore store(root);
            QTRY_VERIFY_WITH_TIMEOUT(held || store.state(claude).current.version == "2.1.0", 20000);
        }
        ToolStore store(root);
        const Copy current = store.state(claude).current;
        QVERIFY(current.version == "2.0.0" || current.version == "2.1.0");
        QVERIFY(QFileInfo::exists(store.absolute(current) + "/node_modules/@anthropic-ai"));
    }

    // state.json still names the old copy while a complete new one already sits beside it.
    void anUnnamedCopyIsNeverUsedAndIsCleanedUp() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        ToolStore store(directory_->filePath("agent-tools"));
        const QString orphan = store.root() + "/claude/0.3.1-" + Host::current().platform();
        QVERIFY(QDir().mkpath(orphan + "/node_modules"));
        auto manager = make(options(listJson(old)));
        QCOMPARE(manager->status(claude).version, "2.0.0");
        QVERIFY(!QFileInfo::exists(orphan));
    }

    void aListedOlderPairRunsWhileTheNewOneDownloads() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        server_->stall = true;
        auto manager = make(options(listJson(next, {old})));
        const CopyUse use = acquire(*manager);
        QCOMPARE(use.version, "2.0.0");
        const ToolStatus status = manager->status(claude);
        QCOMPARE(status.state, "ready");
        QVERIFY(status.updating);
        server_->release();
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).version, QStringLiteral("2.1.0"), 20000);
        // The copy a turn runs on stays until it is released.
        QVERIFY(QFileInfo::exists(use.executable));
    }

    void offlineTheListedOlderPairKeepsRunning() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        const QByteArray list = listJson(next, {old});
        server_->files.clear();
        server_->cutAfter = 1;
        auto offline = options(list);
        offline.list.agents[claude].current.sdk->url = "http://127.0.0.1:1/sdk.tgz";
        auto manager = make(std::move(offline));
        QTRY_VERIFY_WITH_TIMEOUT(settled(*manager), 20000);
        QCOMPARE(acquire(*manager).version, "2.0.0");
    }

    void aPairTheListDoesNotNameNeverRuns() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        auto gone = options(listJson(next));
        gone.list.agents[claude].current.sdk->url = "http://127.0.0.1:1/sdk.tgz";
        auto manager = make(std::move(gone));
        QTRY_VERIFY_WITH_TIMEOUT(settled(*manager), 20000);
        QVERIFY(manager->status(claude).version.isEmpty());
        QCOMPARE(state(*manager), "waiting_for_network");
        QCOMPARE(acquire(*manager).outcome.failure, Failure::Network);
    }

    void aTurnWaitsOnlySoLongForASlowDownload() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        server_->stall = true;
        auto slow = options(listJson(pair));
        slow.turnWaitMs = 200;
        auto manager = make(std::move(slow));
        QVERIFY(manager->install(claude).ok());
        QCOMPARE(acquire(*manager).outcome.failure, Failure::Network);
        // The download goes on.
        server_->release();
        QTRY_COMPARE_WITH_TIMEOUT(state(*manager), QStringLiteral("ready"), 20000);
    }

    void aMissingNodeOffersNoDownload() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto without = options(listJson(pair));
        without.missingRequirement = [](const QString&) {
            return QStringLiteral("Claude needs Node 22 or later");
        };
        auto manager = make(std::move(without));
        QCOMPARE(manager->status(claude).failure, "node_required");
        QCOMPARE(manager->install(claude).failure, Failure::Node);
        QVERIFY(server_->requests.isEmpty());
    }

    void aFileChangedAfterInstallationIsInstalledAgain() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair)));
        installAndWait(*manager);
        const CopyUse first = acquire(*manager);
        QFile sdk(first.directory + "/node_modules/@anthropic-ai/claude-agent-sdk/sdk.mjs");
        QVERIFY(sdk.open(QIODevice::Append));
        sdk.write("// changed\n");
        sdk.close();
        const CopyUse second = acquire(*manager);
        QVERIFY2(second.outcome.ok(), qPrintable(second.outcome.message));
        // The changed copy is left to whoever still runs it, and a new one is used.
        QVERIFY(second.directory != first.directory);
    }

    void aProgramThatDisappearedIsInstalledAgain() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair)));
        installAndWait(*manager);
        QVERIFY(QFile::remove(acquire(*manager).executable));
        const CopyUse use = acquire(*manager);
        QVERIFY2(use.outcome.ok(), qPrintable(use.outcome.message));
        QVERIFY(QFileInfo::exists(use.executable));
    }

    void aBadNewVersionIsNotSwitchedTo() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        const Pair bad = makePair(*server_, "2.1.0", "0.3.1", "9.9.9");
        auto manager = make(options(listJson(bad, {old})));
        QTRY_VERIFY_WITH_TIMEOUT(settled(*manager), 20000);
        QCOMPARE(manager->status(claude).version, "2.0.0");
        QCOMPARE(manager->status(claude).failure, "version");
        QCOMPARE(acquire(*manager).version, "2.0.0");
        // A copy reaches its version's folder whole or not at all: a refused one never does.
        const QDir copies(directory_->filePath(QStringLiteral("agent-tools/claude")));
        QCOMPARE(copies.entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);
    }

#if !defined(Q_OS_WIN)
    void aBlockedProgramAndANoExecFolderSayWhy() {
        QTemporaryDir work;
        const QString path = work.filePath("tool");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("\x7f not a program");
        file.close();
        const auto environment = QProcessEnvironment::systemEnvironment();
        QCOMPARE(runVersion(path, "1", environment).failure, Failure::Blocked);
        const Outcome noexec =
            runVersion(path, "1", environment, [](const QString&) { return true; });
        QCOMPARE(noexec.failure, Failure::NoExec);
        QVERIFY(noexec.message.contains(work.path()));
    }
#endif

    void thePreviousVersionCanBeUsedAgainUntilTheListMovesOn() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        auto manager = make(options(listJson(next, {old})));
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).version, QStringLiteral("2.1.0"), 20000);
        QCOMPARE(manager->status(claude).previousVersion, "2.0.0");
        QVERIFY(manager->rollback(claude).ok());
        QCOMPARE(manager->status(claude).version, "2.0.0");
        const qsizetype requests = server_->requests.size();
        auto restarted = make(options(listJson(next, {old})));
        QCOMPARE(acquire(*restarted).version, "2.0.0");
        QCOMPARE(server_->requests.size(), requests);
        // A list that names another version ends the choice.
        const Pair newer = makePair(*server_, "2.2.0", "0.3.2");
        auto moved = make(options(listJson(newer, {old, next})));
        QTRY_COMPARE_WITH_TIMEOUT(moved->status(claude).version, QStringLiteral("2.2.0"), 20000);
        QVERIFY(moved->remove(claude, true).ok());
        QVERIFY(moved->status(claude).previousVersion.isEmpty());
    }

    void olderCopiesAreCleanedButNotOneInUse() {
        const Pair a = makePair(*server_, "2.0.0", "0.3.0");
        const Pair b = makePair(*server_, "2.1.0", "0.3.1");
        const Pair c = makePair(*server_, "2.2.0", "0.3.2");
        auto first = make(options(listJson(a)));
        installAndWait(*first);
        CopyUse running = acquire(*first);
        auto second = make(options(listJson(b, {a})));
        QTRY_COMPARE_WITH_TIMEOUT(second->status(claude).version, QStringLiteral("2.1.0"), 20000);
        auto third = make(options(listJson(c, {b})));
        QTRY_COMPARE_WITH_TIMEOUT(third->status(claude).version, QStringLiteral("2.2.0"), 20000);
        QVERIFY(QFileInfo::exists(running.executable));
        QCOMPARE(third->remove(claude, false).failure, Failure::Io);
        running = {};
        third->store().removeOldCopies(claude);
        QVERIFY(!QFileInfo::exists(directory_->filePath("agent-tools/claude/0.3.0-") +
                                   Host::current().platform()));
        QVERIFY(third->remove(claude, false).ok());
        QCOMPARE(state(*third), "not_installed");
        QVERIFY(!third->status(claude).consented);
    }

    void nothingIsDownloadedWhileTheEngineIsHeldForAnUpdate() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        bool held = true;
        auto update = options(listJson(pair));
        update.held = [&held] { return held; };
        auto manager = make(std::move(update));
        QVERIFY(manager->install(claude).ok());
        QTest::qWait(150);
        QCOMPARE(state(*manager), "waiting_for_update");
        QVERIFY(server_->requests.isEmpty());
        held = false;
        QTRY_COMPARE_WITH_TIMEOUT(state(*manager), QStringLiteral("ready"), 20000);
    }

    // A held switch is resumed by one owner: the copy already in place is the one switched to.
    void aSwitchHeldForAnUpdateInstallsOnce() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        auto hold = options(listJson(next, {old}));
        const QString copies = hold.root + "/claude/";
        const QString copy = "0.3.1-" + Host::current().platform();
        bool released = false;
        bool held = false;
        hold.held = [&] {
            const bool now = !released && QFileInfo::exists(copies + copy);
            held = held || now;
            return now;
        };
        auto manager = make(std::move(hold));
        QTRY_VERIFY_WITH_TIMEOUT(held, 20000);
        QTest::qWait(100);
        QCOMPARE(manager->status(claude).version, "2.0.0");
        released = true;
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).version, QStringLiteral("2.1.0"), 20000);
        QTest::qWait(100);
        QCOMPARE(manager->store().state(claude).current.directory, "claude/" + copy);
        QCOMPARE(QDir(copies).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 2);
    }

    // The worker that unpacks still writes: the lock stays with it and its copy goes too.
    void removingWhileACopyUnpacksLeavesNothing() {
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair)));
        Outcome removed{Failure::Io, {}};
        bool asked = false;
        bool lockedAfter = false;
        connect(manager.get(), &ToolManager::changed, this, [&] {
            if (asked || state(*manager) != QStringLiteral("installing"))
                return;
            asked = true;
            // Queued ahead of the worker's answer, after the worker started.
            QTimer::singleShot(0, this, [&] {
                removed = manager->remove(claude, false);
                lockedAfter = !manager->store().tryLock(claude);
            });
        });
        QVERIFY(manager->install(claude).ok());
        QTRY_VERIFY_WITH_TIMEOUT(removed.ok(), 20000);
        QVERIFY(lockedAfter);
        QTRY_VERIFY_WITH_TIMEOUT(manager->store().tryLock(claude), 20000);
        QVERIFY(QDir(manager->store().root() + "/claude")
                    .entryList(QDir::Dirs | QDir::NoDotAndDotDot)
                    .isEmpty());
        QCOMPARE(state(*manager), "not_installed");
    }

    // The engine restarts an idle sidecar when the mark changes.
    void aSwitchBetweenReadyCopiesChangesTheMark() {
        const Pair old = makePair(*server_, "2.0.0", "0.3.0");
        const Pair next = makePair(*server_, "2.1.0", "0.3.1");
        {
            auto manager = make(options(listJson(old)));
            installAndWait(*manager);
        }
        auto manager = make(options(listJson(next, {old})));
        QCOMPARE(state(*manager), "ready");
        const QString before = manager->status(claude).mark();
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).version, QStringLiteral("2.1.0"), 20000);
        QCOMPARE(state(*manager), "ready");
        const QString updated = manager->status(claude).mark();
        QVERIFY(updated != before);
        QVERIFY(manager->rollback(claude).ok());
        QCOMPARE(state(*manager), "ready");
        QCOMPARE(manager->status(claude).mark(), before);
    }

#if !defined(Q_OS_WIN)
    // A full disk, stood in for by a file size limit: the write fails part way.
    void aDownloadThatCannotBeWrittenLeavesNoPartialFile() {
        server_->files.insert("/big", QByteArray(1 << 20, 'x'));
        const QString part = directory_->filePath(QStringLiteral("big.part"));
        ToolFetch fetch;
        QSignalSpy finished(&fetch, &ToolFetch::finished);
        const auto previous = std::signal(SIGXFSZ, SIG_IGN);
        rlimit limit{};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &limit), 0);
        const rlimit small{4096, limit.rlim_max};
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &small), 0);
        fetch.start(QUrl(server_->url("/big")), part, 1 << 20);
        const bool answered = QTest::qWaitFor([&] { return !finished.isEmpty(); }, 20000);
        setrlimit(RLIMIT_FSIZE, &limit);
        std::signal(SIGXFSZ, previous);
        QVERIFY(answered);
        QVERIFY(!finished.first().first().value<Outcome>().ok());
        QVERIFY(!QFileInfo::exists(part));
    }
#endif

    void theProxyOfTheEnvironmentIsUsedAndNamed() {
        qputenv("HTTPS_PROXY", "http://proxy.invalid:3128");
        qputenv("NO_PROXY", ".internal.example");
        QCOMPARE(proxyFor(QUrl("https://registry.npmjs.org/x")).hostName(), "proxy.invalid");
        QCOMPARE(proxyFor(QUrl("https://a.internal.example/x")).type(), QNetworkProxy::NoProxy);
        QCOMPARE(proxyFor(QUrl("http://127.0.0.1:80/x")).type(), QNetworkProxy::NoProxy);
        Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto proxied = options(listJson(pair));
        proxied.list.agents[claude].current.sdk->url = "http://files.invalid/sdk.tgz";
        auto manager = make(std::move(proxied));
        installAndWait(*manager);
        QVERIFY(manager->status(claude).message.contains("proxy.invalid:3128"));
        qunsetenv("HTTPS_PROXY");
        qunsetenv("NO_PROXY");
    }

    void anArchiveCannotWriteOrLinkOutsideItsFolder_data() {
        QTest::addColumn<QList<Entry>>("entries");
        QTest::newRow("parent") << QList<Entry>{{"package/../../escape", "x"}};
        QTest::newRow("absolute") << QList<Entry>{{"/tmp/escape", "x"}};
        QTest::newRow("backslash") << QList<Entry>{{"package/..\\escape", "x"}};
        QTest::newRow("trailing dot") << QList<Entry>{{"package/a./b", "x"}};
        QTest::newRow("link out") << QList<Entry>{{"package/l", {}, '2', "../.."}};
        QTest::newRow("link absolute") << QList<Entry>{{"package/l", {}, '2', "/etc"}};
        QTest::newRow("through a link") << QList<Entry>{
            {"package/d/f", "x"}, {"package/l", {}, '2', "d"}, {"package/l/g", "x"}};
        QTest::newRow("chain of links")
            << QList<Entry>{{"package/d/e", {}, '2', ".."}, {"package/up", {}, '2', "d/e/.."}};
        QTest::newRow("hard link")
            << QList<Entry>{{"package/a", "x"}, {"package/b", {}, '1', "package/a"}};
        QTest::newRow("device") << QList<Entry>{{"package/n", {}, '3'}};
        QTest::newRow("twice") << QList<Entry>{{"package/a", "x"}, {"package/a", "y"}};
        QTest::newRow("too large") << QList<Entry>{{"package/a", QByteArray(5000, 'x')}};
    }
    void anArchiveCannotWriteOrLinkOutsideItsFolder() {
        QFETCH(QList<Entry>, entries);
        QFile archive(directory_->filePath("a.tgz"));
        QVERIFY(archive.open(QIODevice::WriteOnly));
        archive.write(tarGz(entries));
        archive.close();
        ExtractOptions options;
        options.stripComponents = 1;
        options.maximumBytes = 4096;
        QString error;
        QVERIFY(!extractTarGz(archive.fileName(), directory_->filePath("out/in"), options, &error));
        QVERIFY(!QFileInfo::exists(directory_->filePath("escape")));
        QVERIFY(!QFileInfo::exists(directory_->filePath("out/escape")));
    }

    void aCutArchiveIsRefused() {
        const QByteArray whole = tarGz({{"package/a", QByteArray(3000, 'x')}});
        QFile archive(directory_->filePath("a.tgz"));
        QVERIFY(archive.open(QIODevice::WriteOnly));
        archive.write(whole.left(whole.size() / 2));
        archive.close();
        ExtractOptions options;
        options.maximumBytes = 1 << 20;
        QString error;
        QVERIFY(!extractTarGz(archive.fileName(), directory_->filePath("out"), options, &error));
    }

#if defined(Q_OS_MACOS)
    // Gatekeeper marks nothing the engine downloads: the signer check is FaifoCode's own.
    void nativeCodeNeedsAListedSignerOrAPin() {
        QTemporaryDir root;
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), root.filePath("native")));
        Package package;
        package.signers = {"Q6L2SF6YDW"};
        package.executable = "native";
        QString error;
        QVERIFY(!signaturesAccepted(root.path(), package, &error));
        package.pinnedFiles = {{"native", {}}};
        QVERIFY(signaturesAccepted(root.path(), package, &error));
    }
#endif

    // Last: the TLS backend of a process cannot be chosen again.
    void anEngineWithoutTlsSaysSo() {
        if (!QSslSocket::setActiveBackend(QStringLiteral("cert-only")))
            QSKIP("this Qt has no backend without TLS to switch to");
        QVERIFY(!QSslSocket::supportsSsl());
        const Pair pair = makePair(*server_, "2.0.0", "0.3.0");
        auto manager = make(options(listJson(pair).replace("http://", "https://")));
        installAndWait(*manager);
        QCOMPARE(manager->status(claude).failure, "network");
        QVERIFY(manager->status(claude).message.contains(QStringLiteral("TLS is unavailable")));
        QVERIFY(server_->requests.isEmpty());
    }

  private:
    static ToolList builtInListFromSource() {
        QFile file(QStringLiteral(FAIFOCODE_AGENT_TOOL_LIST));
        ToolList list;
        QString error;
        if (!file.open(QIODevice::ReadOnly) || !parseToolList(file.readAll(), &list, &error))
            qFatal("the shipped list does not parse: %s", qPrintable(error));
        return list;
    }
};

} // namespace

QTEST_GUILESS_MAIN(AgentToolDownloadTest)
#include "AgentToolDownloadTest.moc"
