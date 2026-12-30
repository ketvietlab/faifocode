// specs/003: the machines reached over SSH in the app's window — one section and one workbench
// each, built behind the one in front. The machines are stand-ins on local sockets.
// Run with QT_QPA_PLATFORM=offscreen.
#include "MachineShell.h"
#include "daemon/FakeSshLink.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/SidebarSections.h"

#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::remote::ssh;
using faifocode::remote::ssh::testing::FakeDaemon;
using faifocode::remote::ssh::testing::FakeLink;

namespace {

// Three saved machines, each with its own stand-in daemon and link.
struct Machines {
    Machines() {
        SshMachineStore saved(store.filePath("machines.json"));
        for (const char* name : {"alpha", "bravo", "charlie"}) {
            auto daemon =
                std::make_unique<FakeDaemon>(QStringLiteral("faifocode-sidebar-%1-%2")
                                                 .arg(QLatin1String(name))
                                                 .arg(QCoreApplication::applicationPid()));
            daemon->fingerprint = QStringLiteral("key-%1").arg(QLatin1String(name));
            daemons.push_back(std::move(daemon));
            if (!saved.add({QString::fromLatin1(name), {}, 0}))
                qFatal("The stand-in machine was not saved.");
        }
        machines.attachSshBackend(
            store.filePath("machines.json"),
            [this](const SshTarget& target) -> std::unique_ptr<SshLink> {
                const int index = target.alias == "alpha" ? 0 : target.alias == "bravo" ? 1 : 2;
                auto link = std::make_unique<FakeLink>(daemons[index]->server.serverName());
                links[index] = link.get();
                return link;
            });
    }
    ~Machines() {
        // Deleting a window takes other top levels with it: collect the windows first.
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
    void connectAll() {
        for (const auto& row : machines.model()->machines())
            machines.model()->requestConnect(row.id);
    }
    static QString id(const char* name) {
        return QStringLiteral("key-%1").arg(QLatin1String(name));
    }
    [[nodiscard]] bool built() const {
        return windows.machineWindow(id("alpha")) && windows.machineWindow(id("bravo")) &&
               windows.machineWindow(id("charlie"));
    }

    QTemporaryDir store;
    std::vector<std::unique_ptr<FakeDaemon>> daemons;
    FakeLink* links[3]{};
    ThemeManager theme{*qApp};
    LinuxMachines machines;
    MachineWindows windows{machines, [this] { return open(); }};
};

SidebarSection sectionOf(const DesktopWindow& window, const QString& id) {
    for (const SidebarSection& section : window.sidebar()->sections()->sections())
        if (section.id == id)
            return section;
    return {};
}

bool shownIn(const DesktopWindow& window, const char* name) {
    auto* part = window.sidebar()->findChild<QWidget*>(QLatin1String(name));
    return part != nullptr && part->isVisibleTo(window.sidebar());
}

// The flat list alone: no machine picker, and no row asking for a first machine.
bool listOnly(const DesktopWindow& window) {
    return !shownIn(window, "productMachineSelect") && !shownIn(window, "productConnectMachine");
}

// With FAIFOCODE_E2E_SCREENSHOTS set, what the sidebar looks like at its narrowest.
void screenshot(DesktopWindow& window, ThemeManager& theme) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty())
        return;
    window.sidebar()->setSidebarWidth(window.sidebar()->narrowestSidebarWidth());
    for (const bool dark : {false, true}) {
        theme.setMode(dark ? ThemeManager::Mode::Dark : ThemeManager::Mode::Light);
        QTest::qWait(300);
        window.grab().save(
            QDir(folder).filePath(dark ? "shared-sidebar-dark.png" : "shared-sidebar-light.png"));
    }
    theme.setMode(ThemeManager::Mode::Light);
}

} // namespace

class MachineSidebarWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void connectingBuildsWorkbenchesBehindTheFrontOne() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        // Offline at launch: a heading each, and no workbench.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 4);
        QCOMPARE(window->workbenches().size(), 1);
        QVERIFY(!fixture.windows.openMachine(window->sidebar()->sections()->sections().at(1).id));

        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        QCOMPARE(window->workbenches().size(), 4);
        QCOMPARE(window->front(), local);
        int shells = 0;
        for (QWidget* widget : QApplication::topLevelWidgets())
            shells += qobject_cast<DesktopWindow*>(widget) != nullptr ? 1 : 0;
        QCOMPARE(shells, 1);
    }

    void anSshMachineNeverBringsThePickerOrTheConnectRow() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        const QString id = Machines::id("alpha");
        // At launch, before any machine connected.
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 4);
        QVERIFY(listOnly(*window));
        // Picking one that has no workbench yet opens Connections and picks nothing.
        local->selectMachine(window->sidebar()->sections()->sections().at(1).id);
        QVERIFY(listOnly(*window));

        for (FakeLink* link : fixture.links)
            link->autoConnect = false;
        fixture.connectAll();
        for (FakeLink* link : fixture.links)
            link->setTunnelState(SshTunnel::State::Connecting);
        // Until the host key is verified a section goes by the saved target's id.
        QTRY_COMPARE(window->sidebar()->sections()->sections().at(1).state,
                     SidebarSection::State::Connecting);
        QVERIFY(listOnly(*window)); // connecting
        for (FakeLink* link : fixture.links) {
            link->autoConnect = true;
            link->open();
        }
        QTRY_VERIFY(fixture.built());
        QVERIFY(listOnly(*window)); // connected
        screenshot(*window, fixture.theme);

        fixture.links[0]->autoConnect = false;
        fixture.links[0]->setTunnelState(SshTunnel::State::Offline);
        QTRY_VERIFY(sectionOf(*window, id).state != SidebarSection::State::Connected);
        QVERIFY(listOnly(*window)); // lost

        QList<LinuxMachine> rows = fixture.machines.model()->machines();
        for (LinuxMachine& row : rows)
            if (row.id == id)
                row.name = QStringLiteral("renamed");
        fixture.machines.model()->setMachines(rows);
        QTRY_COMPARE(sectionOf(*window, id).name, QStringLiteral("renamed"));
        QVERIFY(listOnly(*window));

        // The last machine removed: the row comes back.
        for (const char* name : {"alpha", "bravo", "charlie"})
            fixture.machines.model()->requestRemove(Machines::id(name));
        QTRY_COMPARE(window->sidebar()->sections()->sections().size(), 1);
        QTRY_VERIFY(shownIn(*window, "productConnectMachine"));
        QVERIFY(!shownIn(*window, "productMachineSelect"));
    }

    void switchingKeepsEveryWorkbench() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());

        const QStringList ids{Machines::id("alpha"), Machines::id("bravo"),
                              Machines::id("charlie")};
        QList<MainWindow*> first;
        for (const QString& id : ids)
            first.append(fixture.windows.machineWindow(id));
        for (int turn = 0; turn < 50; ++turn) {
            const int index = turn % 3;
            QVERIFY(fixture.windows.openMachine(ids[index]));
            QCOMPARE(window->front(), first[index]);
            QVERIFY(window->windowTitle().contains(first[index]->windowMachine().name));
        }
        QCOMPARE(window->workbenches().size(), 4);
        for (const auto& daemon : fixture.daemons)
            QCOMPARE(daemon->hellos, 1);
    }

    void oneMachineAwayLeavesTheOthers() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QPointer<MainWindow> away = fixture.windows.machineWindow(Machines::id("alpha"));

        fixture.links[0]->autoConnect = false;
        fixture.links[0]->setTunnelState(SshTunnel::State::Offline);
        QTRY_VERIFY(sectionOf(*window, Machines::id("alpha")).state !=
                    SidebarSection::State::Connected);
        QCOMPARE(sectionOf(*window, Machines::id("bravo")).state, SidebarSection::State::Connected);
        QCOMPARE(fixture.windows.machineWindow(Machines::id("alpha")), away.data());
        // Still opens, on its last rows.
        QVERIFY(fixture.windows.openMachine(Machines::id("alpha")));
        QCOMPARE(window->front(), away.data());
    }

    void aSecondWindowShowsTheHolderAndTakesOver() {
        Machines fixture;
        fixture.machines.start();
        const QPointer<DesktopWindow> first =
            faifocode::testing::shellOf(*fixture.windows.showThisMac());
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");

        DesktopWindow* second = fixture.open();
        second->show();
        QCOMPARE(sectionOf(*second, id).state, SidebarSection::State::Elsewhere);
        QCOMPARE(second->workbenches().size(), 1);
        emit second->sidebar()->sections()->showWindowRequested(id);
        QCOMPARE(first->front(), fixture.windows.machineWindow(id));

        QVERIFY(first->close());
        QTRY_VERIFY(second->workbench(id) != nullptr);
        QTRY_VERIFY(fixture.built());
        QCOMPARE(sectionOf(*second, id).state, SidebarSection::State::Connected);
        for (const auto& daemon : fixture.daemons)
            QCOMPARE(daemon->hellos, 1);
    }

    void aRemovedMachineLosesItsSectionAndWorkbench() {
        Machines fixture;
        fixture.machines.start();
        MainWindow* local = fixture.windows.showThisMac();
        DesktopWindow* window = faifocode::testing::shellOf(*local);
        fixture.connectAll();
        QTRY_VERIFY(fixture.built());
        const QString id = Machines::id("alpha");
        const QPointer<MainWindow> workbench = fixture.windows.machineWindow(id);
        QVERIFY(fixture.windows.openMachine(id));

        fixture.machines.model()->requestRemove(id);
        QTRY_VERIFY(workbench == nullptr);
        QCOMPARE(window->front(), local);
        QVERIFY(window->sidebar()->sections()->list(id) == nullptr);
        QCOMPARE(window->workbenches().size(), 3);
    }

  private:
    QTemporaryDir settings_;
};

QTEST_MAIN(MachineSidebarWindowTest)
#include "MachineSidebarWindowTest.moc"
