// The Windows half of StoreUpdates.h, through Windows.Services.Store. Only an app installed from
// the Store gets answers: a sideloaded package is never told of an update.
#include "StoreUpdates.h"

#include "StoreDeadline.h"

#include <QCoreApplication>
#include <QDir>
#include <string>
#include <utility>

#include <windows.h>

#include <appmodel.h>
#include <shellapi.h>
#include <shobjidl_core.h>
#include <tlhelp32.h>
#include <unknwn.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Services.Store.h>

namespace faifocode::store {
namespace {

using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Services::Store::StoreContext;
using winrt::Windows::Services::Store::StorePackageUpdate;
using winrt::Windows::Services::Store::StorePackageUpdateResult;
using winrt::Windows::Services::Store::StorePackageUpdateState;
using Updates = winrt::Windows::Foundation::Collections::IVectorView<StorePackageUpdate>;

constexpr std::chrono::milliseconds checkTimeout{30'000};
// A download is given up on after this; an install is asked to stop (StoreDeadline.h).
constexpr std::chrono::milliseconds installTimeout{15 * 60'000};

class WindowsStoreUpdates final : public StoreUpdates {
  public:
    bool canInstallSilently() const override {
        try {
            return context().CanSilentlyDownloadStorePackageUpdates();
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }

    void check(std::function<void(const CheckResult&)> done) override {
        try {
            await(context().GetAppAndOptionalStorePackageUpdatesAsync(), checkTimeout,
                  Overdue::GiveUp, [this, done](std::optional<Updates> updates) {
                      CheckResult result;
                      if (updates) {
                          updates_ = *updates;
                          result.answered = true;
                          result.available = updates_.Size() > 0;
                          if (result.available)
                              result.version = newestVersion();
                      }
                      done(result);
                  });
        } catch (const winrt::hresult_error&) {
            later([done] { done({}); });
        }
    }

    void download(const quintptr window, std::function<void(Result)> done) override {
        act(window, Overdue::GiveUp, {}, done,
            [this](const StoreContext& store, const bool silent) {
                return silent ? store.TrySilentDownloadStorePackageUpdatesAsync(updates_)
                              : store.RequestDownloadStorePackageUpdatesAsync(updates_);
            });
    }

    void install(const quintptr window, Unanswered unanswered,
                 std::function<void(Result)> done) override {
        act(window, Overdue::CancelAndWait, std::move(unanswered), done,
            [this](const StoreContext& store, const bool silent) {
                return silent ? store.TrySilentDownloadAndInstallStorePackageUpdatesAsync(updates_)
                              : store.RequestDownloadAndInstallStorePackageUpdatesAsync(updates_);
            });
    }

  private:
    StoreContext context() const {
        if (!context_)
            context_ = StoreContext::GetDefault();
        return context_;
    }

    static void later(std::function<void()> run) {
        QMetaObject::invokeMethod(qApp, std::move(run), Qt::QueuedConnection);
    }

    template <class Start>
    void act(const quintptr window, const Overdue overdue, Unanswered unanswered,
             const std::function<void(Result)>& done, Start start) {
        try {
            const auto store = context();
            const bool silent = store.CanSilentlyDownloadStorePackageUpdates();
            if (!updates_ || updates_.Size() == 0 || (!silent && window == 0)) {
                later([done] { done(Result::Failed); });
                return;
            }
            // Windows' own dialogs need an owner window in a desktop application.
            if (!silent) {
                const auto owner = store.as<::IInitializeWithWindow>();
                winrt::check_hresult(owner->Initialize(reinterpret_cast<HWND>(window)));
            }
            await(
                start(store, silent), installTimeout, overdue,
                [done](std::optional<StorePackageUpdateResult> outcome) {
                    if (!outcome) {
                        done(Result::Failed);
                        return;
                    }
                    const auto state = outcome->OverallState();
                    done(state == StorePackageUpdateState::Completed  ? Result::Done
                         : state == StorePackageUpdateState::Canceled ? Result::Cancelled
                                                                      : Result::Failed);
                },
                std::move(unanswered));
        } catch (const winrt::hresult_error&) {
            later([done] { done(Result::Failed); });
        }
    }

    // Runs `done` on this thread with the operation's value, or with nothing when it failed;
    // exactly once, and not at all after this object is gone. `overdue` says what `timeout` does.
    template <class Operation, class Done>
    void await(const Operation& operation, const std::chrono::milliseconds timeout,
               const Overdue overdue, Done done, Unanswered unanswered = {}) {
        using Value = decltype(operation.GetResults());
        const std::weak_ptr<int> alive = alive_;
        const auto settle = awaited<Value>(
            qApp, timeout, overdue,
            [operation] {
                try {
                    operation.Cancel();
                } catch (const winrt::hresult_error&) {
                    // It answers for itself, or not at all.
                }
            },
            [alive, done = std::move(done)](std::optional<Value> value) {
                if (!alive.expired())
                    done(std::move(value));
            },
            unanswered.patience,
            [alive, report = std::move(unanswered.report)] {
                if (!alive.expired() && report)
                    report();
            });
        operation.Completed([settle](const auto& sender, const AsyncStatus status) {
            std::optional<Value> value;
            try {
                if (status == AsyncStatus::Completed)
                    value = sender.GetResults();
            } catch (const winrt::hresult_error&) {
                value.reset();
            }
            // Windows calls this on a thread of its own.
            later([settle, value] { settle(value); });
        });
    }

    QString newestVersion() const {
        const auto version = updates_.GetAt(0).Package().Id().Version();
        return newerProductVersion(version.Major, version.Minor, version.Build,
                                   QCoreApplication::applicationVersion());
    }

    mutable StoreContext context_{nullptr};
    Updates updates_{nullptr};
    std::shared_ptr<int> alive_{std::make_shared<int>(0)};
};

std::wstring processImage(const DWORD processId) {
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process == nullptr)
        return {};
    std::wstring image(32'768, L'\0');
    DWORD length = static_cast<DWORD>(image.size());
    if (!::QueryFullProcessImageNameW(process, 0, image.data(), &length))
        length = 0;
    ::CloseHandle(process);
    image.resize(length);
    return image;
}

} // namespace

bool runsFromStorePackage() {
    // Package identity alone is not enough: a FaifoCode unzipped elsewhere and started from a
    // terminal inside the Store package can inherit that identity.
    UINT32 length = 0;
    if (GetCurrentPackagePath(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER)
        return false; // APPMODEL_ERROR_NO_PACKAGE
    std::wstring path(length, L'\0');
    if (GetCurrentPackagePath(&length, path.data()) != ERROR_SUCCESS)
        return false;
    const QString package = QDir::cleanPath(QString::fromWCharArray(path.c_str())) + u'/';
    const QString program = QDir::cleanPath(QCoreApplication::applicationDirPath()) + u'/';
    return program.startsWith(package, Qt::CaseInsensitive);
}

std::unique_ptr<StoreUpdates> createStoreUpdates() {
    if (!runsFromStorePackage())
        return nullptr;
    // The desktop's thread already has an apartment (Qt's); FaifoEngine's gets one here.
    APTTYPE type{};
    APTTYPEQUALIFIER qualifier{};
    if (::CoGetApartmentType(&type, &qualifier) == CO_E_NOTINITIALIZED) {
        try {
            winrt::init_apartment();
        } catch (const winrt::hresult_error&) {
            return nullptr;
        }
    }
    return std::make_unique<WindowsStoreUpdates>();
}

void setReopenAfterUpdate(const bool enabled) {
    if (enabled)
        ::RegisterApplicationRestart(L"", RESTART_NO_CRASH | RESTART_NO_HANG | RESTART_NO_REBOOT);
    else
        ::UnregisterApplicationRestart();
}

int otherProcessesOfThisProgram() {
    const std::wstring own = processImage(::GetCurrentProcessId());
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (own.empty() || snapshot == INVALID_HANDLE_VALUE)
        return 0;
    int count = 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = ::Process32FirstW(snapshot, &entry); more;
         more = ::Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID != ::GetCurrentProcessId() &&
            ::_wcsicmp(processImage(entry.th32ProcessID).c_str(), own.c_str()) == 0)
            ++count;
    }
    ::CloseHandle(snapshot);
    return count;
}

void openStoreUpdatesPage() {
    ::ShellExecuteW(nullptr, L"open", L"ms-windows-store://downloadsandupdates", nullptr, nullptr,
                    SW_SHOWNORMAL);
}

} // namespace faifocode::store
