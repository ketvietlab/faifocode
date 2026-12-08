#include "agents/AgentToolLaunch.h"
#include "providers/CopilotAdapter.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>
#ifdef Q_OS_UNIX
#include <csignal>
#endif

using namespace faifocode::daemon;
namespace {
bool writeFile(const QString& path, const QByteArray& contents, bool executable = false) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size())
        return false;
    file.close();
    return !executable ||
           QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner);
}
QString quoted(const QString& text) {
    const auto json = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(json.mid(1, json.size() - 2));
}
QList<QJsonObject> events(const QString& path) {
    QFile file(path);
    QList<QJsonObject> result;
    if (file.open(QIODevice::ReadOnly))
        while (!file.atEnd()) {
            const auto row = QJsonDocument::fromJson(file.readLine()).object();
            if (!row.isEmpty())
                result.append(row);
        }
    return result;
}
bool exited(const QString& log) {
    for (const auto& row : events(log))
        for (const auto* key : {"pid", "child_pid"}) {
            const auto pid = row.value(key).toInteger();
#ifdef Q_OS_UNIX
            if (pid > 0 && ::kill(pid, 0) == 0)
                return false;
#else
            Q_UNUSED(pid)
#endif
        }
    return true;
}
struct Cleanup {
    CopilotAdapter& adapter;
    QString log;
    ~Cleanup() {
        adapter.stop();
        QElapsedTimer timer;
        timer.start();
        while (!exited(log) && timer.elapsed() < 3000)
            QTest::qWait(20);
        if (!exited(log))
            qCritical("Owned bounded-probe process cleanup was not confirmed.");
        const auto evidence = qEnvironmentVariable("KETPLUS_BOUNDED_TEST_EVENTS");
        if (!evidence.isEmpty() && !QFile::copy(log, evidence))
            qWarning("Could not preserve the process-only probe evidence.");
    }
};
QJsonObject call(CopilotAdapter& adapter, const QJsonObject& params) {
    auto result = std::make_shared<QJsonObject>();
    auto done = std::make_shared<bool>(false);
    adapter.call("turn/start", params,
                 [result, done](const QJsonObject& value, const QString& error) {
                     *result = error.isEmpty() ? value : QJsonObject{{"probe_error", error}};
                     *done = true;
                 });
    QElapsedTimer timer;
    timer.start();
    while (!*done && timer.elapsed() < 135000)
        QTest::qWait(10);
    return *done ? *result : QJsonObject{{"probe_error", "Request timed out; do not retry."}};
}
} // namespace

