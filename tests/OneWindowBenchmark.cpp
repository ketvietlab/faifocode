// specs/003 measurements (plan, quality gate 4): switching, memory and idle work of the one
// window, with stand-in engines and a long conversation on every machine. Run by hand in a
// Release build, on a real display: FAIFOCODE_BENCH_MACHINES=0 (this computer alone) or 3.
#include "MachineShell.h"
#include "ProcessCpuTime.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "daemon/FakeSshLink.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSections.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QQuickItem>
#include <QQuickView>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cstdio>
#ifdef Q_OS_MACOS
#include <libproc.h>
#include <unistd.h>
#endif

using namespace faifocode;
using namespace faifocode::remote::ssh;
using faifocode::remote::ssh::testing::FakeDaemon;
using faifocode::remote::ssh::testing::FakeLink;

namespace {

constexpr int kTurns = 200;
const QString kRepository = QStringLiteral("/home/dev/app");

double footprintMb() {
#if defined(Q_OS_MACOS)
    rusage_info_v4 usage{};
    proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&usage));
    return static_cast<double>(usage.ri_phys_footprint) / (1024.0 * 1024.0);
#else
    QFile file(QStringLiteral("/proc/self/status"));
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    for (const QByteArray& line : file.readAll().split('\n'))
        if (line.startsWith("VmRSS:"))
            return line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
    return 0;
#endif
}

void serveLongConversation(FakeDaemon& daemon, const QString& session) {
    daemon.takes = [](QLocalSocket* socket, const QJsonObject& request) {
        if (request.value("message_type").toString() != "workspace.list")
            return false;
        FakeDaemon::answer(
            socket, request,
            {{"ok", true},
             {"workspaces", QJsonArray{QJsonObject{{"path", kRepository}, {"available", true}}}}});
        return true;
    };
    daemon.answers["session.list"] = {
        {"ok", true},
        {"transcript_window_version", 1},
        {"sessions", QJsonArray{QJsonObject{{"session_id", session},
                                            {"worktree_path", kRepository},
                                            {"conversation_path", kRepository},
                                            {"number", "4821"},
                                            {"title", "A long conversation"},
                                            {"session_generation", 1},
                                            {"state", "completed"},
                                            {"last_event_cursor", 3 * kTurns}}}}};
    QJsonArray events;
    qint64 cursor = 0;
    const auto append = [&](const char* type, const int turn, const QJsonObject& payload) {
        events.append(QJsonObject{{"event_type", type},
                                  {"cursor", ++cursor},
                                  {"session_id", session},
                                  {"session_generation", 1},
                                  {"turn_sequence", turn},
                                  {"payload", payload}});
    };
    const QString answer =
        QStringLiteral("## Result\n\nThe change is in `src/app.cpp`.\n\n- one thing\n- another\n\n"
                       "```cpp\nint main() { return 0; }\n```\n")
            .repeated(3);
    for (int turn = 1; turn <= kTurns; ++turn) {
        const QString id = QStringLiteral("m%1").arg(turn);
        append("user.message", turn, {{"text", QStringLiteral("Question %1").arg(turn)}});
        append("item.completed", turn,
               {{"item_id", id},
                {"item", QJsonObject{{"type", "agentMessage"},
                                     {"id", id},
                                     {"phase", "final_answer"},
                                     {"text", answer}}}});
        append("turn.completed", turn, {{"status", "completed"}});
    }
    // A page holds at most 128 events: the newest ones, with older history behind them.
    while (events.size() > 126)
        events.removeFirst();
    daemon.answers["session.transcript_window"] = {{"ok", true},
                                                   {"transcript_window_version", 1},
                                                   {"session_id", session},
                                                   {"session_generation", 1},
                                                   {"events", events},
                                                   {"has_more_before", true},
                                                   {"before_cursor",
                                                    events.first().toObject().value("cursor")},
                                                   {"snapshot_cursor", cursor},
                                                   {"projection_revision", 1},
                                                   {"current_turn_sequence", kTurns},
                                                   {"state", "ready"},
                                                   {"pending_approvals", QJsonArray{}}};
}

