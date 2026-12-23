#include "agent/AgentSessionManager.h"
#include "agent/CodexAppServer.h"
#include "agent/ReasoningHeading.h"
#include "daemon/ScriptFixture.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using faifocode::agent_message::reasoningHeading;
using faifocode::agent_message::workingLine;

namespace {

// Starts the fake app server ahead of the prompt. macOS checks a newly written script on its
// first launch, which takes seconds on a loaded runner and is not what these tests time.
bool startFake(faifocode::CodexAppServer& server) {
    server.call(QStringLiteral("test/start"), {}, [](const QJsonObject&, const QString&) {});
    return QTest::qWaitFor([&server] { return server.isReady(); }, 60000);
}

// The fake ends a turn only when asked, so the running state lasts as long as a test needs it.
void finishTurn(faifocode::CodexAppServer& server, const QString& threadId) {
    server.call(QStringLiteral("test/finishTurn"), {{QStringLiteral("threadId"), threadId}},
                [](const QJsonObject&, const QString&) {});
}

} // namespace

// #385: the running line names the latest reasoning heading, "Working · profiling …".
class WorkingLineTest final : public QObject {
    Q_OBJECT

  private slots:
    void readsOnlyTheLatestBoldHeading() {
        const QJsonObject codex{
            {"type", "reasoning"},
            {"summary", QJsonArray{"**Reading the settings**\n\nThe dialog reparents its pages.",
                                   "**Profiling the provider handshake**\n\nsecret plan"}}};
        QCOMPARE(reasoningHeading(codex), QStringLiteral("profiling the provider handshake"));
        // Responses-style parts carry their text in an object.
        const QJsonObject parts{
            {"summary", QJsonArray{QJsonObject{{"type", "summary_text"},
                                               {"text", "**Checking the API keys**\n\nbody"}}}}};
        QCOMPARE(reasoningHeading(parts), QStringLiteral("checking the API keys"));
        // An acronym keeps its case.
        QCOMPARE(reasoningHeading({{"summary", QJsonArray{"**API limits**"}}}),
                 QStringLiteral("API limits"));
        // No bold heading, a heading later in the text, or no summary: nothing to show.
        QVERIFY(reasoningHeading({{"summary", QJsonArray{"Plain thought"}}}).isEmpty());
        QVERIFY(reasoningHeading({{"summary", QJsonArray{"Text **not a heading**"}}}).isEmpty());
        QVERIFY(reasoningHeading({{"text", "**Hidden**"}}).isEmpty());
        // A later part without a heading keeps the earlier one.
        QCOMPARE(reasoningHeading({{"summary", QJsonArray{"**Planning**", "more body"}}}),
                 QStringLiteral("planning"));
    }

    void composesTheRunningLine() {
        QCOMPARE(workingLine("Working…", "profiling"), QStringLiteral("Working · profiling"));
        QCOMPARE(workingLine("Reasoning…", "profiling"), QStringLiteral("Working · profiling"));
        QCOMPARE(workingLine("Working…", {}), QStringLiteral("Working…"));
        // Other states keep their own wording.
        QCOMPARE(workingLine("Compacting context…", "profiling"),
                 QStringLiteral("Compacting context…"));
        QCOMPARE(workingLine("Waiting for your answer…", "profiling"),
                 QStringLiteral("Waiting for your answer…"));
    }

