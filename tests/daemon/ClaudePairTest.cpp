// The Claude pair a user installs (docs/decisions/2026-12-25-claude-user-installed-pair.md):
// what the folders are found to be, what is reported, and when a turn may run. The pairs here
// are small stand-ins with their own list; the real packages are in tests/daemon/claude-real-pair.
#include "FakeClaude.h"
#ifdef FAIFOCODE_PAIR_CARD
#include "agent/AgentInstallGuide.h"
#endif
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/claude/ClaudePairGate.h"
#include "runtime/ProviderErrorCode.h"
#include "runtime/ProviderReadiness.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;
using claude::State;

namespace {

const QString platformName = QStringLiteral("test-os");
const QString current = QStringLiteral("0.3.354");
const QString earlier = QStringLiteral("0.3.322");

void writeFile(const QString& path, const QByteArray& contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    file.write(contents);
}

QString sdkFolder(const QString& folder) {
    return folder + QStringLiteral("/node_modules/@anthropic-ai/claude-agent-sdk");
}

QByteArray programBytes(const QString& version) {
    return QByteArray("program of ") + version.toLatin1();
}

// A home with `.faifocode/claude`, and a list whose digests match what install() writes.
struct Home final {
    QTemporaryDir directory;
    claude::PairList list;

    Home() {
        for (const QString& version : {current, earlier}) {
            QTemporaryDir reference;
            write(reference.path(), version);
            const QByteArray program = programBytes(version);
            claude::Pair pair{version,
                              QStringLiteral("2.1.") + version.section(QLatin1Char('.'), 2),
                              claude::treeDigest(sdkFolder(reference.path())),
                              {}};
            pair.programs.insert(
                platformName,
                {program.size(),
                 QCryptographicHash::hash(program, QCryptographicHash::Sha256).toHex()});
            list.pairs.append(pair);
        }
    }
    static void write(const QString& folder, const QString& version) {
        writeFile(sdkFolder(folder) + QStringLiteral("/package.json"),
                  QJsonDocument(QJsonObject{{QStringLiteral("version"), version}}).toJson());
        writeFile(sdkFolder(folder) + QStringLiteral("/sdk.mjs"), "export {};\n");
        writeFile(claude::programPath(folder, platformName), programBytes(version));
    }
    [[nodiscard]] QString folder(const QString& version) const {
        return claude::installRoot(directory.path()) + QLatin1Char('/') + version;
    }
    QString install(const QString& version) const {
        write(folder(version), version);
        return folder(version);
    }
    [[nodiscard]] claude::Inspection inspect() const {
        claude::DigestCache digests;
        return claude::inspect(list, directory.path(), platformName, digests);
    }
};

claude::Snapshot checked(claude::PairGate& gate, const QString& node) {
    claude::Snapshot result;
    bool done = false;
    gate.check(node, [&](const claude::Snapshot& snapshot) {
        result = snapshot;
        done = true;
    });
    [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 15'000); }();
    return result;
}

QString fakeNode(const QString& directory, const QString& version) {
    const QString path = directory + QLatin1Char('/') + fixtureName(QStringLiteral("node"));
    QDir().mkpath(directory);
    QFile script(path);
    if (!script.open(QIODevice::WriteOnly))
        return {};
    script.write("#!/usr/bin/env python3\nprint('" + version.toLatin1() + "')\n");
    return finalizeScriptFixture(script) ? path : QString();
}

compat::Runtime reported(const claude::Snapshot& snapshot) {
    compat::Runtime runtime;
    runtime.provider = QStringLiteral("claude");
    return claude::runtimeFor(runtime, snapshot);
}

QJsonObject readinessOf(const compat::Runtime& runtime) {
    ProviderReadiness readiness;
    return readiness.compose(runtime, {}, 1'800'000'000);
}

#ifdef FAIFOCODE_PAIR_CARD
// One `providers` entry as SessionHost sends it.
QJsonObject entryOf(const claude::Snapshot& snapshot, const QString& probed) {
    const compat::Runtime runtime = reported(snapshot);
    QJsonObject entry = runtime.toJson();
    ProviderReadiness readiness;
    entry.insert(QStringLiteral("readiness"),
                 readiness.compose(runtime, {probed, {}}, 1'800'000'000));
    return entry;
}
#endif

QString command(const compat::Runtime& runtime, const char* name) {
    return runtime.commands.value(QLatin1String(name)).toString();
}

// The adapter with a fake sidecar that is FaifoCode's own by its package.json.
struct Sidecar final {
    Home home;
    QTemporaryDir directory;
    QString executable;
    QString log;
    QByteArray previousNode{qgetenv("FAIFOCODE_CLAUDE_NODE")};

    Sidecar() {
        executable = directory.filePath(QStringLiteral("sidecar/") +
                                        fixtureName(QStringLiteral("fake-claude")));
        log = directory.filePath(QStringLiteral("claude.log"));
        QDir().mkpath(directory.filePath(QStringLiteral("sidecar")));
        writeFakeClaude(executable, log);
        writeFile(directory.filePath(QStringLiteral("sidecar/package.json")),
                  R"({"name":"faifocode-claude-sidecar"})");
        qputenv("FAIFOCODE_CLAUDE_NODE",
                QFile::encodeName(fakeNode(directory.filePath(QStringLiteral("node")),
                                           QStringLiteral("v22.20.0"))));
    }
    ~Sidecar() {
        previousNode.isEmpty() ? qunsetenv("FAIFOCODE_CLAUDE_NODE")
                               : qputenv("FAIFOCODE_CLAUDE_NODE", previousNode);
    }
    void use(ClaudeAdapter& adapter) const {
        adapter.setPairSource(home.list, home.directory.path(), platformName);
    }
    [[nodiscard]] QStringList lines(const QString& prefix) const {
        QFile file(log);
        QStringList found;
        if (file.open(QIODevice::ReadOnly))
            for (const QString& line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n')))
                if (line.startsWith(prefix))
                    found.append(line.mid(prefix.size()));
        return found;
    }
};

compat::Runtime statusOf(ClaudeAdapter& adapter) {
    compat::Runtime result;
    bool done = false;
    adapter.runtimeStatus([&](const compat::Runtime& runtime) {
        result = runtime;
        done = true;
    });
    [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 15'000); }();
    return result;
}

// The error text of one call; empty when it worked.
QString errorOf(ClaudeAdapter& adapter, const QString& method, const QString& session) {
    QString error;
    bool done = false;
    adapter.call(method,
                 {{QStringLiteral("sessionId"), session},
                  {QStringLiteral("threadId"), QStringLiteral("thread")},
                  {QStringLiteral("cwd"), QDir::tempPath()},
                  {QStringLiteral("prompt"), QStringLiteral("hello")}},
                 [&](const QJsonObject&, const QString& message) {
                     error = message;
                     done = true;
                 });
    [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 15'000); }();
    return error;
}

QJsonObject request(const QString& type, const QString& id, const QJsonObject& payload,
                    const QString& session = {}, const qint64 generation = -1) {
    QJsonObject result{{"protocol_version", protocol::currentVersion},
                       {"message_id", id},
                       {"message_type", type},
                       {"sent_at", protocol::timestamp()},
                       {"payload", payload}};
    if (!session.isEmpty())
        result.insert("session_id", session);
    if (generation >= 0)
        result.insert("session_generation", generation);
    return result;
}

qsizetype count(LocalJournal& journal, const QString& session, const QString& type) {
    qsizetype found = 0;
    for (const QJsonValue& event : journal.eventsAfter(session, 1, 0))
        found += event.toObject().value(QStringLiteral("event_type")).toString() == type;
    return found;
}

} // namespace

class ClaudePairTest final : public QObject {
    Q_OBJECT

  private slots:
    void theBuiltInListNamesEveryPlatform() {
        const claude::PairList list = claude::PairList::builtIn();
        QVERIFY(list.pairs.size() >= 2);
        for (const claude::Pair& pair : list.pairs) {
            QCOMPARE(pair.sdkTree.size(), 64);
            for (const char* name : {"darwin-arm64", "linux-x64", "win32-x64"}) {
                const claude::Program program = pair.programs.value(QLatin1String(name));
                QVERIFY2(program.size > 0 && program.sha256.size() == 64, name);
            }
        }
    }

    void nothingInstalled() {
        Home home;
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::Missing);
        QCOMPARE(found.folder, home.folder(current));
        claude::Snapshot snapshot{found};
        QCOMPARE(snapshot.problem(), QStringLiteral("Claude is not installed."));
        const compat::Runtime runtime = reported(snapshot);
        QCOMPARE(runtime.status, compat::SupportStatus::Missing);
        QVERIFY(command(runtime, "install_command").endsWith(current));
        QVERIFY(command(runtime, "repair_command").isEmpty());
        QVERIFY(command(runtime, "login_command").isEmpty());
        QCOMPARE(readinessOf(runtime).value(QStringLiteral("state")).toString(),
                 QStringLiteral("missing"));
    }

    void theCurrentPair() {
        Home home;
        const QString folder = home.install(current);
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::Ready);
        QCOMPARE(found.selected().folder, folder);
        const compat::Runtime runtime = reported({found});
        QCOMPARE(runtime.status, compat::SupportStatus::Supported);
        QCOMPARE(runtime.version, current);
        QCOMPARE(runtime.againstTested, QStringLiteral("same"));
        QCOMPARE(runtime.executable, claude::programPath(folder, platformName));
        QVERIFY(command(runtime, "login_command").contains(QStringLiteral("auth login")));
        QVERIFY(command(runtime, "update_command").isEmpty());
        // Signed out in their own Claude Code: readiness asks for the sign-in with that path.
        const QJsonObject readiness =
            ProviderReadiness().compose(runtime, {QStringLiteral("signed_out"), {}}, 1'800'000'000);
        QCOMPARE(readiness.value(QStringLiteral("state")).toString(), QStringLiteral("signed_out"));
        QCOMPARE(readiness.value(QStringLiteral("login_command")).toString(),
                 command(runtime, "login_command"));
#ifdef FAIFOCODE_PAIR_CARD
        // Ready: nothing holds it back, and the sign-in the card offers is the daemon's.
        const QJsonObject entry = entryOf({found}, {});
        QVERIFY(faifocode::install_guide::card(entry, {}).isEmpty());
        QCOMPARE(faifocode::install_guide::ready(entry).value(QStringLiteral("phase")).toString(),
                 QStringLiteral("ready"));
        QCOMPARE(faifocode::install_guide::unconfirmed(entry, {})
                     .value(QStringLiteral("command"))
                     .toString(),
                 command(runtime, "login_command"));
#endif
    }

    void damagedInstalls_data() {
        QTest::addColumn<QString>("damage");
        QTest::addColumn<int>("state");
        const auto row = [](const char* damage, State state) {
            QTest::newRow(damage) << QString::fromLatin1(damage) << static_cast<int>(state);
        };
        row("no program", State::Incomplete);
        row("program cut short", State::Incomplete);
        row("no sdk manifest", State::Incomplete);
        row("damaged sdk manifest", State::Incomplete);
        row("another version", State::Mismatch);
        row("changed sdk file", State::Mismatch);
        row("changed program", State::Mismatch);
    }

    void damagedInstalls() {
        QFETCH(QString, damage);
        QFETCH(int, state);
        Home home;
        const QString folder = home.install(current);
        const QString program = claude::programPath(folder, platformName);
        const QString manifest = sdkFolder(folder) + QStringLiteral("/package.json");
        if (damage == QStringLiteral("no program"))
            QVERIFY(QFile::remove(program));
        else if (damage == QStringLiteral("program cut short"))
            writeFile(program, "prog");
        else if (damage == QStringLiteral("no sdk manifest"))
            QVERIFY(QFile::remove(manifest));
        else if (damage == QStringLiteral("damaged sdk manifest"))
            writeFile(manifest, "{");
        else if (damage == QStringLiteral("another version"))
            writeFile(manifest, R"({"version":"0.3.999"})");
        else if (damage == QStringLiteral("changed sdk file"))
            writeFile(sdkFolder(folder) + QStringLiteral("/sdk.mjs"), "export default 1;\n");
        else
            writeFile(program, programBytes(current).toUpper());
        const claude::Inspection found = home.inspect();
        QCOMPARE(static_cast<int>(found.state), state);
        QVERIFY(!found.selected().isValid());
        const claude::Snapshot snapshot{found};
        QVERIFY(!snapshot.canRun());
        const compat::Runtime runtime = reported(snapshot);
        // Removing first: that also restores a missing platform package and needs no lockfile.
        // One line: Type in Terminal drops line breaks.
        QVERIFY(!command(runtime, "repair_command").contains(QLatin1Char('\n')));
        const QStringList repair = command(runtime, "repair_command").split(QStringLiteral("; "));
        QCOMPARE(repair.size(), 2);
        QVERIFY(repair.first().contains(QStringLiteral(" uninstall --prefix ")));
        QVERIFY(repair.last().contains(QStringLiteral(" install --prefix ")));
        QVERIFY(repair.last().endsWith(current));
        const QJsonObject readiness = readinessOf(runtime);
        QCOMPARE(readiness.value(QStringLiteral("state")).toString(),
                 claude::stateName(found.state));
        QCOMPARE(readiness.value(QStringLiteral("repair_command")).toString(),
                 command(runtime, "repair_command"));
        // The turn's error is one the app knows as "cannot start", not as the work failing.
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), {}, snapshot.problem()),
                 QStringLiteral("provider_unavailable"));
    }

    void anUpgradeKeepsTheListedOlderPair() {
        Home home;
        const QString folder = home.install(earlier);
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::ReadyOlder);
        QCOMPARE(found.selected().folder, folder);
        const compat::Runtime runtime = reported({found});
        QCOMPARE(runtime.status, compat::SupportStatus::Supported);
        QCOMPARE(runtime.againstTested, QStringLiteral("older"));
        QVERIFY(command(runtime, "update_command").endsWith(current));
    }

    void anUpgradeDropsAnOldPair() {
        Home home;
        home.install(QStringLiteral("0.3.100"));
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::Outdated);
        QCOMPARE(found.unusedFolders, QStringList{home.folder(QStringLiteral("0.3.100"))});
        const compat::Runtime runtime = reported({found});
        QCOMPARE(runtime.status, compat::SupportStatus::Outdated);
        QVERIFY(command(runtime, "update_command").endsWith(current));
        QVERIFY(
            providerErrorCode(QStringLiteral("claude"), {}, claude::Snapshot{found}.problem()) ==
            QStringLiteral("provider_unavailable"));
    }

    void anAppDowngradeAsksForItsOwnVersion() {
        Home home;
        home.install(QStringLiteral("0.3.400"));
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::Missing);
        QCOMPARE(found.folder, home.folder(current));
        const compat::Runtime runtime = reported({found});
        QCOMPARE(runtime.pair.value(QStringLiteral("unused_folders")).toArray().size(), 1);
        QVERIFY(command(runtime, "install_command").endsWith(current));
    }

