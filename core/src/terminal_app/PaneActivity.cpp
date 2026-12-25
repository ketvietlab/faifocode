#include "terminal_app/PaneActivity.h"

#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/inspector/TerminalProcesses.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace faifocode {
namespace {

// The shell itself, at its prompt or in a loop of its own.
bool isShell(const QString& name, const QString& shellPath) {
    static const QStringList shells{
        QStringLiteral("sh"),   QStringLiteral("bash"), QStringLiteral("zsh"),
        QStringLiteral("fish"), QStringLiteral("dash"), QStringLiteral("ksh"),
        QStringLiteral("csh"),  QStringLiteral("tcsh"), QStringLiteral("pwsh"),
    };
    return shells.contains(name) || name == QFileInfo(shellPath).fileName();
}

// A shell's line editor reads single keys, and gives whole lines back to what it runs. Before the
// first prompt and in a loop of the shell's own, the terminal therefore reads lines.
bool readsSingleKeys(const QString& device) {
    const int descriptor =
        ::open(QFile::encodeName(device).constData(), O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (descriptor < 0)
        return false;
    termios settings{};
    const bool known = ::tcgetattr(descriptor, &settings) == 0;
    ::close(descriptor);
    return known && (settings.c_lflag & ICANON) == 0;
}

} // namespace

PaneActivity paneActivity(const TerminalTab& pane) {
    const TerminalSession& session = pane.session();
    if (pane.isAboutToRun())
        return PaneActivity::Busy;
    if (!session.isRunning())
        return pane.isStarting() ? PaneActivity::Unknown : PaneActivity::Idle;
    // The marks also cover a loop the shell runs by itself. Shells without them are only asked
    // for the processes in front.
    if (session.commandIsRunning())
        return PaneActivity::Busy;
    const QString device = session.terminalDevice();
    bool shellInFront = false;
    for (const TerminalProcess& process : TerminalProcessSystem::instance().onTerminal(device)) {
        if (!process.foreground)
            continue;
        if (!process.sessionLeader || !isShell(process.name, session.shellPath()))
            return PaneActivity::Busy;
        shellInFront = true;
    }
    return shellInFront && readsSingleKeys(device) ? PaneActivity::Idle : PaneActivity::Unknown;
}

} // namespace faifocode
