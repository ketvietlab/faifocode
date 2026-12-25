// Finding the Cursor CLI on a machine where Grok Build may own the `agent` command. Grok Build's
// installer replaces `agent` with its own program, and its version number is below Cursor's
// minimum, so it must be told apart from an old Cursor CLI. Nothing here runs a program: the
// lookup happens while the engine starts.
#include "providers/CursorAdapter.h"

#include "providers/compat/ProviderVersionProbe.h"

#include <QDir>
#include <QFileInfo>
#include <QList>
#include <QRegularExpression>
#include <QStandardPaths>

namespace faifocode::daemon {
namespace {

// Grok Build found by its `--version` output outside its own folder.
QList<compat::ProviderVersionProbe::Fingerprint>& reportedGrokBuilds() {
    static QList<compat::ProviderVersionProbe::Fingerprint> builds;
    return builds;
}

bool looksRunnable(const QFileInfo& info) {
    if (!info.isFile())
        return false;
#if defined(Q_OS_WIN)
    const QString suffix = info.suffix().toLower();
    if (suffix == QStringLiteral("exe") || suffix == QStringLiteral("cmd") ||
        suffix == QStringLiteral("bat") || suffix == QStringLiteral("ps1") || suffix.isEmpty())
        return true;
#endif
    return info.isExecutable();
}

// The `agent` a terminal would start, so far as the engine can tell.
QString agentCommand() {
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("agent"));
    return fromPath.isEmpty() ? QDir::home().filePath(QStringLiteral(".local/bin/agent"))
                              : fromPath;
}

// Cursor keeps each release in its own folder, which Grok Build leaves alone. Newest first.
QStringList versionFolderCandidates() {
    QStringList candidates;
#if !defined(Q_OS_WIN)
    const QDir versions(
        QDir::home().filePath(QStringLiteral(".local/share/cursor-agent/versions")));
    for (const QString& release :
         versions.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed))
        candidates.append(versions.filePath(release + QStringLiteral("/cursor-agent")));
#endif
    return candidates;
}

} // namespace

bool CursorAdapter::isGrokBuild(const QString& executable) {
    const QString resolved = QFileInfo(executable).canonicalFilePath();
    if (resolved.isEmpty())
        return false;
    static const QRegularExpression installFolder(QStringLiteral("/\\.grok/(?:bin|downloads)/"),
                                                  QRegularExpression::CaseInsensitiveOption);
    return installFolder.match(resolved).hasMatch() ||
           reportedGrokBuilds().contains(compat::ProviderVersionProbe::fingerprintOf(executable));
}

void CursorAdapter::observeVersionOutput(const QString& executable, const QString& output) {
    if (output.startsWith(QStringLiteral("grok "), Qt::CaseInsensitive) && !isGrokBuild(executable))
        reportedGrokBuilds().append(compat::ProviderVersionProbe::fingerprintOf(executable));
}

bool CursorAdapter::agentIsGrokBuild() { return isGrokBuild(agentCommand()); }