    void aBrokenNewPairLeavesTheOlderOneRunning() {
        Home home;
        const QString broken = home.install(current);
        QVERIFY(QFile::remove(claude::programPath(broken, platformName)));
        home.install(earlier);
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::ReadyOlder);
        const compat::Runtime runtime = reported({found});
        QVERIFY(command(runtime, "update_command").contains(QStringLiteral(" uninstall ")));
        QVERIFY(command(runtime, "update_command").endsWith(current));
    }

    void aBrokenOlderPairAsksForTheCurrentOne_data() {
        QTest::addColumn<bool>("changed");
        QTest::newRow("file missing") << false;
        QTest::newRow("file changed") << true;
    }

    // Not incomplete or mismatched: those states need a repair command, and there is none here.
    void aBrokenOlderPairAsksForTheCurrentOne() {
        QFETCH(bool, changed);
        Home home;
        const QString program = claude::programPath(home.install(earlier), platformName);
        if (changed)
            writeFile(program, "changed");
        else
            QVERIFY(QFile::remove(program));
        const claude::Inspection found = home.inspect();
        QCOMPARE(found.state, State::Missing);
        const compat::Runtime runtime = reported({found});
        QVERIFY(command(runtime, "repair_command").isEmpty());
        QVERIFY(command(runtime, "install_command").endsWith(current));
        QCOMPARE(readinessOf(runtime).value(QStringLiteral("state")).toString(),
                 QStringLiteral("missing"));
    }

    void aSystemWithoutATestedPair() {
        Home home;
        claude::DigestCache digests;
        const claude::Inspection found =
            claude::inspect(home.list, home.directory.path(), QStringLiteral("other"), digests);
        QCOMPARE(found.state, State::Unsupported);
        QVERIFY(reported({found}).commands.isEmpty());
    }