    void followsTheTurnFromAThoughtToItsEnd() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString worktree = directory.filePath("worktree");
        QVERIFY(QDir().mkpath(worktree));
        const QString serverPath = fixtureName(directory.filePath("fake-codex"));
        QFile server(serverPath);
        QVERIFY(server.open(QIODevice::WriteOnly));
        const QByteArray source = R"PY(#!/usr/bin/python3
import json
import sys

def send(value):
    print(json.dumps(value, separators=(",", ":")), flush=True)

for line in sys.stdin:
    message = json.loads(line)
    method = message.get("method")
    request_id = message.get("id")
    params = message.get("params", {})
    if method == "initialize":
        send({"id": request_id, "result": {"codexHome": "/tmp", "platformFamily": "unix", "platformOs": "macos", "userAgent": "fake"}})
    elif method == "thread/start":
        send({"id": request_id, "result": {"thread": {"id": "thread-1", "turns": []}}})
    elif method == "turn/start":
        send({"id": request_id, "result": {"turn": {"id": "turn-1", "status": "inProgress", "items": []}}})
        send({"method": "turn/started", "params": {"threadId": "thread-1", "turn": {"id": "turn-1", "status": "inProgress", "items": []}}})
        thought = {"id": "thought-1", "type": "reasoning", "summary": [], "content": []}
        send({"method": "item/started", "params": {"threadId": "thread-1", "turnId": "turn-1", "item": thought}})
        thought["summary"] = ["**Profiling the provider handshake**\n\nsecret plan"]
        send({"method": "item/completed", "params": {"threadId": "thread-1", "turnId": "turn-1", "item": thought}})
    elif method == "test/finishTurn":
        send({"method": "turn/completed", "params": {"threadId": "thread-1", "turn": {"id": "turn-1", "status": "completed", "items": []}}})
)PY";
        QCOMPARE(server.write(source), source.size());
        server.close();
        QVERIFY(finalizeScriptFixture(server));

        faifocode::CodexAppServer appServer(serverPath);
        faifocode::AgentSessionManager manager(&appServer);
        QSignalSpy details(&manager, &faifocode::AgentSessionManager::workingDetailChanged);
        QVERIFY(startFake(appServer));
        manager.submitPrompt(worktree, QStringLiteral("Profile it"));
        QTRY_COMPARE_WITH_TIMEOUT(manager.workingDetail(worktree),
                                  QStringLiteral("profiling the provider handshake"), 3000);
        QVERIFY(manager.isRunning(worktree));
        finishTurn(appServer, QStringLiteral("thread-1"));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.isRunning(worktree), 3000);
        // The turn's end clears it, and the thought's body never reached the line.
        QVERIFY(manager.workingDetail(worktree).isEmpty());
        QVERIFY(!details.isEmpty());
        QCOMPARE(details.constLast().at(1).toString(), QString());
        for (const auto& emitted : std::as_const(details))
            QVERIFY(!emitted.at(1).toString().contains(QStringLiteral("secret")));
    }

    // The manager can be destroyed before the server it talks to. A request still waiting for its
    // reply must then be dropped, not failed into the freed manager (this crashed on Windows).
    void serverOutlivingTheManagerDropsPendingReplies() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString worktree = directory.filePath("worktree");
        QVERIFY(QDir().mkpath(worktree));
        const QString serverPath = fixtureName(directory.filePath("fake-codex"));
        QFile server(serverPath);
        QVERIFY(server.open(QIODevice::WriteOnly));
        const QByteArray source = R"PY(#!/usr/bin/python3
import json
import os
import sys
import time

def send(value):
    print(json.dumps(value, separators=(",", ":")), flush=True)

for line in sys.stdin:
    message = json.loads(line)
    method = message.get("method")
    request_id = message.get("id")
    if method == "initialize":
        send({"id": request_id, "result": {"codexHome": "/tmp", "platformFamily": "unix", "platformOs": "macos", "userAgent": "fake"}})
    elif method == "thread/start":
        send({"id": request_id, "result": {"thread": {"id": "thread-1", "turns": []}}})
    elif method == "turn/start":
        open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "turn-requested"), "w").close()
        time.sleep(60)  # the reply never comes while the test runs
)PY";
        QCOMPARE(server.write(source), source.size());
        server.close();
        QVERIFY(finalizeScriptFixture(server));

        faifocode::CodexAppServer appServer(serverPath);
        {
            faifocode::AgentSessionManager manager(&appServer);
            manager.submitPrompt(worktree, QStringLiteral("Wait forever"));
            QVERIFY(manager.isRunning(worktree));
            // thread/start is answered and turn/start is the pending request. The wait covers
            // the fake's startup.
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(directory.filePath("turn-requested")), 60000);
        }
        // appServer is destroyed here with the request still pending, and no stop() before it.
    }

    // A background conversation in the same worktree ending its turn leaves the active one's line.
    void keepsTheActiveConversationsLine() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString worktree = directory.filePath("worktree");
        QVERIFY(QDir().mkpath(worktree));
        const QString serverPath = fixtureName(directory.filePath("fake-codex"));
        QFile server(serverPath);
        QVERIFY(server.open(QIODevice::WriteOnly));
        const QByteArray source = R"PY(#!/usr/bin/python3
