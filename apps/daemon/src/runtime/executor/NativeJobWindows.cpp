#include "runtime/executor/NativeJobWindows.h"

#if defined(Q_OS_WIN)
#include <QDir>
#include <QScopeGuard>

#include <aclapi.h>
#include <tlhelp32.h>

namespace faifocode::daemon::executor {
namespace {
QByteArray tokenInformation(TOKEN_INFORMATION_CLASS kind) {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    const auto close = qScopeGuard([token] { ::CloseHandle(token); });
    DWORD needed = 0;
    ::GetTokenInformation(token, kind, nullptr, 0, &needed);
    QByteArray buffer(qsizetype(needed), '\0');
    if (needed == 0 || !::GetTokenInformation(token, kind, buffer.data(), needed, &needed))
        return {};
    return buffer;
}

// Quoted so that CommandLineToArgvW and the C runtime read the argument back as it is.
QString quotedArgument(const QString& argument) {
    QString quoted(u'"');
    qsizetype backslashes = 0;
    for (const QChar character : argument) {
        if (character == u'\\') {
            ++backslashes;
            continue;
        }
        // Backslashes are literal unless a quote follows them.
        quoted += QString(character == u'"' ? 2 * backslashes + 1 : backslashes, u'\\');
        quoted += character;
        backslashes = 0;
    }
    return quoted + QString(2 * backslashes, u'\\') + u'"';
}
} // namespace

std::unique_ptr<NativeJobObject> NativeJobObject::create(QString* error) {
    const HANDLE handle = ::CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (handle == nullptr || !::SetInformationJobObject(handle, JobObjectExtendedLimitInformation,
                                                        &limits, sizeof(limits))) {
        if (error)
            *error =
                QStringLiteral("Unable to create a job object (error %1).").arg(::GetLastError());
        if (handle != nullptr)
            ::CloseHandle(handle);
        return {};
    }
    return std::unique_ptr<NativeJobObject>(new NativeJobObject(handle));
}

NativeJobObject::~NativeJobObject() { ::CloseHandle(handle_); }

bool NativeJobObject::assign(HANDLE process) const {
    return ::AssignProcessToJobObject(handle_, process) != FALSE;
}

bool NativeJobObject::contains(HANDLE process) const {
    BOOL member = FALSE;
    return ::IsProcessInJob(process, handle_, &member) && member;
}

bool NativeJobObject::terminate() const { return ::TerminateJobObject(handle_, 1) != FALSE; }

std::optional<int> NativeJobObject::activeProcesses() const {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    if (!::QueryInformationJobObject(handle_, JobObjectBasicAccountingInformation, &accounting,
                                     sizeof(accounting), nullptr))
        return {};
    return int(accounting.ActiveProcesses);
}

bool privateToCurrentUser(const QString& path) {
    const auto userBuffer = tokenInformation(TokenUser);
    const auto ownerBuffer = tokenInformation(TokenOwner);
    if (userBuffer.isEmpty() || ownerBuffer.isEmpty())
        return false;
    const PSID user = reinterpret_cast<const TOKEN_USER*>(userBuffer.constData())->User.Sid;
    const PSID defaultOwner = reinterpret_cast<const TOKEN_OWNER*>(ownerBuffer.constData())->Owner;
    const QString native = QDir::toNativeSeparators(path);
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::GetNamedSecurityInfoW(reinterpret_cast<LPCWSTR>(native.utf16()), SE_FILE_OBJECT,
                                DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION, &owner,
                                nullptr, &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    const auto release = qScopeGuard([descriptor] { ::LocalFree(descriptor); });
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (acl == nullptr || owner == nullptr || acl->AceCount == 0 ||
        !::GetSecurityDescriptorControl(descriptor, &control, &revision) ||
        !(control & SE_DACL_PROTECTED) ||
        (!::EqualSid(owner, user) && !::EqualSid(owner, defaultOwner)))
        return false;
    for (WORD index = 0; index < acl->AceCount; ++index) {
        void* entry = nullptr;
        if (!::GetAce(acl, index, &entry))
            return false;
        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE ||
            !::EqualSid(reinterpret_cast<PSID>(&allowed->SidStart), user))
            return false;
    }
    return true;
}

bool pipeServedBy(qintptr pipe, qint64 pid) {
    ULONG server = 0;
    return pipe != -1 && ::GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(pipe), &server) &&
           qint64(server) == pid;
}

