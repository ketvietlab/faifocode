#include "RetiredProviders.h"
#include "TestSettings.h"
#include "TranscriptWindowTestSupport.h"
#include "agent/ProviderRuntimeStatus.h"

#include <QStandardPaths>

// A new conversation starts on an agent the daemon's machine has. The provider remembered from
// another machine, such as Codex on a Mac, must not follow a Linux machine without it.
class DesktopDefaultProviderTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        // Cursor is retired; here it stands for an agent installed later.
        faifocode::retired_providers::list().clear();
        isolateTestSettings(QStringLiteral("DesktopDefaultProviderTest"));
    }

    void aNewConversationStartsOnAnInstalledProvider() {
        Environment env;
        QVERIFY(writeToken(env.directory));
        const QString path = QFileInfo(env.directory.path()).canonicalFilePath();
        const QString lastKey = QStringLiteral("agent/lastConversationConfiguration");
        const QVariantMap remembered{{"model", "gpt-6-astra"},
                                     {"effort", "high"},
                                     {"permission", "workspace-write"},
                                     {"provider", "codex"}};
        QSettings().setValue(lastKey, remembered);
        const auto forget = qScopeGuard([&lastKey] { QSettings().remove(lastKey); });
        bool cursorReady = false;
        const auto entry = [](const char* provider, const bool ready) {
            return QJsonObject{{"provider", provider},
                               {"status", ready ? "supported" : "missing"},
                               {"readiness", QJsonObject{{"state", ready ? "ready" : "missing"}}}};
        };
        FakeDaemon daemon(
            env.directory.filePath("daemon.sock"),
            [&](const QString& type, const QJsonObject&) -> QJsonObject {
                if (type == "provider.runtime_status")
                    return {{"providers", QJsonArray{entry("codex", false), entry("claude", true),
                                                     entry("cursor", cursorReady)}}};
                if (type == "session.list")
                    return {{"sessions", QJsonArray{}}};
                return {};
            });
        daemon.features = QJsonArray{"provider.runtime_status"};
        QVERIFY(daemon.listening);
        CodexAppServer server;
        AgentSessionManager desktop(&server);
        desktop.activate(path);
        QTRY_VERIFY(server.isReady());

        // Codex is missing, so the conversation moves to Claude on its default model.
        const auto configuration = [&desktop, &path] {
            return desktop.conversationConfiguration(path);
        };
        QTRY_COMPARE(configuration().value("provider").toString(), QStringLiteral("claude"));
        QCOMPARE(configuration().value("model").toString(), QString());
        QCOMPARE(configuration().value("effort").toString(), QString());
        // What the user last chose stays remembered for machines that have it.
        QCOMPARE(QSettings().value(lastKey).toMap(), remembered);

        // Another new conversation starts there at once.
        desktop.newSession(path);
        QCOMPARE(configuration().value("provider").toString(), QStringLiteral("claude"));

        // A provider the user picks stays, even when it is not installed.
        desktop.setConversationConfiguration(path, {}, {}, {}, QStringLiteral("codex"));
        QCOMPARE(configuration().value("provider").toString(), QStringLiteral("codex"));
        cursorReady = true;
        desktop.providerStatus()->refresh(true);
        QTRY_VERIFY(faifocode::ProviderRuntimeStatus::readyProvider(
                        desktop.providerStatus()->state(), QStringLiteral("cursor")) ==
                    QStringLiteral("cursor"));
        QCOMPARE(configuration().value("provider").toString(), QStringLiteral("codex"));
    }
};

QTEST_GUILESS_MAIN(DesktopDefaultProviderTest)
#include "DesktopDefaultProviderTest.moc"
