// Claude and the daemon protocol on top of the agent tool downloader
// (docs/decisions/2026-12-25-agent-tool-downloads.md). The downloader itself is covered by
// AgentToolDownloadTest.cpp.
#include "AgentToolFixtures.h"
#include "DaemonWireClient.h"

#include "ipc/LocalIpcServer.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/downloads/ToolManager.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QCoreApplication>
#include <QDir>
#include <QtTest>

using namespace faifocode::daemon;
using namespace faifocode::daemon::downloads;
using namespace agent_tool_fixtures;
using namespace daemon_wire;

namespace {

const QString claude = QStringLiteral("claude");

bool write(const QString& path, const QByteArray& content, const bool executable = false) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return false;
    return !executable || file.setPermissions(file.permissions() | QFileDevice::ExeOwner);
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class AgentToolClaudeTest final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> directory_;
    std::unique_ptr<Server> server_;

    std::unique_ptr<ToolManager> make(const Pair& pair) const {
        ToolManager::Options options;
        options.root = directory_->filePath(QStringLiteral("agent-tools"));
        options.list = parsed(listJson(pair));
        options.pollMs = 20;
        auto manager = std::make_unique<ToolManager>(std::move(options));
        manager->start();
        return manager;
    }

    // A sidecar that records what it was started with and then waits.
    QString recordingSidecar() const {
        const QString path = directory_->filePath(QStringLiteral("package/sidecar.sh"));
        const QByteArray script = "#!/bin/sh\nenv > \"" +
                                  directory_->filePath(QStringLiteral("environment")).toUtf8() +
                                  "\"\ncat >/dev/null\n";
        return write(path, script, true) ? path : QString();
    }

    QByteArray startedWith(ClaudeAdapter& adapter) const {
        const QString path = directory_->filePath(QStringLiteral("environment"));
        QFile::remove(path);
        adapter.call(QStringLiteral("model/list"), {}, [](const QJsonObject&, const QString&) {});
        return QTest::qWaitFor([&] { return read(path).contains("TERM=dumb"); }, 20000)
                   ? read(path)
                   : QByteArray();
    }

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        server_ = std::make_unique<Server>();
        QVERIFY(directory_->isValid());
    }

    void claudeIsNotReadyBeforeItsPairIsThere() {
        // A package without a pair of its own: only the sidecar's files.
        const QDir beside(QCoreApplication::applicationDirPath() +
                          QStringLiteral("/claude-sidecar"));
        QVERIFY2(!beside.exists(), "the test needs the folder beside it to itself");
        QVERIFY(write(beside.filePath(QStringLiteral("index.mjs")), "\n"));
        const auto cleanup = qScopeGuard([beside] { QDir(beside).removeRecursively(); });
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        ClaudeAdapter adapter{QString()};
        adapter.setDownloads(manager.get());
        const auto runtime = adapter.runtime();
        QCOMPARE(runtime.status, compat::SupportStatus::Missing);
        QVERIFY2(runtime.message.contains(QStringLiteral("not downloaded")) ||
                     runtime.message.contains(QStringLiteral("Node")),
                 qPrintable(runtime.message));
        // The SDK without its executable is not a pair either.
        QVERIFY(write(beside.filePath(QStringLiteral(
                          "node_modules/@anthropic-ai/claude-agent-sdk/package.json")),
                      "{\"version\":\"0.3.0\"}"));
        adapter.rediscoverExecutable();
        QCOMPARE(adapter.runtime().status, compat::SupportStatus::Missing);
    }

#if !defined(Q_OS_WIN)
    void theSidecarRunsWithTheDownloadedPair() {
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        QVERIFY(manager->install(claude).ok());
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).state, QStringLiteral("ready"), 20000);
        ClaudeAdapter adapter(recordingSidecar());
        adapter.setDownloads(manager.get());
        const QByteArray environment = startedWith(adapter);
        QVERIFY(environment.contains("FAIFOCODE_CLAUDE_PAIR=" +
                                     manager->selectedDirectory(claude).toUtf8()));
        QVERIFY(environment.contains("FAIFOCODE_CLAUDE_EXECUTABLE="));
        QVERIFY(environment.contains("DISABLE_UPDATES=1"));
        QCOMPARE(adapter.runtime().components.value(QStringLiteral("sdk")).toString(),
                 QStringLiteral("0.3.0"));
        adapter.stop();
    }

    // The lease keeps a copy from being removed, so nothing may keep it once nothing runs.
    void aStoppedOrCrashedSidecarGivesItsCopyBack() {
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        QVERIFY(manager->install(claude).ok());
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).state, QStringLiteral("ready"), 20000);
        const QString copy = manager->status(claude).directory;
        const auto ignore = [](const QJsonObject&, const QString&) {};

        // Stopped while the copy is still being checked.
        ClaudeAdapter stopped(recordingSidecar());
        stopped.setDownloads(manager.get());
        stopped.call(QStringLiteral("model/list"), {}, ignore);
        stopped.stop();
        QTest::qWait(1000);
        QVERIFY(!manager->store().inUse(copy));

        // Destroyed while the copy is still being checked.
        auto destroyed = std::make_unique<ClaudeAdapter>(recordingSidecar());
        destroyed->setDownloads(manager.get());
        destroyed->call(QStringLiteral("model/list"), {}, ignore);
        destroyed.reset();
        QTest::qWait(1000);
        QVERIFY(!manager->store().inUse(copy));

        // The sidecar exits by itself.
        const QString exits = directory_->filePath(QStringLiteral("package/exits.sh"));
        QVERIFY(write(exits, "#!/bin/sh\nexit 1\n", true));
        ClaudeAdapter crashed(exits);
        crashed.setDownloads(manager.get());
        bool failed = false;
        crashed.call(QStringLiteral("model/list"), {},
                     [&](const QJsonObject&, const QString& error) { failed = !error.isEmpty(); });
        QTRY_VERIFY_WITH_TIMEOUT(failed, 20000);
        QTRY_VERIFY(!manager->store().inUse(copy));
    }

    void aDownloadedPairNeedsANewEnoughNode() {
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        QVERIFY(manager->install(claude).ok());
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).state, QStringLiteral("ready"), 20000);
        const QString node = directory_->filePath(QStringLiteral("old-node"));
        QVERIFY(write(node, "#!/bin/sh\necho v20.11.0\n", true));
        const QByteArray before = qgetenv("FAIFOCODE_CLAUDE_NODE");
        qputenv("FAIFOCODE_CLAUDE_NODE", node.toUtf8());
        const auto restore = qScopeGuard([before] { qputenv("FAIFOCODE_CLAUDE_NODE", before); });
        ClaudeAdapter adapter(recordingSidecar());
        adapter.setDownloads(manager.get());
        const auto runtime = adapter.runtime();
        QCOMPARE(runtime.status, compat::SupportStatus::Missing);
        QVERIFY2(runtime.message.contains(QStringLiteral("v20.11.0")), qPrintable(runtime.message));
    }

    void thePackagesOwnPairRunsUntilOneIsDownloaded() {
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        const QString sidecar = recordingSidecar();
        QVERIFY(write(directory_->filePath(QStringLiteral(
                          "package/node_modules/@anthropic-ai/claude-agent-sdk-test/claude")),
                      "bundled"));
        ClaudeAdapter adapter(sidecar);
        adapter.setDownloads(manager.get());
        QCOMPARE(adapter.runtime().status, compat::SupportStatus::Bundled);
        const QByteArray environment = startedWith(adapter);
        QVERIFY(!environment.isEmpty());
        QVERIFY(!environment.contains("FAIFOCODE_CLAUDE_PAIR="));
        adapter.stop();
    }
