// The card of an Atlas link in a machine window's conversation: what it says when the engine there
// is too old, while the connection is lost, and afterwards.
#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "daemon/FakeSshLink.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"

#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode;
using namespace faifocode::remote::ssh;

class MachineAtlasCardTest final : public QObject {
    Q_OBJECT

    QTemporaryDir settings_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("conversation-worktrees.sqlite").toUtf8());
        // Never the engine this computer may be running.
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void aCardFollowsTheEngineAndTheConnection() {
        const QString name =
            QStringLiteral("faifocode-atlas-card-%1").arg(QCoreApplication::applicationPid());
        testing::FakeDaemon daemon(name);
        const QJsonObject app{{"path", "design/app.ketatlas/atlas.json"},
                              {"title", "App"},
                              {"screens", 3},
                              {"flow_count", 1}};
        daemon.answers["fs.find_bundles"] = {{"ok", true}, {"bundles", QJsonArray{app}}};

        const SshTarget target{"devbox", "dev", 2222};
        SshMachineStore store(settings_.filePath("machines.json"));
        QVERIFY(store.add(target));
        auto owned = std::make_unique<testing::FakeLink>(name);
        auto* link = owned.get();
        SshMachineBackend backend(target, &store, std::move(owned));
        backend.connectToHost();
        const auto ready = [&backend] {
            return backend.daemonClient() != nullptr && backend.daemonClient()->isReady();
        };
        QTRY_VERIFY(ready());
        ThemeManager theme(*qApp);
        MainWindow window(theme, WindowMachine{"fp-card", "devbox", backend.daemonClient()});
        auto* chat = window.findChild<AgentWorkspaceView*>("agentWorkspaceView");
        QVERIFY(chat != nullptr);
        const auto card = [chat](const QString& bundle) {
            // No conversation is open here to name the agent's worktree, and the window forgets it
            // when its folders are listed again.
            if (!chat->executionCheckoutKnown())
                chat->setExecutionBranch("work", "/home/dev/app");
            return chat->inspectAtlasResult(bundle + "/atlas.json");
        };
        const auto says = [&card](const QString& bundle) {
            return card(bundle).value("error").toString();
        };
        const QString known = QStringLiteral("design/app.ketatlas");
        const QString unread = QStringLiteral("design/later.ketatlas");
        const auto lose = [&] {
            link->autoConnect = false;
            link->dropConnection();
            return QTest::qWaitFor([&] { return !ready(); });
        };
        const auto comeBack = [&] {
            link->autoConnect = true;
            backend.connectToHost();
            return QTest::qWaitFor(ready);
        };

        // An engine from before Atlas: the card and its action say what to do.
        QTRY_COMPARE(says(known), "Update FaifoEngine on this machine.");
        QVERIFY(!card(known).value("available").toBool());
        QSignalSpy refused(chat, &AgentWorkspaceView::composerErrorOccurred);
        chat->openAtlasResult(known + "/atlas.json", false);
        QCOMPARE(refused.size(), 1);
        QCOMPARE(refused.first().first().toString(), "Update FaifoEngine on this machine.");
        QVERIFY(!daemon.requests.contains("fs.find_bundles"));

        // Updated there: the card is told to look again when the connection is back.
        QVERIFY(lose());
        daemon.features.append(QStringLiteral("fs.bundles/1"));
        QSignalSpy changed(chat, &AgentWorkspaceView::atlasResultsChanged);
        QVERIFY(comeBack());
        QTRY_VERIFY(!changed.isEmpty());
        QTRY_VERIFY(card(known).value("available").toBool());
        QCOMPARE(card(known).value("title").toString(), "App");
        QCOMPARE(card(known).value("screens").toInt(), 3);

        // The connection is lost: what was read stays, and what was not says why.
        QVERIFY(lose());
        QTRY_COMPARE(says(unread), "devbox is not connected.");
        QVERIFY(card(known).value("available").toBool());

        // Back again, and both are read from the machine as it is now.
        daemon.answers["fs.find_bundles"] = {{"ok", true}, {"bundles", QJsonArray{}}};
        changed.clear();
        QVERIFY(comeBack());
        QTRY_VERIFY(!changed.isEmpty());
        const QString missing = QStringLiteral("Atlas manifest is missing, invalid or too large.");
        QTRY_COMPARE(says(unread), missing);
        QTRY_COMPARE(says(known), missing);
    }
};

QTEST_MAIN(MachineAtlasCardTest)
#include "MachineAtlasCardTest.moc"
