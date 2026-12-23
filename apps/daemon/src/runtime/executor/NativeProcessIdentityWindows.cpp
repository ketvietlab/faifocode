#include <QtGlobal>
// Windows: a process is its PID plus creation time, and signals go to a handle whose creation
// time was checked. NativeProcessIdentity.cpp is the POSIX implementation.
#if defined(Q_OS_WIN)
#include "runtime/executor/NativeProcessIdentity.h"

#include <QScopeGuard>
#include <limits>
#include <qt_windows.h>

namespace faifocode::daemon::executor {
namespace {
QString birthOf(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
        return {};
    return QString::number((quint64(created.dwHighDateTime) << 32) | created.dwLowDateTime);
}

bool hasExited(HANDLE process) {
    const DWORD waited = ::WaitForSingleObject(process, 0);
    if (waited != WAIT_FAILED)
        return waited == WAIT_OBJECT_0;
    DWORD code = 0; // Opened without SYNCHRONIZE.
    return ::GetExitCodeProcess(process, &code) && code != STILL_ACTIVE;
}

QByteArray userOf(HANDLE process) {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(process, TOKEN_QUERY, &token))
        return {};
    const auto close = qScopeGuard([token] { ::CloseHandle(token); });
    DWORD needed = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    QByteArray buffer(qsizetype(needed), '\0');
    if (needed == 0 || !::GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed))
        return {};
    return buffer;
}

bool currentUsers(HANDLE process) {
    const auto theirs = userOf(process);
    const auto ours = userOf(::GetCurrentProcess());
    return !theirs.isEmpty() && !ours.isEmpty() &&
           ::EqualSid(reinterpret_cast<const TOKEN_USER*>(theirs.constData())->User.Sid,
                      reinterpret_cast<const TOKEN_USER*>(ours.constData())->User.Sid);
}
} // namespace

QJsonObject NativeProcessIdentity::json() const {
    return {{"pid", pid}, {"parent_pid", parent}, {"process_group", group}, {"birth", birth}};
}

ProcessProbe probe(qint64 pid) {
    if (pid <= 0 || pid > qint64(std::numeric_limits<DWORD>::max()))
        return {};
    HANDLE process =
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(pid));
    if (process == nullptr && ::GetLastError() == ERROR_ACCESS_DENIED)
        process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (process == nullptr) {
        switch (::GetLastError()) {
        case ERROR_INVALID_PARAMETER:
            return {ProcessPresence::Gone, {}};
        case ERROR_ACCESS_DENIED:
            return {ProcessPresence::Foreign, {}};
        default:
            return {};
        }
    }
    const auto close = qScopeGuard([process] { ::CloseHandle(process); });
    const auto birth = birthOf(process);
    if (birth.isEmpty())
        return {};
    NativeProcessIdentity identity{pid, 0, 0, birth, hasExited(process)};
    return {currentUsers(process) ? ProcessPresence::Owned : ProcessPresence::Foreign, identity};
}

std::optional<NativeProcessIdentity> inspect(qint64 pid) {
    auto result = probe(pid);
    if (result.presence != ProcessPresence::Owned)
        return {};
    return result.identity;
}

std::unique_ptr<NativeProcessSignal>
NativeProcessSignal::capture(const NativeProcessIdentity& identity, QString* error) {
    if (identity.pid <= 0 || identity.pid > qint64(std::numeric_limits<DWORD>::max()) ||
        identity.birth.isEmpty()) {
        if (error)
            *error = "Missing process birth identity.";
        return {};
    }
    auto target = std::unique_ptr<NativeProcessSignal>(new NativeProcessSignal);
    target->handle_ =
        ::OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
                      DWORD(identity.pid));
    if (target->handle_ == nullptr) {
        if (::GetLastError() == ERROR_INVALID_PARAMETER) {
            target->gone_ = true;
            return target;
        }
        if (error)
            *error = "A verified process handle is unavailable.";
        return {};
    }
    // The handle names this incarnation for as long as it is open.
    const auto birth = birthOf(target->handle_);
    if (birth != identity.birth) {
        if (error)
            *error = "Process birth changed; the reused PID was not terminated.";
        return {};
    }
    target->gone_ = hasExited(target->handle_);
    return target;
}

NativeProcessSignal::~NativeProcessSignal() {
    if (handle_ != nullptr)
        ::CloseHandle(handle_);
}

// Windows has no signals: any request ends the process.
bool NativeProcessSignal::send(int, QString* error) const {
    if (gone_ || ::TerminateProcess(handle_, 1) || hasExited(handle_))
        return true;
    if (error)
        *error =
            QStringLiteral("Unable to terminate the process (error %1).").arg(::GetLastError());
    return false;
}

bool signalIdentity(const NativeProcessIdentity& identity, int signal, QString* error) {
    const auto target = NativeProcessSignal::capture(identity, error);
    return target && target->send(signal, error);
}
} // namespace faifocode::daemon::executor
#endif // Q_OS_WIN
