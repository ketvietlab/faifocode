#include "terminal_app/inspector/TerminalProcesses.h"

#include <QFile>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <vector>

#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>

namespace faifocode {

TerminalProcessSystem& TerminalProcessSystem::instance() {
    static TerminalProcessSystem system;
    return system;
}

// KERN_PROC_TTY also lists processes of other users, such as one started with sudo.
QList<TerminalProcess> TerminalProcessSystem::onTerminal(const QString& device) {
    struct stat status{};
    if (device.isEmpty() || ::stat(QFile::encodeName(device).constData(), &status) != 0 ||
        !S_ISCHR(status.st_mode))
        return {};
    int query[] = {CTL_KERN, KERN_PROC, KERN_PROC_TTY, static_cast<int>(status.st_rdev)};
    std::vector<kinfo_proc> entries;
    // The list can grow between the two calls.
    for (int attempt = 0; attempt < 3; ++attempt) {
        size_t bytes = 0;
        if (::sysctl(query, 4, nullptr, &bytes, nullptr, 0) != 0)
            return {};
        entries.resize(bytes / sizeof(kinfo_proc) + 8);
        bytes = entries.size() * sizeof(kinfo_proc);
        if (::sysctl(query, 4, entries.data(), &bytes, nullptr, 0) == 0) {
            entries.resize(bytes / sizeof(kinfo_proc));
            break;
        }
        entries.clear();
        if (errno != ENOMEM)
            return {};
    }

    QList<TerminalProcess> processes;
    for (const kinfo_proc& entry : entries) {
        if (entry.kp_eproc.e_tdev != status.st_rdev || entry.kp_proc.p_stat == SZOMB)
            continue;
        const timeval started = entry.kp_proc.p_starttime;
        processes.append({
            .pid = entry.kp_proc.p_pid,
            .startedMicroseconds = qint64(started.tv_sec) * 1'000'000 + started.tv_usec,
            .name = QString::fromUtf8(entry.kp_proc.p_comm),
            .foreground = entry.kp_eproc.e_pgid == entry.kp_eproc.e_tpgid,
            .sessionLeader = (entry.kp_eproc.e_flag & EPROC_SLEADER) != 0,
        });
    }
    std::sort(processes.begin(), processes.end(), [](const auto& left, const auto& right) {
        return left.startedMicroseconds != right.startedMicroseconds
                   ? left.startedMicroseconds < right.startedMicroseconds
                   : left.pid < right.pid;
    });
    return processes;
}

int TerminalProcessSystem::sendSignal(const qint64 pid, const int signal) {
    return ::kill(static_cast<pid_t>(pid), signal) == 0 ? 0 : errno;
}

TerminalSignalResult signalTerminalProcess(TerminalProcessSystem& system, const QString& device,
                                           const TerminalProcess& chosen, const int signal) {
    // 0 and negative numbers address whole groups, and 1 is launchd.
    if (device.isEmpty() || chosen.pid <= 1)
        return TerminalSignalResult::Gone;
    const QList<TerminalProcess> running = system.onTerminal(device);
    if (std::none_of(running.begin(), running.end(),
                     [&chosen](const auto& process) { return process.isStill(chosen); }))
        return TerminalSignalResult::Gone;
    switch (system.sendSignal(chosen.pid, signal)) {
    case 0:
        return TerminalSignalResult::Sent;
    case ESRCH:
        return TerminalSignalResult::Gone;
    case EPERM:
        return TerminalSignalResult::NotPermitted;
    default:
        return TerminalSignalResult::Failed;
    }
}

} // namespace faifocode
