// SPDX-License-Identifier: MPL-2.0
#pragma once

// A Linux machine's own window over SshFixture's loopback sshd, for tests of what it shows.
#include "DaemonClient.h"
#include "FaifoSidebarTree.h"
#include "LoopbackDaemon.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxSshMachines.h"
#include "ssh/SshMachineBackend.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QtTest>

#include <memory>

namespace faifocode::remote::ssh::testing {

inline QByteArray git(const QString& worktree, const QStringList& arguments) {
    QProcess process;
    process.start("git", QStringList{"-C", worktree, "-c", "user.name=Machine Test", "-c",
                                     "user.email=test@example.invalid"} +
                             arguments);
    process.waitForFinished();
    return process.readAllStandardOutput().trimmed();
}

// A machine in the app's one set, connected over the fixture's sshd, with a This Mac window and
// the machine's own window.
struct OpenedMachine {
    OpenedMachine(const QString& store, LinuxSshMachines::LinkFactory link,
                  const QString& workspace) {
        QObject::connect(&machines, &LinuxMachines::machinesChanged, &windows,
                         [this](const QStringList& ids, const QStringList&) { listed = ids; });
        machines.attachSshBackend(store, std::move(link));
        mac = windows.showThisMac();
        mac->openFolder(workspace);
    }
    ~OpenedMachine() {
        delete remote.data();
        delete mac.data();
    }
    bool open() {
        if (listed.isEmpty() || !windows.openMachine(listed.first()))
            return false;
        remote = windows.machineWindow(listed.first());
        return remote != nullptr && remote->windowMachine().daemon != nullptr &&
               remote->windowMachine().daemon->isReady();
    }

    ThemeManager theme{*qApp};
    LinuxMachines machines;
    MachineWindows windows{machines, [this](const WindowMachine& machine) {
                               auto* window = new MainWindow(theme, machine);
                               window->setAttribute(Qt::WA_DeleteOnClose);
                               window->useLinuxMachines(&machines);
                               window->resize(1100, 760);
                               return window;
                           }};
    QStringList listed;
    QPointer<MainWindow> mac;
    QPointer<MainWindow> remote;
};

// One conversation of the machine, as the user opens it from the sidebar.
inline void openConversation(MainWindow& window, const QString& worktree,
                             const QString& prompt = QStringLiteral("continue")) {
    bool done = false;
    QString failure;
    window.windowMachine().daemon->call("session.start_turn",
                                        {{"worktree_path", worktree}, {"prompt", prompt}}, {}, -1,
                                        [&](const QJsonObject&, const QString& error) {
                                            done = true;
                                            failure = error;
                                        });
    QTRY_VERIFY_WITH_TIMEOUT(done, patience);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    const auto row = [&window, &prompt]() -> faifo::SidebarRow* {
        for (auto* candidate : window.findChildren<faifo::SidebarRow*>())
            if (candidate->isVisibleTo(&window) && candidate->text() == prompt)
                return candidate;
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(row() != nullptr, patience);
    QTest::mouseClick(row(), Qt::LeftButton);
    auto* agent = window.findChild<AgentWorkspaceView*>("agentWorkspaceView");
    QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), worktree, patience);
}

inline LinuxSshMachines::LinkFactory over(const SshFixture& fixture) {
    return [&fixture](const SshTarget& target) {
        return std::make_unique<SshTunnelLink>(target, fixture.options());
    };
}

} // namespace faifocode::remote::ssh::testing