#endif

    void theProtocolReportsAndInstalls() {
        auto manager = make(makePair(*server_, "2.0.0", "0.3.0"));
        LocalJournal journal(directory_->filePath(QStringLiteral("journal.sqlite3")));
        CodexAdapter codex(QStringLiteral("/nonexistent/faifocode-codex"));
        SessionHost host(&journal, &codex);
        const QByteArray token("local-test-token-with-at-least-32-bytes");
        LocalIpcServer server(&host, directory_->filePath(QStringLiteral("daemon.sock")), token);
        server.setAgentTools(manager.get());
        QVERIFY(server.listen());
        WireClient client;
        // A hello that negotiates the protocol's minor version; without it there are no features.
        client.connectTo(server.serverName());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket_.state(), QLocalSocket::ConnectedState, 1000);
        client.send(request(QStringLiteral("daemon.hello"), QStringLiteral("hello"),
                            {{QStringLiteral("token"), QString::fromUtf8(token)},
                             {QStringLiteral("client_id"), QStringLiteral("tools-test")},
                             {QStringLiteral("protocol_minor"), protocol::currentMinor}}));
        QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("hello")), 1000);
        const auto answer = [&](const QString& type, const QString& id,
                                const QJsonObject& payload) {
            client.send(request(type, id, payload));
            if (!QTest::qWaitFor([&] { return client.hasResponse(id); }, 20000))
                return QJsonObject();
            const QJsonObject result =
                client.takeResponse(id).value(QStringLiteral("payload")).toObject();
            // FaifoCode's client and faifoctl take a reply without "ok" as a refusal.
            if (!result.contains(QStringLiteral("ok")))
                return QJsonObject();
            return result;
        };
        const QJsonObject hello = client.takeResponse(QStringLiteral("hello"))
                                      .value(QStringLiteral("payload"))
                                      .toObject();
        QVERIFY(hello.value(QStringLiteral("features"))
                    .toArray()
                    .contains(QStringLiteral("agent_tools/1")));

        QJsonObject tool = answer(QStringLiteral("tools.status"), QStringLiteral("status"),
                                  {{QStringLiteral("subscribe"), true}})
                               .value(QStringLiteral("tools"))
                               .toArray()
                               .first()
                               .toObject();
        QCOMPARE(tool.value(QStringLiteral("state")).toString(), QStringLiteral("not_installed"));
        QCOMPARE(tool.value(QStringLiteral("vendor")).toString(), QStringLiteral("Test vendor"));
        QVERIFY(tool.value(QStringLiteral("total_bytes")).toInteger() > 0);

        QCOMPARE(answer(QStringLiteral("tools.install"), QStringLiteral("unknown"),
                        {{QStringLiteral("agent"), QStringLiteral("codex")}})
                     .value(QStringLiteral("error_code"))
                     .toString(),
                 QStringLiteral("unknown_tool"));
        QVERIFY(answer(QStringLiteral("tools.install"), QStringLiteral("install"),
                       {{QStringLiteral("agent"), claude}})
                    .contains(QStringLiteral("tool")));
        QTRY_COMPARE_WITH_TIMEOUT(manager->status(claude).state, QStringLiteral("ready"), 20000);
        tool = answer(QStringLiteral("tools.status"), QStringLiteral("after"), {})
                   .value(QStringLiteral("tools"))
                   .toArray()
                   .first()
                   .toObject();
        QCOMPARE(tool.value(QStringLiteral("version")).toString(), QStringLiteral("2.0.0"));
    }
};

QTEST_GUILESS_MAIN(AgentToolClaudeTest)
#include "AgentToolClaudeTest.moc"