#ifdef FAIFOCODE_PAIR_CARD
    void everyStateThatCannotRunHasACard_data() {
        QTest::addColumn<QString>("folders");
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("phase");
        QTest::addColumn<QString>("fix");
        const auto row = [](const char* name, const char* folders, const char* machine,
                            const char* phase, const char* fix) {
            QTest::newRow(name) << folders << machine << phase << fix;
        };
        row("nothing installed", "none", "", "install", "install_command");
        row("nothing, no npm", "none", "no npm", "node", "");
        row("file missing", "missing file", "", "damaged", "repair_command");
        row("file changed", "changed file", "", "damaged", "repair_command");
        row("damaged, no npm", "changed file", "no npm", "node", "");
        row("only a damaged older pair", "damaged older", "", "install", "install_command");
        row("only an unlisted pair", "unlisted", "", "outdated", "update_command");
        row("unlisted, no npm", "unlisted", "no npm", "node", "");
        row("no Node", "current", "no node", "node", "");
        row("old Node", "current", "old node", "node", "");
        row("signed out", "current", "signed out", "detected", "login_command");
        row("older pair signed out", "older", "signed out", "detected", "login_command");
    }

    void everyStateThatCannotRunHasACard() {
        QFETCH(QString, folders);
        QFETCH(QString, machine);
        QFETCH(QString, phase);
        QFETCH(QString, fix);
        Home home;
        if (folders == QStringLiteral("current"))
            home.install(current);
        else if (folders == QStringLiteral("older"))
            home.install(earlier);
        else if (folders == QStringLiteral("unlisted"))
            home.install(QStringLiteral("0.3.100"));
        else if (folders == QStringLiteral("missing file"))
            QVERIFY(QFile::remove(claude::programPath(home.install(current), platformName)));
        else if (folders == QStringLiteral("changed file"))
            writeFile(claude::programPath(home.install(current), platformName), "changed");
        else if (folders == QStringLiteral("damaged older"))
            writeFile(claude::programPath(home.install(earlier), platformName), "changed");
        claude::Snapshot snapshot{home.inspect()};
        snapshot.npmFound = machine != QStringLiteral("no npm");
        snapshot.nodeMissing = machine.endsWith(QStringLiteral(" node"));
        if (machine == QStringLiteral("old node"))
            snapshot.nodeFound = QStringLiteral("18.20.0");

        const QJsonObject entry =
            entryOf(snapshot, machine == QStringLiteral("signed out") ? QStringLiteral("signed_out")
                                                                      : QString());
        const QVariantMap card = faifocode::install_guide::card(entry, {});
        QCOMPARE(card.value(QStringLiteral("phase")).toString(), phase);
        // The Node step is the fix by itself: nothing can be typed until it is done.
        if (fix.isEmpty())
            return;
        const QString shown = card.value(QStringLiteral("command")).toString();
        QVERIFY(!shown.isEmpty());
        QCOMPARE(shown, entry.value(QStringLiteral("readiness")).toObject().value(fix).toString());
    }

    // No command exists there, so there is nothing for a card to offer: not even Node.
    void anUntestedSystemAsksForNothing() {
        Home home;
        claude::DigestCache digests;
        claude::Snapshot snapshot{
            claude::inspect(home.list, home.directory.path(), QStringLiteral("other"), digests)};
        snapshot.npmFound = false;
        snapshot.nodeMissing = true;
        const QJsonObject entry = entryOf(snapshot, {});
        QCOMPARE(entry.value(QStringLiteral("readiness")).toObject().value(QStringLiteral("state")),
                 QJsonValue(QStringLiteral("missing")));
        QVERIFY(faifocode::install_guide::card(entry, {}).isEmpty());
    }
