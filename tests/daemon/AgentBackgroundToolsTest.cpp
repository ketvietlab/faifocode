#include "agents/AgentInstructions.h"
#include "agents/AgentMcpServer.h"
#include "agents/AgentMutationOrigin.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

using namespace faifocode::daemon;
namespace {
QJsonObject invoke(const QString& name, const QJsonObject& arguments,
                   const agent_mcp::DaemonCall& call) {
    return agent_mcp::handleMessage(
        {{"jsonrpc", "2.0"},
         {"id", 7},
         {"method", "tools/call"},
         {"params", QJsonObject{{"name", name}, {"arguments", arguments}}}},
        call);
}
QSet<QString> listedNames(const agent_mcp::DaemonCall& call, bool mutation = true) {
    const auto response = agent_mcp::handleMessage(
        {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}, call, mutation);
    QSet<QString> names;
    for (const auto& tool : response.value("result").toObject().value("tools").toArray())
        names.insert(tool.toObject().value("name").toString());
    return names;
}
// An Engine whose handshake accepts background_task_continue (ADR 0143).
QJsonObject continuingEngine(const QString& operation, const QJsonObject&) {
    if (operation == "daemon.hello")
        return {{"ok", true}, {"managed_agent", QJsonObject{{"continue", true}}}};
    return {{"ok", true}};
}
} // namespace

class AgentBackgroundToolsTest final : public QObject {
    Q_OBJECT
  private slots:
    // ADR 0143: context and isolation are offered only by an Engine that accepts them.
    void forkAndWorktreeFollowTheHandshake() {
        const auto agentFields = [](const agent_mcp::DaemonCall& call) {
            const auto response = agent_mcp::handleMessage(
                {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}, call);
            for (const auto value : response.value("result").toObject().value("tools").toArray())
                if (value.toObject().value("name") == "background_task_start")
                    return value.toObject()
                        .value("inputSchema")
                        .toObject()
                        .value("properties")
                        .toObject()
                        .value("execution_spec")
                        .toObject()
                        .value("oneOf")
                        .toArray()[1]
                        .toObject()
                        .value("properties")
                        .toObject();
            return QJsonObject{};
        };
        const auto older = agentFields(continuingEngine);
        QVERIFY(older.contains("prompt"));
        QVERIFY(!older.contains("context"));
        QVERIFY(!older.contains("isolation"));
        const auto current = agentFields([](const QString& operation, const QJsonObject&) {
            if (operation == "daemon.hello")
                return QJsonObject{
                    {"ok", true},
                    {"managed_agent", QJsonObject{{"contexts", QJsonArray{"fresh", "fork"}},
                                                  {"isolation", QJsonArray{"none", "worktree"}},
                                                  {"continue", true}}}};
            return QJsonObject{{"ok", true}};
        });
        QCOMPARE(current.value("context").toObject().value("enum").toArray(),
                 (QJsonArray{"fresh", "fork"}));
        QCOMPARE(current.value("isolation").toObject().value("enum").toArray(),
                 (QJsonArray{"none", "worktree"}));
    }

    void readOnlyBootstrapDoesNotAdvertiseMutation() {
        const auto names = listedNames(continuingEngine, false);
        QVERIFY(!names.contains("background_task_start"));
        QVERIFY(!names.contains("background_task_continue"));
        QVERIFY(!names.contains("background_task_stop"));
        for (const auto* name :
             {"background_task_list", "background_task_get", "background_task_output"})
            QVERIFY(names.contains(name));
    }

