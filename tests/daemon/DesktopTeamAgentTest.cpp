#include "TestSettings.h"
#include "TranscriptWindowTestSupport.h"

#include <QStandardPaths>

// T-59: the agent chosen in a team member's conversation is the team's to keep, so it goes to
// the daemon at once. A local draft would be lost when the team wakes the member.
class DesktopTeamAgentTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        isolateTestSettings(QStringLiteral("DesktopTeamAgentTest"));
    }

    void aMembersChoiceGoesToTheTeam() {
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        FakeDaemon daemon(
            env.directory.filePath("daemon.sock"),
            [&](const QString& type, const QJsonObject&) -> QJsonObject {
                if (type == "session.list")
                    return {{"sessions", QJsonArray{QJsonObject{{"session_id", "member-1"},
                                                                {"session_generation", 1},
                                                                {"worktree_path", path},
                                                                {"adapter", "codex"},
                                                                {"state", "ready"}}}}};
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
        QTRY_COMPARE(provider(), QStringLiteral("codex"));
        desktop.setTeamMembers({{"member-1", QVariantMap{{"team_id", "7"}}}});

        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"));
        QCOMPARE(sent, QStringList{"7/member-1/claude"});
        // The daemon says which agent waits; the conversation keeps no draft of its own.
        QCOMPARE(provider(), QStringLiteral("codex"));

        refusal = "Claude is not ready.";
        QSignalSpy finished(&desktop, &AgentSessionManager::conversationConfigurationApplyFinished);
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"));
        QCOMPARE(finished.takeLast().at(2).toString(), refusal);
        QCOMPARE(provider(), QStringLiteral("codex"));
        refusal.clear();

        // Going back to the running agent withdraws what waits.
        sent.clear();
        desktop.setTeamMembers(
            {{"member-1", QVariantMap{{"team_id", "7"},
                                      {"pending_switch", QVariantMap{{"provider", "claude"}}}}}});
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("codex"));
        QCOMPARE(sent, QStringList{"7/member-1/codex"});
        // Naming the waiting agent again chooses nothing new.
        sent.clear();
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("claude"));
        QVERIFY(sent.isEmpty());
        QCOMPARE(provider(), QStringLiteral("codex"));
    }
};

QTEST_GUILESS_MAIN(DesktopTeamAgentTest)
#include "DesktopTeamAgentTest.moc"
