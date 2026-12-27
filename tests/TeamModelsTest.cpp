// The model list after a provider is set up while the app runs: Claude is not in the package, so
// the app often starts before it is installed. The real AgentSessionManager over a fake daemon,
// with the team dialogs following its list as MainWindow opens them. No provider is started.
#include "teams/TeamModels.h"
#include "FakeSshLink.h"
#include "agent/AgentSessionManager.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderRuntimeStatus.h"
#include "ssh/SshMachineStore.h"
#include "teams/TeamAgentDialog.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamProviderDialog.h"

#include "FaifoSelect.h"

#include <QJsonArray>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace faifocode;
using remote::ssh::SshMachineBackend;
using remote::ssh::SshMachineStore;
using remote::ssh::SshTarget;
using remote::ssh::testing::FakeDaemon;
using remote::ssh::testing::FakeLink;

namespace {

QJsonObject model(const char* provider, const char* id, const char* name) {
    return {{"provider", provider},
            {"model", id},
            {"displayName", name},
            {"defaultReasoningEffort", "high"},
            {"supportedReasoningEfforts", QJsonArray{QJsonObject{{"reasoningEffort", "high"}}}}};
}

QJsonObject status(const char* provider, const bool ready) {
    return {{"provider", provider},
            {"status", ready ? "supported" : "missing"},
            {"capabilities", QJsonArray{}},
            {"readiness", QJsonObject{{"state", ready ? "ready" : "missing"}}}};
}

const QJsonObject codex = model("codex", "gpt-5", "GPT-5");
const QJsonObject opus = model("claude", "claude-opus-5-6", "Opus 5.6");

QJsonObject codexTeam() {
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", "/repo"},
            {"members", QJsonArray{QJsonObject{{"session_id", "lead"},
                                               {"role", "leader"},
                                               {"name", "Lead"},
                                               {"number", "11"},
                                               {"provider", "codex"},
                                               {"idle", true}}}}};
}

struct App final {
    QTemporaryDir directory;
    QString name{QStringLiteral("faifocode-models-%1").arg(QCoreApplication::applicationPid())};
    FakeDaemon daemon{name};
    std::unique_ptr<SshMachineStore> store;
    std::unique_ptr<SshMachineBackend> backend;
    std::unique_ptr<CodexAppServer> server;
    std::unique_ptr<AgentSessionManager> agents;

    void claude(const bool installed) {
        daemon.answers["provider.runtime_status"] = {
            {"ok", true},
            {"providers", QJsonArray{status("codex", true), status("claude", installed)}}};
        daemon.answers["provider.models"] = {
            {"ok", true}, {"data", installed ? QJsonArray{codex, opus} : QJsonArray{codex}}};
    }
    // The app starts while the machine has no Claude.
    bool start() {
        daemon.features.append("provider.runtime_status");
        claude(false);
        const SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        backend = std::make_unique<SshMachineBackend>(target, store.get(),
                                                      std::make_unique<FakeLink>(name));
        backend->connectToHost();
        if (!QTest::qWaitFor([this] {
                return backend->connectionState() ==
                       remote::MachineBackend::ConnectionState::Connected;
            }))
            return false;
        server = std::make_unique<CodexAppServer>(backend->daemonClient());
        agents = std::make_unique<AgentSessionManager>(server.get());
        agents->providerStatus()->refresh();
        return QTest::qWaitFor([this] {
            return agents->models().size() == 1 && agents->providerStatus()->hasSetup("claude");
        });
    }
    [[nodiscard]] QStringList models() const {
        QStringList names;
        for (const QVariant& value : agents->models())
            names.append(value.toMap().value("displayName").toString());
        return names;
    }
};

bool offered(const TeamAgentChooser* chooser, const QString& provider) {
    const auto* items = qobject_cast<QStandardItemModel*>(chooser->providers()->model());
    return items->item(chooser->providers()->findData(provider))->isEnabled();
}

} // namespace

class TeamModelsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // The reported bug: Claude is installed after the app started, then Change provider… opens.
    void claudeInstalledWhileTheAppRunsIsListed() {
        App app;
        QVERIFY(app.start());
        QCOMPARE(app.models(), QStringList{"GPT-5"});

        app.claude(true);
        app.agents->providerStatus()->refresh();
        QTRY_COMPARE(app.models(), (QStringList{"GPT-5", "Opus 5.6"}));

        // Nothing changes anymore, so nothing is read again.
        const auto reads = app.daemon.requests.count("provider.models");
        QSignalSpy checked(app.agents->providerStatus(), &ProviderRuntimeStatus::checked);
        app.agents->providerStatus()->refresh(true);
        QTRY_COMPARE(checked.size(), 1);
        QCOMPARE(app.daemon.requests.count("provider.models"), reads);

        TeamDirectory teams;
        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog =
            TeamProviderForm::present(&window, &teams, codexTeam(), app.agents->models());
        const auto* chooser = dialog->findChild<TeamProviderForm*>()->chooser();
        QVERIFY(offered(chooser, "claude"));
        QCOMPARE(chooser->agent().model, QStringLiteral("claude-opus-5-6"));
        QCOMPARE(chooser->modelSelect()->currentText(), QStringLiteral("Opus 5.6"));
        dialog->reject();
    }

    // The app has not noticed the install yet: the dialog asks, and changes while it is open.
    void anOpenDialogTakesTheNewList() {
        App app;
        QVERIFY(app.start());
        app.claude(true);

        TeamDirectory teams;
        QWidget window;
        window.resize(1024, 640);
        window.show();
        auto* dialog =
            TeamProviderForm::present(&window, &teams, codexTeam(), app.agents->models());
        const auto* chooser = dialog->findChild<TeamProviderForm*>()->chooser();
        QVERIFY(!offered(chooser, "claude"));
        team_dialogs::followModels<TeamProviderForm>(dialog, app.agents.get());
        QTRY_VERIFY(offered(chooser, "claude"));
        // Its own suggestion, away from the team's provider, follows too.
        QCOMPARE(chooser->agent().model, QStringLiteral("claude-opus-5-6"));
        dialog->reject();
    }

    // The list being read when Claude becomes ready was asked for too early: it is read again,
    // and the old one stays until then.
    void aListOnItsWayIsReadAgain() {
        App app;
        QVERIFY(app.start());
        app.daemon.heldOperation = "provider.models";
        app.agents->loadModels();
        QTRY_COMPARE(app.daemon.held.size(), 1);
        QCOMPARE(app.models(), QStringList{"GPT-5"});

        app.claude(true);
        app.agents->providerStatus()->refresh();
        QTRY_VERIFY(!app.agents->providerStatus()->hasSetup("claude"));
        const auto [socket, request] = app.daemon.held.takeFirst();
        app.daemon.heldOperation.clear();
        FakeDaemon::answer(socket, request, {{"ok", true}, {"data", QJsonArray{codex}}});
        QTRY_COMPARE(app.models(), (QStringList{"GPT-5", "Opus 5.6"}));
    }

    void aFailedReadKeepsTheList() {
        App app;
        QVERIFY(app.start());
        app.daemon.answers["provider.models"] = {{"ok", false}, {"error_message", "no"}};
        QSignalSpy loaded(app.agents.get(), &AgentSessionManager::modelsLoaded);
        app.agents->loadModels();
        QTRY_COMPARE(loaded.size(), 1);
        QCOMPARE(app.models(), QStringList{"GPT-5"});
    }
};

QTEST_MAIN(TeamModelsTest)
#include "TeamModelsTest.moc"