    void allProvidersReceiveOwnerBoundSchemas() {
        const auto response = agent_mcp::handleMessage(
            {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}},
            [](const QString&, const QJsonObject&) { return QJsonObject{{"ok", true}}; });
        const auto tools = response.value("result").toObject().value("tools").toArray();
        QSet<QString> names;
        for (const auto value : tools) {
            const auto tool = value.toObject();
            const auto name = tool.value("name").toString();
            names.insert(name);
            if (!name.startsWith("background_task_"))
                continue;
            const auto schema = tool.value("inputSchema").toObject();
            QVERIFY(!schema.value("additionalProperties").toBool(true));
            const auto properties = schema.value("properties").toObject();
            for (const auto key :
                 {"owner_session_id", "owner_generation", "session_id", "agent_token"})
                QVERIFY(!properties.contains(key));
            if (name == "background_task_start") {
                QVERIFY(schema.value("required").toArray().contains("client_request_id"));
                const auto execution = properties.value("execution_spec").toObject();
                const auto variants = execution.value("oneOf").toArray();
                QCOMPARE(variants.size(), 3);
                QVERIFY(
                    properties.value("kind").toObject().value("enum").toArray().contains("github"));
                const auto github = variants[2].toObject();
                const auto fields = github.value("properties").toObject();
                QVERIFY(fields.contains("run_id"));
                QVERIFY(fields.contains("attempt"));
                QVERIFY(fields.contains("pull_request"));
                QVERIFY(fields.contains("head_commit"));
                QVERIFY(!fields.contains("host"));
                QVERIFY(!fields.contains("repository"));
                QCOMPARE(github.value("oneOf").toArray().size(), 2);
                QVERIFY(!variants[1]
                             .toObject()
                             .value("properties")
                             .toObject()
                             .contains("permissionMode"));
            }
        }
        for (const auto operation : {"start", "list", "get", "stop", "output"})
            QVERIFY(names.contains(QStringLiteral("background_task_") + operation));
        for (const auto operation : {"create", "list", "cancel"})
            QVERIFY(names.contains(QStringLiteral("schedule_") + operation));
        // Messaging and work report read/write, five managed background tools and three schedule
        // tools.
        QCOMPARE(names.size(), 15);
        QVERIFY(names.contains("work_report_read"));
        QVERIFY(!names.contains("background_task_resolve_cleanup"));
        const auto instructions = agent_messaging::toolInstructions();
        QVERIFY(instructions.contains("background_task_start"));
        // ADR 0143 §5: continue a child that holds the context; otherwise a self-contained prompt.
        QVERIFY(instructions.contains("background_task_continue"));
        QVERIFY(instructions.contains("self-contained prompt"));
        QVERIFY(instructions.contains("never predict or report a child's result"));
        QVERIFY(instructions.contains("do not poll", Qt::CaseInsensitive));
        QVERIFY(instructions.contains("delivery=inline, continue this turn"));
        QVERIFY(instructions.contains("delivery=background"));
        // CI is waited on by a job that ends with it, not by a timed look.
        QVERIFY(instructions.contains("background_task_start with kind github"));
        QVERIFY(instructions.contains("never schedule a later look at CI", Qt::CaseInsensitive));
        // A failed wait already names the job whose log to read.
        QVERIFY(instructions.contains("lists failed_jobs"));
        QVERIFY(instructions.contains("Do not schedule a check of work a command can wait on"));
    }

    // ADR 0143: the continue tool appears only when the Engine's handshake accepts it.
    void continueToolFollowsTheEngineHandshake() {
        const auto older = listedNames(
            [](const QString&, const QJsonObject&) { return QJsonObject{{"ok", true}}; });
        QVERIFY(!older.contains("background_task_continue"));
        const auto response = agent_mcp::handleMessage(
            {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}, continuingEngine);
        QJsonObject schema;
        int count = 0;
        for (const auto value : response.value("result").toObject().value("tools").toArray()) {
            ++count;
            if (value.toObject().value("name") == "background_task_continue")
                schema = value.toObject().value("inputSchema").toObject();
        }
        QCOMPARE(count, 16);
        QVERIFY(!schema.value("additionalProperties").toBool(true));
        const auto required = schema.value("required").toArray();
        for (const auto* key : {"client_request_id", "task_id", "prompt", "timeout_ms"})
            QVERIFY(required.contains(key));
        const auto properties = schema.value("properties").toObject();
        QVERIFY(properties.contains("on_completion"));
        for (const auto* key : {"execution_spec", "provider", "model", "owner_session_id"})
            QVERIFY(!properties.contains(key));
        const QJsonObject payload{{"client_request_id", "fix-request"},
                                  {"task_id", "review-job"},
                                  {"prompt", "Fix what you found"},
                                  {"timeout_ms", 5000}};
        QString observed;
        QJsonObject sent;
        invoke("background_task_continue", payload,
               [&](const QString& method, const QJsonObject& value) {
                   observed = method;
                   sent = value;
                   return QJsonObject{{"ok", true}};
               });
        QCOMPARE(observed, "session.task.continue");
        QCOMPARE(sent, payload);
    }

    void forwardsExactSpecsCursorsAndErrorsWithoutInventingOwner() {
        const QJsonObject process{
            {"client_request_id", "stable-request"},
            {"kind", "process"},
            {"title", "Build"},
            {"timeout_ms", 5000},
            {"execution_spec", QJsonObject{{"argv", QJsonArray{"tool", "literal $argument"}},
                                           {"cwd", "/workspace"},
                                           {"env_delta", QJsonObject{}}}}};
        const QJsonObject child{{"client_request_id", "child-request"},
                                {"kind", "agent"},
                                {"title", "Inspect"},
                                {"timeout_ms", 5000},
                                {"execution_spec", QJsonObject{{"prompt", "Inspect the code"},
                                                               {"provider", "cursor"}}}};
        for (const auto& payload : {process, child}) {
            int calls = 0;
            const agent_mcp::DaemonCall daemon = [&](const QString& operation,
                                                     const QJsonObject& sent) {
                ++calls;
                if (operation != "session.task.start" || sent != payload)
                    return QJsonObject{{"ok", false}, {"error_code", "fixture_mismatch"}};
                return QJsonObject{
                    {"ok", true},
                    {"accepted", true},
                    {"task", QJsonObject{{"task_id", "same-id"}, {"state", "queued"}}}};
            };
            QCOMPARE(invoke("background_task_start", payload, daemon),
                     invoke("background_task_start", payload, daemon));
            QCOMPARE(calls, 2); // Retry forwards the same key; the registry owns deduplication.
        }
        for (const auto& operation : {QStringLiteral("list"), QStringLiteral("get"),
                                      QStringLiteral("stop"), QStringLiteral("output")}) {
            const QJsonObject payload{{"task_id", "job"}, {"cursor", "opaque-byte-cursor"}};
            QString observed;
            QJsonObject sent;
            const auto response = invoke("background_task_" + operation, payload,
                                         [&](const QString& method, const QJsonObject& value) {
                                             observed = method;
                                             sent = value;
                                             return QJsonObject{{"ok", false},
                                                                {"error_code", "permission_denied"},
                                                                {"error_message", "Owner denied"}};
                                         });
            QCOMPARE(observed, "session.task." + operation);
            QCOMPARE(sent, payload);
            QVERIFY(response.value("result").toObject().value("isError").toBool());
            QVERIFY(QJsonDocument(response).toJson().contains("permission_denied"));
        }
    }

    void cannotExposeLocalCleanupAcknowledgement() {
        int calls = 0;
        const auto response =
            invoke("background_task_resolve_cleanup", {}, [&](const QString&, const QJsonObject&) {
                ++calls;
                return QJsonObject{};
            });
        QCOMPARE(calls, 0);
        QCOMPARE(response.value("error").toObject().value("code").toInt(), -32602);
    }

    void invocationCredentialIsImmutableAndNeverTakenFromArguments() {
        QString bootstrap = "original-fixture-secret";
        QJsonObject sent;
        const auto call = agent_mcp::withMutationCredential(
            [&](const QString&, const QJsonObject& payload) {
                sent = payload;
                return QJsonObject{};
            },
            bootstrap);
        bootstrap = "next-turn-fixture-secret";
        for (const auto* operation :
             {"session.task.start", "session.task.continue", "session.task.stop"}) {
            call(operation, {{mutationOriginField, "spoofed"}, {"task_id", "fixture"}});
            QCOMPARE(sent.value(mutationOriginField), "original-fixture-secret");
        }
        call("session.task.output", {{mutationOriginField, "spoofed"}});
        QVERIFY(!sent.contains(mutationOriginField));
        const auto review = agent_mcp::withMutationCredential(
            [&](const QString&, const QJsonObject& payload) {
                sent = payload;
                return QJsonObject{};
            },
            {});
        review("session.task.start", {{mutationOriginField, "normal-turn-secret"}});
        QVERIFY(sent.value(mutationOriginField).toString().isEmpty());
    }
};

QTEST_GUILESS_MAIN(AgentBackgroundToolsTest)
#include "AgentBackgroundToolsTest.moc"
