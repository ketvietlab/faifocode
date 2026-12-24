// Runs the helper as Windows PowerShell from the system directory, outside the package and
// outside any job that would end it with FaifoCode. Nothing is written to disk.
#include "Relauncher.h"

#include "RelaunchScript.h"

#include <QCoreApplication>
#include <QTimer>
#include <QUuid>
#include <QWinEventNotifier>

#include <string>
#include <utility>

#include <windows.h>

#include <appmodel.h>

namespace faifocode::store {
namespace {

constexpr int readyTimeoutMs = 30'000;
// Windows 11 24H2, which honours uap17:UpdateWhileInUse.
constexpr DWORD deferringBuild = 26100;

using NameReader = LONG(WINAPI*)(UINT32*, PWSTR);

QString packageString(const NameReader read) {
    UINT32 length = 0;
    if (read(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER)
        return {};
    std::wstring value(length, L'\0');
    if (read(&length, value.data()) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(value.c_str());
}

DWORD windowsBuild() {
    // RtlGetVersion says the real build whatever the program's manifest declares.
    using Reader = LONG(WINAPI*)(OSVERSIONINFOW*);
    const auto read = reinterpret_cast<Reader>(reinterpret_cast<void*>(
        ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    return read != nullptr && read(&version) == 0 ? version.dwBuildNumber : 0;
}

std::optional<RelaunchRequest> thisProcess(const RelaunchTarget target) {
    RelaunchRequest request;
    request.processId = ::GetCurrentProcessId();
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (!::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user))
        return std::nullopt;
    request.processStarted =
        (static_cast<quint64>(created.dwHighDateTime) << 32U) | created.dwLowDateTime;
    request.readyEvent = QStringLiteral("Local\\FaifoCode-relaunch-") +
                         QUuid::createUuid().toString(QUuid::WithoutBraces);
    // The full name is Name_Version_Architecture_Resource_Publisher.
    const QStringList identity = packageString(::GetCurrentPackageFullName).split(u'_');
    if (identity.size() != 5)
        return std::nullopt;
    request.packageName = identity.at(0);
    request.packageVersion = identity.at(1);
    request.packageFamily = packageString(::GetCurrentPackageFamilyName);
    request.packagePath = packageString(::GetCurrentPackagePath);
    // The names in packaging/windows/msix/AppxManifest.xml.in.
    request.applicationId = QStringLiteral("FaifoCode");
    request.engineAlias = QStringLiteral("faifoctl.exe");
    request.engine = target == RelaunchTarget::Engine;
    request.deferred = windowsBuild() >= deferringBuild;
    return request;
}

class WindowsRelauncher final : public Relauncher {
  public:
    explicit WindowsRelauncher(ProcessSpawner spawner) : spawner_(std::move(spawner)) {}
    ~WindowsRelauncher() override { closeHandles(); }

    void start(const RelaunchTarget target, std::function<void(bool)> done) override {
        cancel();
        done_ = std::move(done);
        if (!launch(target)) {
            // Never from inside start(): the caller is still setting up.
            QTimer::singleShot(0, qApp, [this, alive = std::weak_ptr<int>(alive_)] {
                if (!alive.expired())
                    settle(false);
            });
        }
    }

    void cancel() override {
        done_ = {};
        if (process_ != nullptr)
            ::TerminateProcess(process_, 1);
        closeHandles();
    }

  private:
    bool launch(const RelaunchTarget target) {
        const auto request = thisProcess(target);
        if (!request)
            return false;
        const auto script = relaunchScript(*request);
        if (!script)
            return false;
        event_ = ::CreateEventW(nullptr, TRUE, FALSE, request->readyEvent.toStdWString().c_str());
        if (event_ == nullptr)
            return false;
        std::wstring system(MAX_PATH, L'\0');
        const UINT length = ::GetSystemDirectoryW(system.data(), MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return false;
        system.resize(length);
        const std::wstring program = system + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        const std::wstring command =
            L"\"" + program + L"\" -NoProfile -NonInteractive -WindowStyle Hidden -Command \"" +
            script->toStdWString() + L"\"";
        HANDLE started = nullptr;
        const auto create = [&](const quint32 flags) -> qintptr {
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION info{};
            std::wstring line = command; // CreateProcessW may write into it.
            if (!::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE,
                                  CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | flags, nullptr,
                                  system.c_str(), &startup, &info))
                return 0;
            ::CloseHandle(info.hThread);
            // One handle for the spawner to close and one to watch here.
            ::DuplicateHandle(::GetCurrentProcess(), info.hProcess, ::GetCurrentProcess(), &started,
                              0, FALSE, DUPLICATE_SAME_ACCESS);
            return reinterpret_cast<qintptr>(info.hProcess);
        };
        bool launched = false;
        if (spawner_) {
            launched = spawner_(create);
        } else {
            qintptr handle = create(CREATE_BREAKAWAY_FROM_JOB);
            if (handle == 0) // A job that forbids breaking away.
                handle = create(0);
            if (handle != 0) {
                ::CloseHandle(reinterpret_cast<HANDLE>(handle));
                launched = true;
            }
        }
        process_ = started;
        if (!launched || process_ == nullptr)
            return false;
        readyWatch_ = std::make_unique<QWinEventNotifier>(event_);
        exitWatch_ = std::make_unique<QWinEventNotifier>(process_);
        QObject::connect(readyWatch_.get(), &QWinEventNotifier::activated, qApp,
                         [this] { settle(true); });
        QObject::connect(exitWatch_.get(), &QWinEventNotifier::activated, qApp,
                         [this] { settle(false); });
        timeout_ = std::make_unique<QTimer>();
        timeout_->setSingleShot(true);
        QObject::connect(timeout_.get(), &QTimer::timeout, qApp, [this] { settle(false); });
        timeout_->start(readyTimeoutMs);
        return true;
    }

    void settle(const bool ready) {
        const auto done = std::exchange(done_, {});
        // This runs from a notifier's or the timer's signal: stop them, delete them later.
        if (readyWatch_)
            readyWatch_->setEnabled(false);
        if (exitWatch_)
            exitWatch_->setEnabled(false);
        if (timeout_)
            timeout_->stop();
        if (!ready && process_ != nullptr)
            ::TerminateProcess(process_, 1);
        if (done)
            done(ready);
    }

    void closeHandles() {
        readyWatch_.reset();
        exitWatch_.reset();
        timeout_.reset();
        if (event_ != nullptr)
            ::CloseHandle(std::exchange(event_, nullptr));
        if (process_ != nullptr)
            ::CloseHandle(std::exchange(process_, nullptr));
    }

    ProcessSpawner spawner_;
    std::function<void(bool)> done_;
    HANDLE event_{nullptr};
    HANDLE process_{nullptr};
    std::unique_ptr<QWinEventNotifier> readyWatch_;
    std::unique_ptr<QWinEventNotifier> exitWatch_;
    std::unique_ptr<QTimer> timeout_;
    std::shared_ptr<int> alive_{std::make_shared<int>(0)};
};

} // namespace

std::unique_ptr<Relauncher> createRelauncher(ProcessSpawner spawner) {
    return std::make_unique<WindowsRelauncher>(std::move(spawner));
}

} // namespace faifocode::store