AgentWorkspaceView* agentOf(const MainWindow* workbench) {
    return workbench->findChild<AgentWorkspaceView*>(QStringLiteral("agentWorkspaceView"));
}

bool openConversation(DesktopWindow& window, MainWindow* bench, const QString& machine,
                      const QString& session) {
    AgentSessionManager* manager = nullptr;
    QString id;
    if (!QTest::qWaitFor(
            [&] {
                manager = bench->findChild<AgentSessionManager*>();
                if (manager == nullptr)
                    return false;
                for (const QVariant& each : manager->conversations(kRepository))
                    if (each.toMap().value("sessionId").toString() == session)
                        id = each.toMap().value("id").toString();
                return !id.isEmpty() && window.sidebar()->sections()->list(machine) != nullptr;
            },
            15000)) {
        std::printf("no conversation for %s: manager %d, listed %d\n", qPrintable(machine),
                    manager != nullptr, !id.isEmpty());
        std::fflush(stdout);
        return false;
    }
    emit window.sidebar()->sections()->list(machine)->conversationRequested(kRepository, id,
                                                                            machine);
    if (!QTest::qWaitFor([&] { return manager->activeConversationId(kRepository) == id; }, 15000))
        return false;
    // The figures are for a long conversation: it has to be in the transcript.
    int rows = 0;
    const bool filled = QTest::qWaitFor(
        [&] {
            auto* root = agentOf(bench)->quickView()->rootObject();
            const auto* transcript = root->findChild<QObject*>(QStringLiteral("agentTranscript"));
            rows = transcript != nullptr ? transcript->property("count").toInt() : 0;
            return rows > 20;
        },
        15000);
    std::printf("transcript rows, %s: %d\n", qPrintable(machine), rows);
    return filled;
}

} // namespace

class OneWindowBenchmark final : public QObject {
    Q_OBJECT

