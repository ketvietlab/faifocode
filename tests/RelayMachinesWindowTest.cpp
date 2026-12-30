// specs/003: machines reached through the Relay in the app's window. The machines are
// stand-ins: no relay, no provider. Run with QT_QPA_PLATFORM=offscreen.
#include "FakeMachineBackend.h"
#include "MachineHosts.h"
#include "MachineShell.h"
#include "daemon/FakeSshLink.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/SidebarMachineHeader.h"
#include "workspace/SidebarSections.h"

#include <QAbstractButton>
#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using faifocode::remote::ssh::testing::FakeDaemon;
using faifocode::remote::ssh::testing::FakeLink;
using faifocode::test::FakeMachineBackend;

namespace {

// A Relay link over a stand-in backend that is reachable at once.
class StandInRelayLink final : public LinuxRelayLink {
  public:
    explicit StandInRelayLink(FakeMachineBackend* backend) : backend_(backend) {
        backend->setParent(this);
    }
    remote::MachineBackend* backend() override { return backend_; }
    void connectToRelay() override { backend_->setState(test::State::Connected); }
    void disconnectFromRelay() override {
        backend_->setState(test::State::Offline, QStringLiteral("Disconnected."));
    }
    void endRelayAccess() override { disconnectFromRelay(); }
    [[nodiscard]] int pendingCommands() const override { return 0; }

  private:
    FakeMachineBackend* backend_;
};

SidebarSection sectionOf(const DesktopWindow& window, const QString& id) {
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (section.id == id)
            return section;
    return {};
}

QStringList sectionIds(const DesktopWindow& window) {
    QStringList ids;
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        ids.append(section.id);
    return ids;
}

int rowsOf(const DesktopWindow& window, const QString& id) {
    const auto* list = window.sidebar()->sections()->list(id);
    return list ? static_cast<int>(list->findChildren<faifo::SidebarRow*>().size()) : 0;
}

} // namespace

class RelayMachinesWindowTest final : public QObject {
    Q_OBJECT

    struct Fixture {
        // `remembered`: the identity an earlier run saved for the SSH machine.
        explicit Fixture(const QString& remembered = {}) {
            SshMachineStore saved(store.filePath("machines.json"));
            if (!saved.add({QStringLiteral("alpha"), {}, 0}))
                qFatal("The stand-in machine was not saved.");
            if (!remembered.isEmpty() &&
                !saved.trustFirstIdentity(sshTargetKey({QStringLiteral("alpha"), {}, 0}),
                                          remembered))
                qFatal("The stand-in machine's identity was not saved.");
            daemon.fingerprint = QStringLiteral("key-alpha");
            machines.attachSshBackend(store.filePath("machines.json"),
                                      [this](const SshTarget&) -> std::unique_ptr<SshLink> {
                                          auto made = std::make_unique<FakeLink>(
                                              daemon.server.serverName());
                                          made->autoConnect = sshReachable;
                                          link = made.get();
                                          return made;
                                      });
            machines.attachRelayBackend(
                [this](const QString& relayId) -> std::unique_ptr<LinuxRelayLink> {
                    auto* backend = new FakeMachineBackend(relayId, test::Route::Relay);
                    backend->answer = test::relayHost(&verified);
                    hosts.insert(relayId, backend);
                    return std::make_unique<StandInRelayLink>(backend);
                });
        }
        ~Fixture() {
            QList<QPointer<DesktopWindow>> open;
            for (QWidget* widget : QApplication::topLevelWidgets())
                if (auto* window = qobject_cast<DesktopWindow*>(widget))
                    open.append(window);
            for (const auto& window : open)
                delete window.data();
        }
        DesktopWindow* open() {
            return faifocode::testing::makeShell(theme, machines, windows, {1100, 760});
        }

        bool verified{true};
        bool sshReachable{true};
        QTemporaryDir store;
        FakeDaemon daemon{
            QStringLiteral("faifocode-relay-%1").arg(QCoreApplication::applicationPid())};
        FakeLink* link{};
        QHash<QString, QPointer<FakeMachineBackend>> hosts;
        ThemeManager theme{*qApp};
        LinuxMachines machines;
        MachineWindows windows{machines, [this] { return open(); }};
    };

    static void list(Fixture& fixture, const QList<LinuxRelayListing>& listed) {
        fixture.machines.relay_->setEnabled(true);
        fixture.machines.relay_->setListed(listed);
    }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }
    void init() { QSettings().clear(); }

    void everyRelayMachineListsAtOnceAndOpensInThisWorkbench() {
        Fixture fixture;
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        list(fixture, {{"relay-1", "key-one", "one", {}}, {"relay-2", "key-two", "two", {}}});

        QTRY_VERIFY(rowsOf(*window, "key-one") > 0 && rowsOf(*window, "key-two") > 0);
        QCOMPARE(sectionOf(*window, "key-one").route, SidebarSection::Route::Relay);
        QCOMPARE(sectionOf(*window, "key-one").state, SidebarSection::State::Connected);
        QCOMPARE(window->workbenches().size(), 1);

        emit window->sidebar()->conversationRequested("wt-main", "relay-1", "key-two");
        QTRY_COMPARE(local->openRelaySession("key-two"), QStringLiteral("relay-1"));
        QCOMPARE(window->front(), local);
        QVERIFY(local->openRelaySession("key-one").isEmpty());
        // The other machine keeps its rows.
        QVERIFY(rowsOf(*window, "key-one") > 0);

        // Gone from the listing: its heading goes.
        list(fixture, {{"relay-1", "key-one", "one", {}}});
        QTRY_VERIFY(!sectionIds(*window).contains("key-two"));
    }

    void aMachineWithBothRoutesKeepsOneSectionWhenTheRouteChanges() {
        // Reached in an earlier run, so SSH and the Relay are known to be one machine.
        Fixture fixture(QStringLiteral("key-alpha"));
        fixture.sshReachable = false;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        for (const auto& row : fixture.machines.model()->machines())
            fixture.machines.model()->requestConnect(row.id);
        QTRY_VERIFY(fixture.link);
        fixture.link->setTunnelState(SshTunnel::State::Offline);
        list(fixture, {{"relay-1", "key-alpha", "alpha", {}}, {"relay-2", "key-two", "zulu", {}}});

        // SSH cannot reach it: the Relay stands in, under one heading.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 3);
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Relay);
        QVERIFY(!fixture.windows.openMachine("key-alpha"));
        const QStringList order = sectionIds(*window);
        auto* fold = window->sidebar()
                         ->sections()
                         ->header("key-alpha")
                         ->findChild<QAbstractButton*>("productMachineFold");
        QVERIFY(fold);
        fold->click();

        fixture.link->autoConnect = true;
        fixture.machines.model()->requestSshRoute("key-alpha");
        QTRY_COMPARE(sectionOf(*window, "key-alpha").route, SidebarSection::Route::Ssh);
        QCOMPARE(sectionIds(*window), order);
        QVERIFY(!window->sidebar()->sections()->list("key-alpha")->isVisibleTo(window));
    }

  private:
    QTemporaryDir settings_;
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    RelayMachinesWindowTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "RelayMachinesWindowTest.moc"