import json
import sys

threads = 0

def send(value):
    print(json.dumps(value, separators=(",", ":")), flush=True)

for line in sys.stdin:
    message = json.loads(line)
    method = message.get("method")
    request_id = message.get("id")
    params = message.get("params", {})
    if method == "initialize":
        send({"id": request_id, "result": {"codexHome": "/tmp", "platformFamily": "unix", "platformOs": "macos", "userAgent": "fake"}})
    elif method == "thread/start":
        threads += 1
        send({"id": request_id, "result": {"thread": {"id": "thread-%d" % threads, "turns": []}}})
    elif method == "turn/start":
        thread = params.get("threadId")
        first = thread == "thread-1"
        turn = "turn-1" if first else "turn-2"
        send({"id": request_id, "result": {"turn": {"id": turn, "status": "inProgress", "items": []}}})
        send({"method": "turn/started", "params": {"threadId": thread, "turn": {"id": turn, "status": "inProgress", "items": []}}})
        heading = "Profiling the first" if first else "Drafting the second"
        thought = {"id": turn + "-thought", "type": "reasoning", "summary": ["**" + heading + "**"], "content": []}
        send({"method": "item/completed", "params": {"threadId": thread, "turnId": turn, "item": thought}})
    elif method == "test/finishTurn":
        thread = params.get("threadId")
        turn = "turn-1" if thread == "thread-1" else "turn-2"
        send({"method": "turn/completed", "params": {"threadId": thread, "turn": {"id": turn, "status": "completed", "items": []}}})
)PY";
        QCOMPARE(server.write(source), source.size());
        server.close();
        QVERIFY(finalizeScriptFixture(server));

        faifocode::CodexAppServer appServer(serverPath);
        faifocode::AgentSessionManager manager(&appServer);
        QVERIFY(startFake(appServer));
        manager.submitPrompt(worktree, QStringLiteral("First"));
        QTRY_COMPARE_WITH_TIMEOUT(manager.workingDetail(worktree),
                                  QStringLiteral("profiling the first"), 3000);
        const QString first = manager.conversations(worktree)
                                  .constFirst()
                                  .toMap()
                                  .value(QStringLiteral("id"))
                                  .toString();
        const auto firstRunning = [&] {
            for (const auto& value : manager.conversations(worktree)) {
                const auto conversation = value.toMap();
                if (conversation.value(QStringLiteral("id")).toString() == first)
                    return conversation.value(QStringLiteral("running")).toBool();
            }
            return false;
        };

        QSignalSpy details(&manager, &faifocode::AgentSessionManager::workingDetailChanged);
        manager.newSession(worktree);
        manager.submitPrompt(worktree, QStringLiteral("Second"));
        QTRY_COMPARE_WITH_TIMEOUT(manager.workingDetail(worktree),
                                  QStringLiteral("drafting the second"), 3000);
        QVERIFY(firstRunning());
        finishTurn(appServer, QStringLiteral("thread-1"));
        QTRY_VERIFY_WITH_TIMEOUT(!firstRunning(), 3000);
        // The first conversation's end did not reach the second's line.
        QVERIFY(manager.isRunning(worktree));
        QCOMPARE(manager.workingDetail(worktree), QStringLiteral("drafting the second"));
        QCOMPARE(details.constLast().at(1).toString(), QStringLiteral("drafting the second"));
        for (const auto& emitted : std::as_const(details))
            QVERIFY(emitted.at(1).toString() != QStringLiteral("profiling the first"));

        // Switching back reads the first conversation's own state.
        QSignalSpy states(&manager, &faifocode::AgentSessionManager::sessionStateChanged);
        manager.selectConversation(worktree, first);
        QVERIFY(!states.isEmpty());
        QVERIFY(manager.workingDetail(worktree).isEmpty());
        // Let the second turn end before the server stops.
        finishTurn(appServer, QStringLiteral("thread-2"));
        QTRY_VERIFY_WITH_TIMEOUT(
            !manager.runningPaths().contains(QFileInfo(worktree).canonicalFilePath()), 3000);
    }
};

QTEST_MAIN(WorkingLineTest)
#include "WorkingLineTest.moc"
