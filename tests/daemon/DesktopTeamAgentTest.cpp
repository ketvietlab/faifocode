#include "TestSettings.h"
#include "TranscriptWindowTestSupport.h"

#include <QSettings>
#include <QStandardPaths>

namespace {
QJsonObject memberList(const QString& path) {
    return {{"sessions", QJsonArray{QJsonObject{{"session_id", "member-1"},
                                                {"session_generation", 1},
                                                {"worktree_path", path},
                                                {"adapter", "codex"},
                                                {"state", "ready"}}}}};
}

// The session of the conversation on screen. The daemon is ready once it answers the hello,
// before it lists its sessions, and a conversation without one already reads "codex", so a
// case must wait for this before it chooses an agent for the member.
QString shownSession(const AgentSessionManager& desktop, const QString& path) {
    const QString shown = desktop.activeConversationId(path);
    for (const QVariant& item : desktop.conversations(path)) {
        const QVariantMap conversation = item.toMap();
        if (conversation.value("id").toString() == shown)
            return conversation.value("sessionId").toString();
    }
    return {};
}
} // namespace

// T-59: the agent chosen in a team member's conversation is the team's to keep, so it goes to
// the daemon at once. A local draft would be lost when the team wakes the member.
class DesktopTeamAgentTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings(QStringLiteral("DesktopTeamAgentTest"));
    }

    // Every case starts without the choices an earlier one had remembered.
    void init() { QSettings().clear(); }

    void onlyAPickedAgentIsSent_data() {
        QTest::addColumn<bool>("waiting");
        QTest::addColumn<QString>("shown");
        QTest::addColumn<QString>("model");
        QTest::addColumn<bool>("isPick");
        QTest::addColumn<QString>("extra");
        struct Action {
            const char* name;
            const char* shown;
            const char* model;
            bool isPick;
        };
        for (const bool waiting : {false, true}) {
            // Claude waits in the second half; a composer shows it while the member is idle.
            QList<Action> actions{{"another agent", waiting ? "cursor" : "claude", "", true},
                                  {"the running agent", "codex", "", true},
                                  {"a model alone", "codex", "m1", true},
                                  {"settings", "codex", "", false}};
            if (waiting)
                actions << Action{"the waiting agent", "claude", "", true}
                        << Action{"settings, waiting shown", "claude", "", false};
            for (const Action& action : std::as_const(actions))
                for (const char* extra : {"", "compact", "permission"})
                    QTest::addRow("%s, %s %s", waiting ? "waiting" : "nothing waits", action.name,
                                  extra)
                        << waiting << QString::fromLatin1(action.shown)
                        << QString::fromLatin1(action.model) << action.isPick
                        << QString::fromLatin1(extra);
        }
    }

    void onlyAPickedAgentIsSent() {
        QFETCH(bool, waiting);
        QFETCH(QString, shown);
        QFETCH(QString, model);
        QFETCH(bool, isPick);
        QFETCH(QString, extra);
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        QList<QJsonObject> applied;
        FakeDaemon daemon(env.directory.filePath("daemon.sock"),
                          [&](const QString& type, const QJsonObject& envelope) -> QJsonObject {
                              if (type == "session.list")
                                  return memberList(path);
                              if (type == "session.configuration.apply")
                                  applied.append(envelope.value("payload").toObject());
                              return {};
                          });
        daemon.features = {"session.compact_window/1"};
        QVERIFY(daemon.listening);
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        QStringList sent;
        desktop.setTeamAgentSender([&](const QString&, const QString&, const QString& provider,
                                       const QString& itsModel, const QString&,
                                       const std::function<void(const QString&)>& done) {
            sent.append(provider + '/' + itsModel);
            done({});
        });
        desktop.activate(path);
        QTRY_VERIFY(server.isReady());
        QTRY_COMPARE(shownSession(desktop, path), QStringLiteral("member-1"));
        QCOMPARE(desktop.conversationConfiguration(path).value("provider").toString(),
                 QStringLiteral("codex"));
        QVariantMap member{{"team_id", "7"}};
        if (waiting)
            member.insert("pending_switch", QVariantMap{{"provider", "claude"}});
        desktop.setTeamMembers({{"member-1", member}});

        QVariantMap changes{{"agent_picked", isPick}};
        if (extra == "compact")
            changes.insert("compactWindow", 300000);
        QSignalSpy finished(&desktop, &AgentSessionManager::conversationConfigurationApplyFinished);
        desktop.setConversationConfiguration(
            path, model, {}, extra == "permission" ? QStringLiteral("read-only") : QString{}, shown,
            changes);
        QTRY_COMPARE(finished.size(), 1);
        // Cursor has no compact window, so choosing both at once is refused.
        const bool refused = isPick && shown == "cursor" && extra == "compact";
        QCOMPARE(finished.at(0).at(2).toString().isEmpty(), !refused);
        QCOMPARE(sent, isPick && !refused ? QStringList{shown + '/' + model} : QStringList{});
        QCOMPARE(applied.size(), extra.isEmpty() || refused ? 0 : 1);
        if (applied.isEmpty())
            return;
        // Settings go to the conversation as it runs, never the composer's model.
        QCOMPARE(applied.first().value("model").toString(), QString{});
        if (extra == "compact")
            QCOMPARE(applied.first().value("compactWindow").toInt(), 300000);
        else
            QCOMPARE(applied.first().value("execution_policy").toString(),
                     QStringLiteral("read-only"));
    }

    void aChoiceWhileTheSessionsAreStillListed_data() {
        QTest::addColumn<bool>("restored");
        QTest::addRow("a conversation not listed yet") << false;
        QTest::addRow("a restored conversation") << true;
    }

    // The daemon holds its listing, so the order of the two replies is not left to the machine.
    void aChoiceWhileTheSessionsAreStillListed() {
        QFETCH(bool, restored);
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        if (restored)
            rememberConversation(path, QStringLiteral("member-1"));
        QList<QJsonValue> held;
        FakeDaemon daemon(env.directory.filePath("daemon.sock"),
                          [&](const QString& type, const QJsonObject& envelope) -> QJsonObject {
                              if (type != "session.list")
                                  return {};
                              held.append(envelope.value("message_id"));
                              return {{"__defer_test_response", true}};
                          });
        QVERIFY(daemon.listening);
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        QStringList sent;
        desktop.setTeamAgentSender([&](const QString&, const QString&, const QString& provider,
                                       const QString&, const QString&,
                                       const std::function<void(const QString&)>& done) {
            sent.append(provider);
            done({});
        });
        desktop.activate(path);
        QTRY_VERIFY(server.isReady());
        QTRY_VERIFY(!held.isEmpty());
        desktop.setTeamMembers({{"member-1", QVariantMap{{"team_id", "7"}}}});
        QCOMPARE(desktop.conversationConfiguration(path).value("provider").toString(),
                 QStringLiteral("codex"));
        // A restored conversation knows its session without the daemon; any other has none yet.
        QCOMPARE(shownSession(desktop, path), restored ? QStringLiteral("member-1") : QString{});

        if (!restored) {
            for (const QJsonValue& id : std::as_const(held)) {
                QJsonObject payload = memberList(path);
                payload.insert("ok", true);
                daemon.push({{"message_type", "session.list.result"},
                             {"correlation_id", id},
                             {"payload", payload}});
            }
            QTRY_COMPARE(shownSession(desktop, path), QStringLiteral("member-1"));
        }
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"),
                                             {{"agent_picked", true}});
        QCOMPARE(sent, QStringList{"claude"});
    }

    void aMembersChoiceGoesToTheTeam() {
        const QVariantMap picked{{"agent_picked", true}};
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        FakeDaemon daemon(env.directory.filePath("daemon.sock"),
                          [&](const QString& type, const QJsonObject&) -> QJsonObject {
                              if (type == "session.list")
                                  return memberList(path);
                              return {};
                          });
        QVERIFY(daemon.listening);
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        QStringList sent;
        QString refusal;
        desktop.setTeamAgentSender([&](const QString& teamId, const QString& sessionId,
                                       const QString& provider, const QString&, const QString&,
                                       const std::function<void(const QString&)>& done) {
            sent.append(QStringList{teamId, sessionId, provider}.join('/'));
            done(refusal);
        });
        desktop.activate(path);
        QTRY_VERIFY(server.isReady());
        const auto provider = [&] {
            return desktop.conversationConfiguration(path).value("provider").toString();
        };
        QTRY_COMPARE(shownSession(desktop, path), QStringLiteral("member-1"));
        QCOMPARE(provider(), QStringLiteral("codex"));
        desktop.setTeamMembers({{"member-1", QVariantMap{{"team_id", "7"}}}});

        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"), picked);
        QCOMPARE(sent, QStringList{"7/member-1/claude"});
        // The daemon says which agent waits; the conversation keeps no draft of its own.
        QCOMPARE(provider(), QStringLiteral("codex"));

        refusal = "Claude is not ready.";
        QSignalSpy finished(&desktop, &AgentSessionManager::conversationConfigurationApplyFinished);
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"), picked);
        QCOMPARE(finished.takeLast().at(2).toString(), refusal);
        QCOMPARE(provider(), QStringLiteral("codex"));
        refusal.clear();

        // Going back to the running agent withdraws what waits.
        sent.clear();
        desktop.setTeamMembers(
            {{"member-1", QVariantMap{{"team_id", "7"},
                                      {"pending_switch", QVariantMap{{"provider", "claude"}}}}}});
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("codex"), picked);
        QCOMPARE(sent, QStringList{"7/member-1/codex"});
        // Picking the waiting agent again asks for it again.
        sent.clear();
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"), picked);
        QCOMPARE(sent, QStringList{"7/member-1/claude"});
        QCOMPARE(provider(), QStringLiteral("codex"));
    }
    // A compact window chosen with the agent is the conversation's, so it is applied there.
    void theCompactWindowGoesWithTheChoice() {
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        QJsonObject applied;
        FakeDaemon daemon(env.directory.filePath("daemon.sock"),
                          [&](const QString& type, const QJsonObject& envelope) -> QJsonObject {
                              if (type == "session.list")
                                  return memberList(path);
                              if (type == "session.configuration.apply")
                                  applied = envelope.value("payload").toObject();
                              return {};
                          });
        daemon.features = {"session.compact_window/1"};
        QVERIFY(daemon.listening);
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        QStringList sent;
        desktop.setTeamAgentSender([&](const QString&, const QString&, const QString& provider,
                                       const QString&, const QString&,
                                       const std::function<void(const QString&)>& done) {
            sent.append(provider);
            done({});
        });
        desktop.activate(path);
        QTRY_VERIFY(server.isReady());
        QTRY_COMPARE(shownSession(desktop, path), QStringLiteral("member-1"));
        QCOMPARE(desktop.conversationConfiguration(path).value("provider").toString(),
                 QStringLiteral("codex"));
        desktop.setTeamMembers({{"member-1", QVariantMap{{"team_id", "7"}}}});

        QSignalSpy finished(&desktop, &AgentSessionManager::conversationConfigurationApplyFinished);
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"),
                                             {{"compactWindow", 200000}, {"agent_picked", true}});
        QCOMPARE(sent, QStringList{"claude"});
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.takeLast().at(2).toString(), QString{});
        QCOMPARE(applied.value("compactWindow").toInt(), 200000);
    }
};

QTEST_GUILESS_MAIN(DesktopTeamAgentTest)
#include "DesktopTeamAgentTest.moc"
