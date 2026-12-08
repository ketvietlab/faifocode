#include "AgentWorkspaceViewTest.h"
#include "TranscriptWindowTestSupport.h"
#include "agent/AgentMessageModel.h"
#include "agent/AgentWorkspaceView.h"
#include "ipc/LocalIpcServer.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "teams/Team.h"

#include <QEventLoop>
#include <QJSValue>
#include <QQuickItem>
#include <QQuickView>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <chrono>

namespace {
qint64 nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool waitFor(const std::function<bool()>& condition, int timeoutMs) {
    if (condition())
        return true;
    QEventLoop loop;
    QTimer probe;
    bool matched = false;
    QObject::connect(&probe, &QTimer::timeout, &loop, [&] {
        if (condition()) {
            matched = true;
            probe.stop();
            loop.quit();
        }
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    probe.start(1);
    loop.exec();
    return matched;
}

QQuickItem* remoteGroup(QQuickItem* item) {
    if (!item || item->objectName() == "transcriptRemoteGroup")
        return item;
    for (auto* child : item->childItems())
        if (auto* found = remoteGroup(child))
            return found;
    return nullptr;
}

bool renderedAnswer(QQuickItem* item, const QString& answer) {
    if (!item || !item->isVisible())
        return false;
    if (item->objectName() == "messageBody" && item->property("renderInViewport").toBool() &&
        item->property("sourceInitialized").toBool() &&
        item->property("text").toString().contains(answer))
        return true;
    for (auto* child : item->childItems())
        if (renderedAnswer(child, answer))
            return true;
    return false;
}

QJsonObject answer(const QString& id, const QString& text) {
    return {{"item",
             QJsonObject{
                 {"id", id}, {"type", "agentMessage"}, {"phase", "final_answer"}, {"text", text}}}};
}
} // namespace

class DesktopActivityGroupsTest : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void largeTeamFirstTranscriptAndActivity() {
        if (!qEnvironmentVariableIsSet("FAIFOCODE_RUN_LARGE_ACTIVITY_TEST"))
            QSKIP("Opt-in synthetic team and local IPC timing fixture");

        constexpr qint64 firstContentBudgetNs = 500'000'000;
        Environment env;
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        const QString leader = "leader", completed = "member-1";
        const QString body =
            QStringLiteral("Synthetic transcript paragraph for fixture timing.\n\n").repeated(480);
        const QString latestAnswer = "Latest answer from the completed synthetic member.";
        LocalJournal journal(env.directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        teams::Team team;
        team.name = "Synthetic team";
        team.repository = path;
        for (int i = 0; i < 12; ++i) {
            const auto id = i == 0 ? leader : QString("member-%1").arg(i);
            team.members.append({.sessionId = id,
                                 .role = i == 0 ? teams::role::leader : teams::role::developer,
                                 .name = id,
                                 .lane = id});
            QVERIFY(journal.upsertSession({id, path, "codex", {}, {}, "ready", 1, 0, 0, id}));
            for (int t = 0; t < 96; ++t) {
                QVERIFY(journal.appendEvent(id, 1, "user.message", {{"text", "Earlier work"}}) > 0);
                QVERIFY(journal.appendEvent(id, 1, "item.completed",
                                            answer(QString::number(t), body)) > 0);
                QVERIFY(journal.appendEvent(id, 1, "turn.completed", {{"status", "completed"}}) >
                        0);
            }
        }
        QVERIFY(journal.insertTeam(path, teams::toJson(team), team.memberSessions()));

        // The final turn in each of these transcripts contains a single large activity group.
        // Repeated edits exercise file summaries and commands exercise detail rendering.
        const QString output(2048, u'x');
        for (const auto& id : {leader, completed}) {
            QVERIFY(journal.appendEvent(id, 1, "user.message", {{"text", "Latest work"}}) > 0);
            for (int i = 0; i < 1600; ++i) {
                const QString itemId = QString("step-%1").arg(i);
                QJsonObject item{{"id", itemId}, {"status", "completed"}};
                if (i % 4 == 0) {
                    item.insert("type", "fileChange");
                    item.insert("changes",
                                QJsonArray{QJsonObject{{"path", QString("src/file-%1.cpp").arg(i)},
                                                       {"kind", QJsonObject{{"type", "update"}}},
                                                       {"diff", "@@ -1 +1 @@\n-old\n+new"}}});
                } else {
                    item.insert("type", "commandExecution");
                    item.insert("command", "echo synthetic output");
                    item.insert("aggregatedOutput", output);
                }
                QVERIFY(journal.appendEvent(id, 1, "item.completed", {{"item", item}}) > 0);
            }
        }
        // The prior turn includes the large group and its changed-files card. The selected
        // turn ends in an answer so the initial tail viewport can display its text.
        QVERIFY(journal.appendEvent(completed, 1, "turn.completed", {{"status", "completed"}}) > 0);
        QVERIFY(journal.appendEvent(completed, 1, "user.message",
                                    {{"text", "Summarize the work"}}) > 0);
        QVERIFY(journal.appendEvent(completed, 1, "item.completed",
                                    answer("latest", latestAnswer)) > 0);
        QVERIFY(journal.appendEvent(completed, 1, "turn.completed", {{"status", "completed"}}) > 0);

        rememberConversation(path, leader);
        QVERIFY(writeToken(env.directory));
        CodexAdapter adapter(env.directory.filePath("unavailable-provider"));
        SessionHost host(&journal, &adapter);
        LocalIpcServer ipc(&host, env.directory.filePath("daemon.sock"), QByteArray(48, 'k'));
        QVERIFY(ipc.listen());
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        AgentWorkspaceView view;
        view.applyTheme(agent_workspace_test::testPalette());
        view.resize(1100, 900);
        view.setActivePath(path);
        connect(&desktop, &AgentSessionManager::messagesReset, &view,
                [&](const QString&, const QVariantList& rows) {
                    view.resetMessages(rows, path + ':' + desktop.activeConversationId(path));
                });
        connect(&desktop, &AgentSessionManager::messagesWindowReset, &view,
                [&](const QString&, const QVariantList& rows) { view.replaceMessageWindow(rows); });
        connect(&desktop, &AgentSessionManager::messagesPrepended, &view,
                [&](const QString&, const QVariantList& rows) { view.prependMessages(rows); });
        connect(&desktop, &AgentSessionManager::messageAppended, &view,
                [&](const QString&, int, const QVariantMap& row) { view.appendMessage(row); });
        connect(&desktop, &AgentSessionManager::messageUpdated, &view,
                [&](const QString&, int index, const QVariantMap& row) {
                    view.updateMessage(index, row);
                });
        connect(&desktop, &AgentSessionManager::historyStateChanged, &view,
                [&](const QString&, const QVariantMap& state) { view.setHistoryState(state); });
        connect(&desktop, &AgentSessionManager::sessionStateChanged, &view,
                [&](const QString&, const QString& title, const QString& status, bool running) {
                    view.setSessionState(title, status, running);
                });
        connect(&desktop, &AgentSessionManager::conversationsChanged, &view,
                [&](const QString&, const QVariantList& conversations) {
                    view.setConversations(conversations);
                });
        connect(&view, &AgentWorkspaceView::activityGroupRequested, &desktop,
                [&](const QString& scope, const QString& key, bool expanded) {
                    desktop.setActivityGroupOpen(path, scope, key, expanded);
                });
        view.setTranscriptPayloadSource(
            [&](const QString& scope, const QString& key, const QString& kind) {
                return desktop.transcriptPayload(path, scope, key, kind);
            });
        const auto group = [&]() -> QVariantMap {
            const auto messages = desktop.messages(path);
            for (auto it = messages.crbegin(); it != messages.crend(); ++it) {
                const auto row = it->toMap();
                if (row.value("subtype") == "daemonGroup")
                    return row;
            }
            return {};
        };
        view.show();
        desktop.activate(path);
        QVERIFY(waitFor([&] { return group().value("groupSize").toInt() == 1600; }, 10000));
        QVERIFY(view.quickView()->rootObject());
        const auto started = journal.appendEvent(leader, 1, "turn.started", {{"turn_id", "live"}});
        QVERIFY(started > 0);
        host.eventReady(journal.eventsAfter(leader, 1, started - 1, 1).first().toObject());
        QVERIFY(waitFor([&] { return desktop.isRunning(path); }, 1000));

        const auto groupKey = group().value("messageKey").toString();
        const auto activityStarted = nowNs();
        view.messageModel()->setGroupExpanded(groupKey, true);
        QVERIFY(waitFor(
            [&] {
                const auto* item = remoteGroup(view.quickView()->rootObject());
                return item &&
                       item->property("groupItems").value<QJSValue>().property("length").toInt() >
                           0 &&
                       item->height() > 0;
            },
            10000));
        const auto activityVisible = nowNs();
        qInfo("transcript-load activity-visible start=%lld end=%lld", activityStarted,
              activityVisible);
        view.messageModel()->setGroupExpanded(groupKey, false);

        QVERIFY(waitFor([&] { return desktop.conversations(path).size() == 12; }, 10000));
        const auto transcriptStarted = nowNs();
        desktop.selectConversation(path, completed);
        QCOMPARE(desktop.activeConversationId(path), completed);
        const auto hasLatestAnswer = [&] {
            const auto rows = desktop.messages(path);
            return std::any_of(rows.cbegin(), rows.cend(), [](const QVariant& row) {
                return row.toMap().value("itemId") == "latest";
            });
        };
        QVERIFY(waitFor(hasLatestAnswer, 10000));
        qInfo("transcript-load member-model start=%lld end=%lld", transcriptStarted, nowNs());
        QVERIFY(waitFor(
            [&] { return renderedAnswer(view.quickView()->rootObject(), latestAnswer); }, 10000));
        const auto transcriptVisible = nowNs();
        qInfo("transcript-load member-visible start=%lld end=%lld", transcriptStarted,
              transcriptVisible);
        QVERIFY2(activityVisible - activityStarted <= firstContentBudgetNs,
                 "Activity details took more than 500 ms to appear");
        QVERIFY2(transcriptVisible - transcriptStarted <= firstContentBudgetNs,
                 "The completed member's first answer took more than 500 ms to appear");
        server.stop();
    }
    void summariesExpandUpdateCollapseAndExportOverAuthenticatedIpc() {
        Environment env;
        LocalJournal journal(env.directory.filePath("journal.sqlite3"));
        QVERIFY(journal.isOpen());
        QVERIFY(journal.upsertSession(
            {"grouped", env.directory.path(), "codex", {}, {}, "ready", 1, 0, 0, "Grouped"}));
        QVERIFY(journal.appendEvent("grouped", 1, "user.message",
                                    {{"text", "Synthetic group fixture"}}) > 0);
        const auto tool = [](const QString& id) {
            return QJsonObject{{"item", QJsonObject{{"id", id},
                                                    {"type", "mcpToolCall"},
                                                    {"server", "faifocode_browser"},
                                                    {"tool", "browser_observe"},
                                                    {"status", "completed"}}}};
        };
        const auto first = journal.appendEvent("grouped", 1, "item.completed", tool("one"));
        QVERIFY(first > 0);
        QVERIFY(journal.appendEvent("grouped", 1, "item.completed", tool("two")) > 0);
        const auto canonical = QFileInfo(env.directory.path()).canonicalFilePath();
        QSettings().setValue(
            persistedKey(canonical),
            QVariantMap{{"path", canonical},
                        {"activeId", "grouped"},
                        {"conversations",
                         QVariantList{QVariantMap{
                             {"id", "grouped"}, {"threadId", "grouped"}, {"title", "Grouped"}}}}});
        const QByteArray token(64, 'a');
        QFile file(env.directory.filePath("local.token"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(file.write(token), token.size());
        file.close();
        CodexAdapter adapter(env.directory.filePath("unavailable-provider"));
        SessionHost host(&journal, &adapter);
        LocalIpcServer ipc(&host, env.directory.filePath("daemon.sock"), token);
        QVERIFY(ipc.listen());
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        AgentWorkspaceView view;
        view.applyTheme(agent_workspace_test::testPalette());
        view.resize(1100, 900);
        view.show();
        const auto scope = canonical + ":grouped";
        connect(&desktop, &AgentSessionManager::messagesReset, &view,
                [&](const QString&, const QVariantList& rows) { view.resetMessages(rows, scope); });
        connect(&desktop, &AgentSessionManager::messageAppended, &view,
                [&](const QString&, int, const QVariantMap& row) { view.appendMessage(row); });
        connect(&desktop, &AgentSessionManager::messageUpdated, &view,
                [&](const QString&, int index, const QVariantMap& row) {
                    view.updateMessage(index, row);
                });
        connect(&view, &AgentWorkspaceView::activityGroupRequested, &desktop,
                [&](const QString& current, const QString& key, bool expanded) {
                    desktop.setActivityGroupOpen(canonical, current, key, expanded);
                });
        view.setTranscriptPayloadSource(
            [&](const QString& current, const QString& key, const QString& kind) {
                return desktop.transcriptPayload(canonical, current, key, kind);
            });
        desktop.activate(canonical);
        QTRY_VERIFY(server.isReady());
        QTRY_COMPARE(desktop.messages(canonical).size(), 2);
        QTRY_VERIFY(!desktop.historyState(canonical).value("loading").toBool());
        auto summary = desktop.messages(canonical).last().toMap();
        QCOMPARE(summary.value("subtype"), "daemonGroup");
        QCOMPARE(summary.value("groupSize").toInt(), 2);
        const auto key = summary.value("messageKey").toString();
        QTRY_COMPARE(view.messageModel()->rowCount(), 2);
        view.messageModel()->setGroupExpanded(key, true);
        const auto details = [&] {
            return desktop.messages(canonical)
                .at(1)
                .toMap()
                .value("details")
                .toMap()
                .value("groupItems")
                .toList();
        };
        QTRY_COMPARE(details().size(), 2);
        QTRY_VERIFY(view.quickView()->rootObject());
        const auto remote = [&]() -> QQuickItem* {
            const auto find = [&](auto&& self, QQuickItem* item) -> QQuickItem* {
                if (item->objectName() == "transcriptRemoteGroup")
                    return item;
                for (auto* child : item->childItems())
                    if (auto* found = self(self, child))
                        return found;
                return nullptr;
            };
            return find(find, view.quickView()->rootObject());
        };
        QTRY_VERIFY(remote());
        QTRY_VERIFY(remote()->height() > 0);
        const auto added = journal.appendEvent("grouped", 1, "item.completed", tool("three"));
        QVERIFY(added > 0);
        host.eventReady(journal.eventsAfter("grouped", 1, added - 1, 1).first().toObject());
        QTRY_COMPARE(desktop.messages(canonical).at(1).toMap().value("groupSize").toInt(), 3);
        QTRY_COMPARE(details().size(), 3);
        QVERIFY(view.messageModel()->groupExpanded(key));
        const auto capture = qEnvironmentVariable("FAIFOCODE_GROUP_CAPTURE_PREFIX");
        if (!capture.isEmpty()) {
            QVERIFY(view.quickView()->grabWindow().save(capture + "-wide.png"));
            view.resize(520, 900);
            QTest::qWait(150);
            QVERIFY(view.quickView()->grabWindow().save(capture + "-narrow.png"));
        }
        view.messageModel()->setGroupExpanded(key, false);
        QTRY_VERIFY(details().isEmpty());
        QCOMPARE(view.messageModel()->rowCount(), 2);
        QSignalSpy copied(&desktop, &AgentSessionManager::conversationCopyReady);
        desktop.copyConversation(canonical);
        QTRY_COMPARE(copied.size(), 1);
        const auto exported = copied.first().at(2).toString();
        QVERIFY(exported.contains("Observed the page"));
        QVERIFY(!view.messageModel()->groupExpanded(key));
        // An explicitly opted-out client still sees raw lifecycle events on the same daemon.
        bool replied = false;
        QJsonObject raw;
        server.readDaemonTranscriptWindow("grouped", {{"raw_activity_details", true}},
                                          [&](const QJsonObject& page, const QString& error) {
                                              QVERIFY2(error.isEmpty(), qPrintable(error));
                                              raw = page;
                                              replied = true;
                                          });
        QTRY_VERIFY(replied);
        QCOMPARE(raw.value("events").toArray().size(), 4);
        QCOMPARE(raw.value("events").toArray().last().toObject().value("event_type"),
                 "item.completed");

        // A server's step joins the line while it runs; returning images, it leaves the line
        // and shows on its own, live.
        const auto repl = [](const QString& status, bool image) {
            QJsonObject body{{"id", "shot"},
                             {"type", "mcpToolCall"},
                             {"server", "node_repl"},
                             {"tool", "js"},
                             {"status", status}};
            if (image)
                body.insert(
                    "result",
                    QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "image"},
                                                                   {"data", "iVBORw0KGgo="},
                                                                   {"mimeType", "image/png"}}}}});
            return QJsonObject{{"item", body}};
        };
        const auto joined =
            journal.appendEvent("grouped", 1, "item.started", repl("inProgress", false));
        host.eventReady(journal.eventsAfter("grouped", 1, joined - 1, 1).first().toObject());
        QTRY_COMPARE(desktop.messages(canonical).at(1).toMap().value("groupSize").toInt(), 4);
        QCOMPARE(desktop.messages(canonical).size(), 2);
        const auto evidence =
            journal.appendEvent("grouped", 1, "item.completed", repl("completed", true));
        host.eventReady(journal.eventsAfter("grouped", 1, evidence - 1, 1).first().toObject());
        QTRY_COMPARE(desktop.messages(canonical).size(), 3);
        QCOMPARE(desktop.messages(canonical).at(1).toMap().value("groupSize").toInt(), 3);
        QVERIFY(!desktop.messages(canonical).at(1).toMap().value("running").toBool());
        QCOMPARE(desktop.messages(canonical).last().toMap().value("itemId").toString(), "shot");
        server.stop();
    }
};
QTEST_MAIN(DesktopActivityGroupsTest)
#include "DesktopActivityGroupsTest.moc"