#endif

    void theProgramIsReadOnce() {
        Home home;
        home.install(current);
        claude::DigestCache digests;
        QCOMPARE(claude::inspect(home.list, home.directory.path(), platformName, digests).state,
                 State::Ready);
        const int reads = digests.reads();
        QVERIFY(reads > 0);
        QCOMPARE(claude::inspect(home.list, home.directory.path(), platformName, digests).state,
                 State::Ready);
        QCOMPARE(digests.reads(), reads);
    }

    void theCommandsShown() {
        const QString install =
            claude::installCommand(QStringLiteral("/home/a b/x"), current, false);
        QCOMPARE(install, QStringLiteral("npm install --prefix '/home/a b/x' --save-exact "
                                         "--ignore-scripts --omit=peer --legacy-peer-deps "
                                         "@anthropic-ai/claude-agent-sdk@0.3.354"));
        // PowerShell refuses the `npm` script; `npm.cmd` runs in both Windows shells.
        const QString windows =
            claude::installCommand(QStringLiteral("C:/Users/a b/x"), current, true);
        QVERIFY2(windows.startsWith(QStringLiteral("npm.cmd install --prefix \"C:\\Users\\a b")),
                 qPrintable(windows));
        QCOMPARE(claude::loginCommand(QStringLiteral("C:/a b/claude.exe"), true),
                 QStringLiteral("& 'C:\\a b\\claude.exe' auth login"));
        QCOMPARE(claude::loginCommand(QStringLiteral("/a b/claude"), false),
                 QStringLiteral("'/a b/claude' auth login"));
    }

    void theSidecarNeedsNode22() {
        Home home;
        home.install(current);
        QTemporaryDir nodes;
        claude::PairGate gate;
        gate.configure(home.list, home.directory.path(), platformName);
        const claude::Snapshot old =
            checked(gate, fakeNode(nodes.filePath(QStringLiteral("old")), "v20.11.1"));
        QVERIFY(old.nodeMissing);
        QCOMPARE(old.nodeFound, QStringLiteral("20.11.1"));
        const compat::Runtime runtime = reported(old);
        QCOMPARE(runtime.pair.value(QStringLiteral("state")).toString(),
                 QStringLiteral("node_missing"));
        QCOMPARE(runtime.pair.value(QStringLiteral("node_minimum")).toString(),
                 QStringLiteral("22"));
        QCOMPARE(readinessOf(runtime).value(QStringLiteral("state")).toString(),
                 QStringLiteral("node_missing"));
        QCOMPARE(providerErrorCode(QStringLiteral("claude"), {}, old.problem()),
                 QStringLiteral("provider_unavailable"));
        QVERIFY(checked(gate, {}).nodeMissing);
        QVERIFY(checked(gate, fakeNode(nodes.filePath(QStringLiteral("new")), "v22.1.0")).canRun());
    }

    void aMachineWithoutNpm() {
        Home home;
        QTemporaryDir nodes;
        claude::PairGate gate;
        gate.configure(home.list, home.directory.path(), platformName);
        gate.setNpmLookup([] { return false; });
        const compat::Runtime runtime = reported(checked(gate, fakeNode(nodes.path(), "v22.1.0")));
        QCOMPARE(runtime.pair.value(QStringLiteral("npm_found")).toBool(true), false);
        QVERIFY(!command(runtime, "install_command").isEmpty());
        // What the app reads to ask for Node.js first: the same npm lookup as the pair's.
        QCOMPARE(readinessOf(runtime).value(QStringLiteral("node_missing")).toBool(), true);
        gate.setNpmLookup([] { return true; });
        QVERIFY(!readinessOf(reported(checked(gate, fakeNode(nodes.path(), "v22.1.0"))))
                     .contains(QStringLiteral("node_missing")));
    }

    // Without the injected lookup: the npm a person has on PATH is found. On Windows that
    // file is `npm.cmd`.
    void npmOnThePathIsFound() {
        Home home;
        QTemporaryDir nodes;
        QTemporaryDir tools;
#if defined(Q_OS_WIN)
        writeFile(tools.filePath(QStringLiteral("npm.cmd")), "@echo off\r\n");
#else
        const QString npm = tools.filePath(QStringLiteral("npm"));
        writeFile(npm, "#!/bin/sh\n");
        QVERIFY(QFile::setPermissions(npm, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
#endif
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([&path] { qputenv("PATH", path); });
        qputenv("PATH", QFile::encodeName(QDir::toNativeSeparators(tools.path())) +
                            QDir::listSeparator().toLatin1() + path);

        claude::PairGate gate;
        gate.configure(home.list, home.directory.path(), platformName);
        const compat::Runtime runtime = reported(checked(gate, fakeNode(nodes.path(), "v22.1.0")));
        QCOMPARE(runtime.pair.value(QStringLiteral("npm_found")).toBool(false), true);
    }

    void aPackageThatCarriesClaudeIsNotAsked() {
        Sidecar sidecar;
        writeFile(sidecar.directory.filePath(QStringLiteral(
                      "sidecar/node_modules/@anthropic-ai/claude-agent-sdk-test-os/claude")),
                  "bundled");
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        QCOMPARE(statusOf(adapter).pair.value(QStringLiteral("source")).toString(),
                 QStringLiteral("package"));
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QVERIFY(sidecar.lines(QStringLiteral("pair:")).isEmpty());
    }

    void installingLetsTheNextTurnRun() {
        Sidecar sidecar;
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")),
                 QStringLiteral("Claude is not installed."));
        QVERIFY(adapter.runningSidecar().isEmpty());
        QCOMPARE(statusOf(adapter).status, compat::SupportStatus::Missing);

        // No restart of anything: the next look and the next turn find it.
        const QString folder = sidecar.home.install(current);
        QCOMPARE(statusOf(adapter).status, compat::SupportStatus::Supported);
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), QStringList{folder});
        QCOMPARE(sidecar.lines(QStringLiteral("program:")),
                 QStringList{claude::programPath(folder, platformName)});
    }

    // The built-in names are not models of a Claude that is not there.
    void nothingInstalledListsNoModels() {
        Sidecar sidecar;
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        const auto listed = [&adapter](QString* error) {
            QJsonArray models;
            bool done = false;
            adapter.call(QStringLiteral("model/list"), {},
                         [&](const QJsonObject& result, const QString& message) {
                             models = result.value(QStringLiteral("data")).toArray();
                             *error = message;
                             done = true;
                         });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 15'000); }();
            return models;
        };
        const auto catalog = [&adapter](QString* error) {
            QJsonArray models;
            bool done = false;
            adapter.configurationCatalog([&](const QJsonObject& result, const QString& message) {
                models = result.value(QStringLiteral("catalog")).toArray();
                *error = message;
                done = true;
            });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(done, 15'000); }();
            return models;
        };
        QString error;
        QVERIFY(listed(&error).isEmpty());
        QCOMPARE(error, QStringLiteral("Claude is not installed."));
        QVERIFY(catalog(&error).isEmpty());
        QCOMPARE(error, QStringLiteral("Claude is not installed."));

        sidecar.home.install(current);
        QVERIFY(!listed(&error).isEmpty());
        QCOMPARE(error, QString());
        QVERIFY(!catalog(&error).isEmpty());
        QCOMPARE(error, QString());
    }

    void aChangedFolderStartsNoTurn() {
        Sidecar sidecar;
        const QString folder = sidecar.home.install(current);
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        writeFile(sdkFolder(folder) + QStringLiteral("/sdk.mjs"), "export default 2;\n");
        QVERIFY(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one"))
                    .startsWith(QStringLiteral("The Claude install differs")));
        // The running process still takes what is about its turns.
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/interrupt"), QStringLiteral("one")),
                 QString());
        QVERIFY(!adapter.runningSidecar().isEmpty());
    }

    void aReplacedFolderRestartsTheSidecar() {
        Sidecar sidecar;
        const QString older = sidecar.home.install(earlier);
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        bool idle = false;
        adapter.setReloadGate([&idle](const QString&) { return idle; });
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QVERIFY(QDir(older).removeRecursively());
        const QString newer = sidecar.home.install(current);
        // Other turns still use the process whose folder is gone: this one may not.
        QVERIFY(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one"))
                    .startsWith(QStringLiteral("Claude was installed again")));
        idle = true;
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), (QStringList{older, newer}));
    }

    void theNextTurnMovesToANewerInstall() {
        Sidecar sidecar;
        const QString older = sidecar.home.install(earlier);
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        bool idle = false;
        adapter.setReloadGate([&idle](const QString&) { return idle; });
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QSignalSpy reloaded(&adapter, &ClaudeAdapter::reloaded);
        const QString newer = sidecar.home.install(current);
        // Busy: the older folder is intact, so the turn runs on it.
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), QStringList{older});
        idle = true;
        // A status read, idle or not, restarts nothing; the next turn does.
        QCOMPARE(statusOf(adapter).version, current);
        QCOMPARE(reloaded.size(), 0);
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        QCOMPARE(reloaded.size(), 1);
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), (QStringList{older, newer}));
    }

    void theSessionThatAsksForTheReloadGetsItsTurn() {
        Sidecar sidecar;
        QTemporaryDir worktree;
        const QString older = sidecar.home.install(earlier);
        LocalJournal journal(sidecar.directory.filePath(QStringLiteral("journal.sqlite3")));
        CodexAdapter codex(QStringLiteral("/missing-codex"));
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        SessionHost host(&journal, &codex, &adapter);
        adapter.setReloadGate([&host](const QString& starting) {
            return host.mayReplaceProvider(QStringLiteral("claude"), starting);
        });
        const QString session =
            host.handleCommand(
                    request(QStringLiteral("session.start_turn"), QStringLiteral("first"),
                            {{QStringLiteral("worktree_path"), worktree.path()},
                             {QStringLiteral("prompt"), QStringLiteral("hello")},
                             {QStringLiteral("options"), QJsonObject{{QStringLiteral("provider"),
                                                                      QStringLiteral("claude")}}}}),
                    QStringLiteral("desktop-test"))
                .value(QStringLiteral("session_id"))
                .toString();
        QTRY_COMPARE_WITH_TIMEOUT(count(journal, session, QStringLiteral("turn.completed")), 1,
                                  5000);
        QVERIFY(QDir(older).removeRecursively());
        const QString newer = sidecar.home.install(current);
        host.handleCommand(request(QStringLiteral("session.start_turn"), QStringLiteral("second"),
                                   {{QStringLiteral("prompt"), QStringLiteral("again")}}, session,
                                   1),
                           QStringLiteral("desktop-test"));
        QTRY_COMPARE_WITH_TIMEOUT(count(journal, session, QStringLiteral("turn.completed")), 2,
                                  15'000);
        QCOMPARE(count(journal, session, QStringLiteral("runtime.stopped")), 0);
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), (QStringList{older, newer}));
    }

    void aRestartAfterACrashLooksAtTheFoldersAgain() {
        Sidecar sidecar;
        const QString folder = sidecar.home.install(current);
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")), QString());
        auto* process = adapter.findChild<QProcess*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(process);
        process->kill();
        QTRY_VERIFY(adapter.runningSidecar().isEmpty());

        QString error;
        bool done = false;
        adapter.call(QStringLiteral("turn/start"),
                     {{QStringLiteral("sessionId"), QStringLiteral("one")}},
                     [&](const QJsonObject&, const QString& message) {
                         error = message;
                         done = true;
                     });
        // The folders are read, and the start waits for the backoff. They change meanwhile.
        QTest::qWait(400);
        QVERIFY(!done);
        writeFile(sdkFolder(folder) + QStringLiteral("/sdk.mjs"), "export default 3;\n");
        QTRY_VERIFY_WITH_TIMEOUT(done, 15'000);
        QVERIFY(error.startsWith(QStringLiteral("The Claude install differs")));
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), QStringList{folder});
    }

    void aRetryFromARefusalWaitsForItsOwnLook() {
        Sidecar sidecar;
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        QSignalSpy reloaded(&adapter, &ClaudeAdapter::reloaded);
        QString folder;
        QString retried;
        bool done = false;
        adapter.call(QStringLiteral("turn/start"),
                     {{QStringLiteral("sessionId"), QStringLiteral("one")}},
                     [&](const QJsonObject&, const QString&) {
                         folder = sidecar.home.install(current);
                         adapter.call(QStringLiteral("turn/start"),
                                      {{QStringLiteral("sessionId"), QStringLiteral("one")}},
                                      [&](const QJsonObject&, const QString& message) {
                                          retried = message;
                                          done = true;
                                      });
                     });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15'000);
        QCOMPARE(retried, QString());
        // One start, with the install: none from the look that found nothing, to be replaced.
        QCOMPARE(reloaded.size(), 0);
        QCOMPARE(sidecar.lines(QStringLiteral("args:")).size(), 1);
        QCOMPARE(sidecar.lines(QStringLiteral("pair:")), QStringList{folder});
    }

    void stopWhileTheFoldersAreReadFailsTheTurnOnce() {
        Sidecar sidecar;
        sidecar.home.install(current);
        int answers = 0;
        {
            ClaudeAdapter adapter(sidecar.executable);
            sidecar.use(adapter);
            adapter.call(QStringLiteral("turn/start"),
                         {{QStringLiteral("sessionId"), QStringLiteral("one")}},
                         [&answers](const QJsonObject&, const QString& error) {
                             QVERIFY(!error.isEmpty());
                             ++answers;
                         });
            adapter.stop();
            QCOMPARE(answers, 1);
            QTest::qWait(500);
            QCOMPARE(answers, 1);
            QVERIFY(adapter.runningSidecar().isEmpty());
            // And it works afterwards.
            QCOMPARE(errorOf(adapter, QStringLiteral("turn/start"), QStringLiteral("one")),
                     QString());
        }
    }
    void anUpgradeFromAPackageKeepsItsConversations() {
        Sidecar sidecar;
        QTemporaryDir worktree;
        const QString bundled = sidecar.directory.filePath(
            QStringLiteral("sidecar/node_modules/@anthropic-ai/claude-agent-sdk-test-os/claude"));
        writeFile(bundled, "bundled");
        const QString path = sidecar.directory.filePath(QStringLiteral("journal.sqlite3"));
        QString session;
        {
            LocalJournal journal(path);
            CodexAdapter codex(QStringLiteral("/missing-codex"));
            ClaudeAdapter adapter(sidecar.executable);
            sidecar.use(adapter);
            SessionHost host(&journal, &codex, &adapter);
            const QJsonObject started = host.handleCommand(
                request(QStringLiteral("session.start_turn"), QStringLiteral("first"),
                        {{QStringLiteral("worktree_path"), worktree.path()},
                         {QStringLiteral("prompt"), QStringLiteral("hello")},
                         {QStringLiteral("options"),
                          QJsonObject{{QStringLiteral("provider"), QStringLiteral("claude")}}}}),
                QStringLiteral("desktop-test"));
            session = started.value(QStringLiteral("session_id")).toString();
            QTRY_COMPARE_WITH_TIMEOUT(count(journal, session, QStringLiteral("turn.completed")), 1,
                                      5000);
        }
        // The new package has no Claude in it, and the user has not installed one yet.
        QVERIFY(QFile::remove(bundled));
        LocalJournal journal(path);
        CodexAdapter codex(QStringLiteral("/missing-codex"));
        ClaudeAdapter adapter(sidecar.executable);
        sidecar.use(adapter);
        SessionHost host(&journal, &codex, &adapter);
        QCOMPARE(count(journal, session, QStringLiteral("turn.completed")), 1);
        const auto send = [&](const QString& id) {
            return host.handleCommand(request(QStringLiteral("session.start_turn"), id,
                                              {{QStringLiteral("prompt"), QStringLiteral("again")}},
                                              session, 1),
                                      QStringLiteral("desktop-test"));
        };
        send(QStringLiteral("second"));
        QTRY_VERIFY_WITH_TIMEOUT(QJsonDocument(journal.eventsAfter(session, 1, 0))
                                     .toJson()
                                     .contains("Claude is not installed."),
                                 5000);
        QCOMPARE(count(journal, session, QStringLiteral("turn.completed")), 1);

        sidecar.home.install(current);
        const QJsonObject again = send(QStringLiteral("third"));
        QVERIFY2(again.value(QStringLiteral("ok")).toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(again).toJson())));
        QTRY_COMPARE_WITH_TIMEOUT(count(journal, session, QStringLiteral("turn.completed")), 2,
                                  5000);

        // A restart for another install waits for Claude's work, not for the turn that asks.
        QVERIFY(host.mayReplaceProvider(QStringLiteral("claude"), {}));
        const QJsonObject background = host.handleCommand(
            request(QStringLiteral("session.start_turn"), QStringLiteral("fourth"),
                    {{QStringLiteral("prompt"), QStringLiteral("background")}}, session, 1),
            QStringLiteral("desktop-test"));
        QVERIFY(background.value(QStringLiteral("ok")).toBool());
        QTRY_COMPARE_WITH_TIMEOUT(count(journal, session, QStringLiteral("turn.completed")), 3,
                                  5000);
        QVERIFY(!host.mayReplaceProvider(QStringLiteral("claude"), {}));
        QVERIFY(host.mayReplaceProvider(QStringLiteral("claude"), session));
        QVERIFY(host.mayReplaceProvider(QStringLiteral("codex"), {}));
    }
};

QTEST_GUILESS_MAIN(ClaudePairTest)
#include "ClaudePairTest.moc"
