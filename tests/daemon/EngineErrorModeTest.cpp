#include "agents/AgentToolLaunch.h"

#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QtTest>

#include <qt_windows.h>
#include <winternl.h>

namespace agent_tools = faifocode::daemon::agent_tools;

namespace {
// The kernel's copy of a process's error mode, the only way to read another process's.
ULONG errorModeOf(HANDLE process) {
    using Query = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    const auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    constexpr ULONG processDefaultHardErrorMode = 12;
    ULONG mode = 0;
    if (query == nullptr ||
        query(process, processDefaultHardErrorMode, &mode, sizeof(mode), nullptr) < 0)
        return ~0UL;
    return mode;
}
} // namespace

class EngineErrorModeTest final : public QObject {
    Q_OBJECT

  private slots:
    // Whatever started the engine, a broken CLI file must fail its launch, not open a dialog
    // that blocks the engine until someone answers it.
    void theEngineTurnsTheDialogOffWhenItsParentLeftItOn() {
        const UINT previous = SetErrorMode(0);
        const auto restore = qScopeGuard([previous] { SetErrorMode(previous); });
        const ULONG dialogsOn = errorModeOf(GetCurrentProcess());
        QVERIFY(dialogsOn != ~0UL);

        QProcess engine;
        const auto stop = qScopeGuard([&engine] {
            engine.kill();
            engine.waitForFinished();
        });
        // The MCP bridge is the same executable and waits for its input, so it stays to be read.
        // It connects only for a request, and none is sent.
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(agent_tools::socketVariable, QStringLiteral("faifocode-test-unused"));
        environment.insert(agent_tools::tokenVariable, QStringLiteral("token"));
        engine.setProcessEnvironment(environment);
        engine.start(FAIFOENGINE_TEST_EXECUTABLE, {QStringLiteral("--mcp-agents")});
        QVERIFY(engine.waitForStarted());
        const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                          static_cast<DWORD>(engine.processId()));
        QVERIFY(handle != nullptr);
        const auto close = qScopeGuard([handle] { CloseHandle(handle); });
        // QProcess children inherit the mode, so this reads as on until main has run. A failing
        // QTRY waits twice as long again, which must still end inside ctest's 300 s.
        ULONG mode = ~0UL;
        QTRY_VERIFY_WITH_TIMEOUT((mode = errorModeOf(handle), mode != ~0UL && mode != dialogsOn),
                                 60000);
        QCOMPARE(engine.state(), QProcess::Running);
    }
};

QTEST_GUILESS_MAIN(EngineErrorModeTest)
#include "EngineErrorModeTest.moc"