std::shared_ptr<NativeJobInheritance> NativeJobInheritance::apply(QProcess& process,
                                                                  DWORD creationFlags) {
    auto state = std::make_shared<NativeJobInheritance>();
    // The process keeps the modifier, so the modifier must not keep the state alive on its own.
    process.setCreateProcessArgumentsModifier(
        [weak = std::weak_ptr<NativeJobInheritance>(state),
         creationFlags](QProcess::CreateProcessArguments* arguments) {
            arguments->flags |= creationFlags;
            if (const auto live = weak.lock())
                live->prepare(arguments);
            else
                arguments->inheritHandles = false;
        });
    return state;
}

void NativeJobInheritance::prepare(QProcess::CreateProcessArguments* arguments) {
    restricted_ = false;
    DWORD count = 0;
    const auto* startup = arguments->startupInfo;
    if (startup->dwFlags & STARTF_USESTDHANDLES)
        for (const HANDLE handle : {startup->hStdInput, startup->hStdOutput, startup->hStdError}) {
            // A repeated entry makes CreateProcess fail; merged output repeats one.
            bool listed = handle == nullptr || handle == INVALID_HANDLE_VALUE;
            for (DWORD index = 0; index < count; ++index)
                listed = listed || handles_[index] == handle;
            if (!listed)
                handles_[count++] = handle;
        }
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    attributes_.resize(qsizetype(size));
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes_.data());
    if (count == 0 || !::InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        attributes_.clear();
        arguments->inheritHandles = false;
        return;
    }
    if (!::UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles_,
                                     count * sizeof(HANDLE), nullptr, nullptr)) {
        ::DeleteProcThreadAttributeList(list);
        attributes_.clear();
        arguments->inheritHandles = false;
        return;
    }
    startup_.StartupInfo = *arguments->startupInfo;
    startup_.StartupInfo.cb = sizeof(startup_);
    startup_.lpAttributeList = list;
    arguments->startupInfo = &startup_.StartupInfo;
    arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
    restricted_ = true;
}

NativeJobInheritance::~NativeJobInheritance() {
    if (!attributes_.isEmpty())
        ::DeleteProcThreadAttributeList(
            reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes_.data()));
}

HANDLE startDetachedProcess(const QString& program, const QStringList& arguments,
                            const QString& workingDirectory, DWORD creationFlags, QString* error) {
    const auto application = QDir::toNativeSeparators(program);
    const auto directory = QDir::toNativeSeparators(workingDirectory);
    QString command = quotedArgument(application);
    for (const auto& argument : arguments)
        command += u' ' + quotedArgument(argument);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(reinterpret_cast<LPCWSTR>(application.utf16()),
                          reinterpret_cast<LPWSTR>(command.data()), nullptr, nullptr, FALSE,
                          DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT |
                              creationFlags,
                          nullptr, reinterpret_cast<LPCWSTR>(directory.utf16()), &startup,
                          &process)) {
        if (error)
            *error = QStringLiteral("Unable to start %1 (error %2).")
                         .arg(application)
                         .arg(::GetLastError());
        return nullptr;
    }
    ::CloseHandle(process.hThread);
    return process.hProcess;
}

bool resumeThreadOf(DWORD thread, DWORD owner) {
    const HANDLE handle =
        ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION, FALSE, thread);
    if (handle == nullptr)
        return false;
    const auto close = qScopeGuard([handle] { ::CloseHandle(handle); });
    // The ID may name another process's thread by now; the open handle cannot change.
    return ::GetProcessIdOfThread(handle) == owner && ::ResumeThread(handle) != DWORD(-1);
}

bool resumeProcess(HANDLE process) {
    const DWORD pid = ::GetProcessId(process);
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    const auto close = qScopeGuard([snapshot] { ::CloseHandle(snapshot); });
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    bool resumed = false;
    for (BOOL more = ::Thread32First(snapshot, &entry); more;
         more = ::Thread32Next(snapshot, &entry)) {
        if (pid == 0 || entry.th32OwnerProcessID != pid)
            continue;
        if (!resumeThreadOf(entry.th32ThreadID, pid))
            return false;
        resumed = true;
    }
    return resumed;
}
} // namespace faifocode::daemon::executor
#endif