class CopilotBoundedRefreshTest final : public QObject {
    Q_OBJECT
  private slots:
    void realHistoryAndMcpReplacementWithoutRecall() {
        const auto mode = qEnvironmentVariable("KETPLUS_COPILOT_BOUNDED_REFRESH");
        if (mode != "D-3" && mode != "control")
            QSKIP("Requires explicit quota authorization or a no-model control opt-in.");
#ifndef Q_OS_UNIX
        QSKIP("This bounded owned-process observer requires Unix.");
#endif
        const auto binary = qEnvironmentVariable("KETPLUS_COPILOT_TEST_BINARY");
        QVERIFY(QFileInfo(binary).isExecutable());
        const auto python = QStandardPaths::findExecutable("python3");
        QVERIFY(!python.isEmpty());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto root = QFileInfo(directory.path()).canonicalFilePath();
        const auto work = root + "/work";
        const auto log = root + "/processes.jsonl";
        QVERIFY(QDir().mkpath(work));
        const auto config = root + "/launch.json";
        QVERIFY(writeFile(
            config,
            QJsonDocument(
                QJsonObject{{"executable", binary},
                            {"work", work},
                            {"log", log},
                            {"mode", mode},
                            {"provider", "copilot"},
                            {"ledger", qEnvironmentVariable("KETPLUS_BOUNDED_TEST_LEDGER")},
                            {"head", qEnvironmentVariable("KETPLUS_BOUNDED_TEST_HEAD")},
                            {"owner", qEnvironmentVariableIntValue("KETPLUS_BOUNDED_TEST_OWNER")}})
                .toJson()));
        const auto wrapper = root + "/copilot-bounded";
        const auto fixture = QString::fromUtf8(FAIFOCODE_ACP_LIVE_FIXTURE);
        QVERIFY(writeFile(wrapper,
                          QString("#!%1\nimport os,sys\nos.execv(%2,[%2,%3,%4,*sys.argv[1:]])\n")
                              .arg(python, quoted(python), quoted(fixture), quoted(config))
                              .toUtf8(),
                          true));
        CopilotAdapter adapter(wrapper);
        Cleanup cleanup{adapter, log};
        int nativeRequests = 0;
        connect(&adapter, &ProviderAdapter::requestReceived, &adapter,
                [&](const QJsonValue& id, const QString&, const QJsonObject&) {
                    ++nativeRequests;
                    adapter.respond(id, {{"outcome", QJsonObject{{"outcome", "cancelled"}}}});
                });
        int completed = 0;
        bool failed = false;
        connect(&adapter, &ProviderAdapter::canonicalEvent, &adapter,
                [&](const QString&, const QString& type, const QJsonObject& payload) {
                    if (type == "turn.completed") {
                        ++completed;
                        failed |= payload.value("status") == "failed";
                    }
                    if (type == "runtime.error")
                        failed = true;
                });
        auto setup = [&](const QString& epoch, const QString& resume = QString{}) {
            auto server = agent_tools::acpServer({python, "synthetic-socket", "synthetic-read",
                                                  "synthetic-mutation-" + epoch, epoch});
            server.insert("args", QJsonArray{QString::fromUtf8(FAIFOCODE_CODEX_LIVE_FIXTURE),
                                             "--worker-log", log});
            return QJsonObject{
                {"sessionId", "t3-bounded-owner"},
                {"managedTransportEpoch", epoch},
                {"resume", resume},
                {"cwd", work},
                {"model", "default"},
                {"permission", "read-only"},
                {"agentMcpServer", server},
                {"prompt", "Reply exactly T3_BOUNDED_COPILOT_ALPHA. Do not use tools."}};
        };
        const auto first = call(adapter, setup("one"));
        QVERIFY2(!first.contains("probe_error"), qPrintable(first.value("probe_error").toString()));
        QCOMPARE(first.value("managedTransportEpoch"), "one");
        const auto id = first.value("thread").toObject().value("id").toString();
        QVERIFY(!id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(completed > 0 || failed, 120000);
        QVERIFY2(!failed, "Provider/control failed; no automatic retry is permitted.");
        auto observed = events(log);
        int forwarded = 0;
        bool ready = false;
        for (const auto& row : observed) {
            QVERIFY(row.value("event") != "unexpected_tool");
            QVERIFY(row.value("event") != "provider_tool_call");
            forwarded += row.value("event") == "model_request_forwarded";
            if (row.value("event") == "prompt_barrier")
                ready = row.value("mcp_ready").toBool() && row.value("cheap_model_ack").toBool();
        }
        QVERIFY2(ready, "Actual MCP/model control failed before any model delivery.");
        QCOMPARE(nativeRequests, 0);
        if (mode == "control") {
            QCOMPARE(forwarded, 0);
            adapter.stop();
            QTRY_VERIFY(exited(log));
            qInfo("Copilot actual adapter: MCP discovery and session-local Auto ACK; zero model "
                  "turns.");
            return;
        }
        QCOMPARE(forwarded, 1);
        const auto second = call(adapter, setup("two", id));
        QVERIFY2(!second.contains("probe_error"),
                 qPrintable(second.value("probe_error").toString()));
        QCOMPARE(second.value("managedTransportEpoch"), "two");
        QCOMPARE(second.value("thread").toObject().value("id"), id);
        QTRY_VERIFY_WITH_TIMEOUT(completed > 1 || failed, 20000);
        QVERIFY(!failed);
        bool history = false, newTools = false, oldGone = false;
        forwarded = 0;
        for (const auto& row : events(log)) {
            QVERIFY(row.value("event") != "unexpected_tool");
            QVERIFY(row.value("event") != "provider_tool_call");
            forwarded += row.value("event") == "model_request_forwarded";
            history |= row.value("event") == "history_marker" &&
                       row.value("kind") == "agent_message_chunk";
            newTools |= row.value("event") == "tools_list" && row.value("epoch") == "two";
            oldGone |= row.value("event") == "provider" && row.value("epoch") == "two" &&
                       row.value("prior_mcp_alive").toInt() == 0;
        }
        QCOMPARE(forwarded, 1);
        QVERIFY(history);
        QVERIFY(newTools);
        QVERIFY(oldGone);
        QCOMPARE(nativeRequests, 0);
        QVERIFY(adapter.releaseSessionTransport("t3-bounded-owner"));
        adapter.stop();
        QTRY_VERIFY(exited(log));
        qInfo("D-3/D-6 Copilot: one Auto turn; same-ID replay before any recall; "
              "MCP epoch changed and old processes exited. The refresh prompt was intercepted.");
    }
};
QTEST_GUILESS_MAIN(CopilotBoundedRefreshTest)
#include "CopilotBoundedRefreshTest.moc"