QStringList CursorAdapter::wellKnownExecutableCandidates() {
    QStringList candidates;
#if defined(Q_OS_WIN)
    const QString localAppData = qEnvironmentVariable(
        "LOCALAPPDATA", QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    const QDir cursorAgent(QDir(localAppData).filePath(QStringLiteral("cursor-agent")));
    for (const QString& name : {QStringLiteral("agent.cmd"), QStringLiteral("cursor-agent.cmd"),
                                QStringLiteral("agent.exe"), QStringLiteral("cursor-agent.exe")})
        candidates.append(cursorAgent.filePath(name));
#else
    candidates.append(QDir::home().filePath(QStringLiteral(".local/bin/agent")));
    candidates.append(QDir::home().filePath(QStringLiteral(".local/bin/cursor-agent")));
    candidates.append(QStringLiteral("/opt/homebrew/bin/agent"));
    candidates.append(QStringLiteral("/usr/local/bin/agent"));
#endif
    return candidates;
}

QString CursorAdapter::findExecutable() {
    // The user's own choice is kept even when it is Grok Build; the launch then says so.
    const QString fromEnv = qEnvironmentVariable("FAIFOCODE_CURSOR_AGENT");
    if (!fromEnv.isEmpty()) {
        const QFileInfo info(fromEnv);
        if (looksRunnable(info))
            return info.absoluteFilePath();
    }
    bool skippedGrok = false;
    const auto usable = [&skippedGrok](const QString& path) {
        if (!isGrokBuild(path))
            return true;
        skippedGrok = true;
        return false;
    };
    for (const QString& name : {QStringLiteral("agent"), QStringLiteral("cursor-agent")}) {
        const QString fromPath = QStandardPaths::findExecutable(name);
        if (!fromPath.isEmpty() && usable(fromPath))
            return fromPath;
    }
    for (const QString& candidate : wellKnownExecutableCandidates()) {
        const QFileInfo info(candidate);
        if (looksRunnable(info) && usable(candidate))
            return info.absoluteFilePath();
    }
    // Only when Grok Build took a command: a machine without it behaves as before.
    if (!skippedGrok)
        return {};
    for (const QString& candidate : versionFolderCandidates()) {
        const QFileInfo info(candidate);
        if (looksRunnable(info) && usable(candidate))
            return info.absoluteFilePath();
    }
    return {};
}

QString CursorAdapter::currentExecutable() const {
    // A link can be pointed at Grok Build while the engine runs, and the path still exists.
    if (const QString path = executable_.path(); !path.isEmpty() && isGrokBuild(path))
        executable_.rediscoverNow();
    return executable_.path();
}

// `cursor-agent` still means Cursor after Grok Build took `agent`.
QString CursorAdapter::shellCommand() {
    if (!agentIsGrokBuild())
        return QStringLiteral("agent");
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("cursor-agent"));
    if (!fromPath.isEmpty() && !isGrokBuild(fromPath))
        return QStringLiteral("cursor-agent");
    const QString found = findExecutable();
    return found.isEmpty() || isGrokBuild(found) ? QStringLiteral("cursor-agent")
                                                 : QStringLiteral("\"%1\"").arg(found);
}

void CursorAdapter::probeCursor(std::function<void(const compat::Runtime&)> done) {
    const QString path = currentExecutable();
    if (!path.isEmpty() && isGrokBuild(path)) {
        // The user's own choice of path: there is nothing to run and nothing else to pick.
        compat::Runtime runtime = compat::missing(versionProbe_->policy());
        runtime.message = missingMessage();
        done(runtime);
        return;
    }
    versionProbe_->check(
        path, [this, path, done = std::move(done)](const compat::Runtime& runtime) {
            compat::Runtime shown = runtime;
            if (!path.isEmpty() && isGrokBuild(path)) {
                // Only its `--version` gave it away: look further, or report that there is none.
                if (const QString next = currentExecutable(); !next.isEmpty() && next != path) {
                    probeCursor(done);
                    return;
                }
                shown = compat::missing(versionProbe_->policy());
            }
            if (shown.status == compat::SupportStatus::Missing) {
                const QString now = currentExecutable();
                if (now.isEmpty() ? agentIsGrokBuild() : isGrokBuild(now))
                    shown.message = missingMessage();
            } else if (!shown.updateCommand.isEmpty() && agentIsGrokBuild()) {
                // `agent update` would update Grok Build; reinstalling puts Cursor's newest in
                // place.
                shown.message.replace(shown.updateCommand, installCommand());
                shown.updateCommand = installCommand();
            }
            done(shown);
        });
}

void CursorAdapter::resolveUpdatable(std::function<void(const QString&)> done) {
    probeCursor([this, done = std::move(done)](const compat::Runtime& runtime) {
        // Without a version nothing says this is Cursor, and `update` would be run on it.
        const QString path = currentExecutable();
        done(runtime.version.isEmpty() || isGrokBuild(path) ? QString() : path);
    });
}

QString CursorAdapter::missingMessage() const {
    const QString path = currentExecutable();
    if (path.isEmpty() || !isGrokBuild(path))
        return missingExecutableMessage();
    return QStringLiteral("%1 is Grok Build, not the Cursor CLI. Point FAIFOCODE_CURSOR_AGENT at "
                          "the Cursor CLI, or unset it, then restart FaifoCode.")
        .arg(QDir::toNativeSeparators(path));
}

QString CursorAdapter::missingExecutableMessage() {
    if (agentIsGrokBuild())
        return QStringLiteral(
                   "`agent` on this machine is Grok Build, not the Cursor CLI, and FaifoCode "
                   "found no other copy of the Cursor CLI. Reinstall the Cursor CLI in a "
                   "terminal, which points `agent` back to Cursor, then send again:\n\n%1")
            .arg(installCommand());
    return QStringLiteral("Cursor CLI was not found. Install it in a terminal, then send again:\n\n"
                          "%1")
        .arg(installCommand());
}

} // namespace faifocode::daemon