  private slots:
    void measure() {
        QTemporaryDir settings;
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        const int count = qEnvironmentVariableIntValue("FAIFOCODE_BENCH_MACHINES");
        const QStringList names = QStringList{"alpha", "bravo", "charlie"}.mid(0, count);

        FakeDaemon local(
            QStringLiteral("faifocode-bench-local-%1").arg(QCoreApplication::applicationPid()));
        serveLongConversation(local, "s-local");
        const QString token = settings.filePath("local.token");
        QFile file(token);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(faifocode::remote::ssh::testing::token);
        file.close();
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        qputenv("FAIFOCODE_DAEMON_SOCKET", local.server.fullServerName().toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());

        std::vector<std::unique_ptr<FakeDaemon>> daemons;
        const QString saved = settings.filePath("machines.json");
        {
            SshMachineStore store(saved);
            for (const QString& name : names) {
                auto daemon =
                    std::make_unique<FakeDaemon>(QStringLiteral("faifocode-bench-%1-%2")
                                                     .arg(name)
                                                     .arg(QCoreApplication::applicationPid()));
                daemon->fingerprint = "key-" + name;
                serveLongConversation(*daemon, "s-" + name);
                daemons.push_back(std::move(daemon));
                QVERIFY(store.add({name, {}, 0}));
            }
        }
        ThemeManager theme{*qApp};
        LinuxMachines machines;
        QPointer<DesktopWindow> window;
        MachineWindows windows{
            machines,
            [&] { return faifocode::testing::makeShell(theme, machines, windows, {1400, 900}); }};
        machines.attachSshBackend(saved, [&](const SshTarget& target) -> std::unique_ptr<SshLink> {
            return std::make_unique<FakeLink>(
                daemons[names.indexOf(target.alias)]->server.serverName());
        });
        machines.start();
        MainWindow* first = windows.showThisMac();
        window = faifocode::testing::shellOf(*first);
        first->openFolder(settings.path());
        QVERIFY(openConversation(*window, first, "local", "s-local"));
        QTest::qWait(5000);
        const double alone = footprintMb();
        std::printf("footprint, this computer with its conversation: %.0f MB\n", alone);

        for (const auto& row : machines.model()->machines())
            machines.model()->requestConnect(row.id);
        QTRY_COMPARE_WITH_TIMEOUT(window->workbenches().size(), count + 1, 30000);
        QTest::qWait(5000);
        const double behind = footprintMb();
        QList<MainWindow*> benches{first};
        QStringList ids{"local"};
        QStringList sessions{"s-local"};
        for (const QString& name : names) {
            ids.append("key-" + name);
            sessions.append("s-" + name);
            benches.append(windows.machineWindow(ids.constLast()));
        }
        if (count > 0) {
            std::printf("never shown, per machine: %.0f MB (limit 50)\n", (behind - alone) / count);
            for (int index = 1; index <= count; ++index)
                QVERIFY(openConversation(*window, benches[index], ids[index], sessions[index]));
            QTest::qWait(5000);
            const double shown = footprintMb();
            std::printf("shown, per machine: %.0f MB (limit 130); total %.0f MB\n",
                        (shown - alone) / count, shown);

            QList<double> times;
            for (int turn = 1; turn <= 100; ++turn) {
                MainWindow* bench = benches[turn % benches.size()];
                auto* view = agentOf(bench)->quickView();
                bool framed = false;
                const auto connection =
                    connect(view, &QQuickWindow::frameSwapped, this, [&framed] { framed = true; });
                QElapsedTimer timer;
                timer.start();
                window->showWorkbench(bench);
                const double raised = static_cast<double>(timer.nsecsElapsed()) / 1e6;
                window->repaint();
                view->update();
                while (!framed && timer.elapsed() < 1000)
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                times.append(static_cast<double>(timer.nsecsElapsed()) / 1e6);
                disconnect(connection);
                // A slow switch, so that its cause can be told apart from the machine's load.
                if (times.constLast() > 60)
                    std::printf("slow switch %d to %s: %.1f ms, %.1f ms of it showing\n", turn,
                                qPrintable(ids[turn % benches.size()]), times.constLast(), raised);
                QVERIFY2(framed, "No frame after a switch: run on a real, unlocked display.");
                QTest::qWait(50);
            }
            std::sort(times.begin(), times.end());
            std::printf("switch to first frame, %lld times: median %.1f ms (limit 50), "
                        "p95 %.1f ms, max %.1f ms (limit 100)\n",
                        static_cast<long long>(times.size()), times[times.size() / 2],
                        times[times.size() * 95 / 100], times.constLast());
        }

        window->showWorkbench(first);
        QTest::qWait(10000);
        QList<int> frames(benches.size(), 0);
        for (int index = 0; index < benches.size(); ++index)
            connect(agentOf(benches[index])->quickView(), &QQuickWindow::frameSwapped, this,
                    [&frames, index] { ++frames[index]; });
        const auto cpuStart = faifocode::testing::processCpuMilliseconds();
        QVERIFY(cpuStart.has_value());
        QTest::qWait(60000);
        const auto cpuEnd = faifocode::testing::processCpuMilliseconds();
        QVERIFY(cpuEnd.has_value());
        const double seconds = (*cpuEnd - *cpuStart) / 1000.0;
        for (int index = 0; index < benches.size(); ++index)
            std::printf("frames in 60 s, %s%s: %d\n", qPrintable(ids[index]),
                        index == 0 ? " (in front)" : " (behind, limit 0)", frames[index]);
        std::printf("idle CPU time in 60 s: %.2f s\n", seconds);
        std::fflush(stdout);
        delete window.data();
    }
};

QTEST_MAIN(OneWindowBenchmark)
#include "OneWindowBenchmark.moc"
