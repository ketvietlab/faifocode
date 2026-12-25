#include "providers/CopilotCli.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace faifocode::daemon::copilot_cli {

using cli_discovery::environmentValue;
using cli_discovery::findOnPath;
using cli_discovery::isAbsolute;
using cli_discovery::isRunnable;
using cli_discovery::joinedPath;
using cli_discovery::normalizedPath;

namespace {

bool hasAuthDiagnostic(const QString& text) {
    // Deliberately anchored: model, proxy and network failures can mention authentication
    // or suggest login without being a signed-out Copilot account. Bound untrusted stderr.
    static const QRegularExpression diagnostic(
        QStringLiteral(
            "^(?:error:\\s*)?(?:authentication required|not authenticated|not logged in|"
            "no authentication information found|no valid authentication token found)[.!]?"
            "(?:\\s+(?:please\\s+)?run\\s+['\"\\x60]?copilot login['\"\\x60]?"
            "(?:\\s+to (?:authenticate|sign in|log in))?\\.?)?$"),
        QRegularExpression::CaseInsensitiveOption);
    QString tail = text.right(8192);
    if (text.size() > tail.size()) {
        const auto newline = tail.indexOf(QLatin1Char('\n'));
        if (newline < 0)
            return false;
        tail.remove(0, newline + 1); // A truncated line must not become an exact diagnostic.
    }
    for (const auto& line : tail.split(QLatin1Char('\n')))
        if (diagnostic.match(line.trimmed()).hasMatch())
            return true;
    return false;
}

} // namespace

QStringList wellKnownCandidates(const DiscoveryContext& context) {
    QStringList candidates;
    const auto append = [&](const QString& directory, const QString& name) {
        const QString path = joinedPath(directory, name, context.platform);
        if (isAbsolute(path, context.platform))
            candidates.append(path);
    };
    if (context.platform == Platform::Windows) {
        const QString roaming = environmentValue(context, QStringLiteral("APPDATA"));
        append(roaming, QStringLiteral("npm/copilot.cmd"));
        append(roaming, QStringLiteral("npm/copilot.ps1"));
        const QString local = environmentValue(context, QStringLiteral("LOCALAPPDATA"));
        append(local, QStringLiteral("Microsoft/WinGet/Links/copilot.exe"));
        // Without Developer Mode or elevation WinGet creates no link and puts the package
        // folder itself on PATH, which a running FaifoEngine does not see.
        append(local, QStringLiteral("Microsoft/WinGet/Packages/"
                                     "GitHub.Copilot_Microsoft.Winget.Source_8wekyb3d8bbwe/"
                                     "copilot.exe"));
    } else {
        append(context.homeDirectory, QStringLiteral(".local/bin/copilot"));
        if (context.platform == Platform::MacOS)
            candidates.append(QStringLiteral("/opt/homebrew/bin/copilot"));
        else
            candidates.append(QStringLiteral("/home/linuxbrew/.linuxbrew/bin/copilot"));
        candidates.append(QStringLiteral("/usr/local/bin/copilot"));
        if (context.platform == Platform::Linux)
            candidates.append(QStringLiteral("/usr/bin/copilot"));
    }
    return candidates;
}

QString missingExecutableMessage() {
    return QStringLiteral(
        "GitHub Copilot CLI was not found. Install Copilot CLI using the GitHub installation "
        "instructions, then retry. For a custom install, set FaifoEngine's --copilot path.\n\n"
        "https://docs.github.com/en/copilot/how-tos/copilot-cli/set-up-copilot-cli/"
        "install-copilot-cli");
}

DiscoveryResult findExecutable(const QString& explicitPath, const DiscoveryContext& context) {
    const QString override = explicitPath.isEmpty()
                                 ? environmentValue(context, QStringLiteral("FAIFOCODE_COPILOT"))
                                 : explicitPath;
    if (!override.isEmpty()) {
        const QString path = normalizedPath(override, context.platform);
        if (isRunnable(context, path))
            return {path, {}};
        return {{},
                QStringLiteral("GitHub Copilot CLI override is not a runnable absolute file "
                               "path. Check --copilot or FAIFOCODE_COPILOT.\n\n%1")
                    .arg(missingExecutableMessage())};
    }
    const QString found =
        findOnPath(context, QStringLiteral("copilot"), wellKnownCandidates(context));
    if (!found.isEmpty())
        return {found, {}};
    return {{}, missingExecutableMessage()};
}

void disableSelfUpdate(QProcessEnvironment& environment) {
    environment.insert(QStringLiteral("COPILOT_AUTO_UPDATE"), QStringLiteral("false"));
}

namespace {

ProcessInvocation invocationFor(const QString& executable, Platform platform,
                                const QProcessEnvironment& environment,
                                const QString& mcpConfigFile, const QStringList& mode) {
    const QString path = normalizedPath(executable, platform);
    if (executable.isEmpty() || !isAbsolute(path, platform) || path.contains(QChar::Null) ||
        path.contains(QLatin1Char('\r')) || path.contains(QLatin1Char('\n')))
        return {{}, {}, {}, QStringLiteral("Copilot CLI requires an absolute executable path.")};
    if (!mcpConfigFile.isEmpty() &&
        (!isAbsolute(mcpConfigFile, platform) || mcpConfigFile.contains(QChar::Null) ||
         mcpConfigFile.contains(QLatin1Char('\r')) || mcpConfigFile.contains(QLatin1Char('\n'))))
        return {{}, {}, {}, QStringLiteral("Copilot MCP configuration requires an absolute path.")};
    QStringList arguments = mode;
    if (!mcpConfigFile.isEmpty())
        arguments << QStringLiteral("--additional-mcp-config") << "@" + mcpConfigFile;
    if (platform == Platform::Windows) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        QString systemDirectory;
        if (suffix == QStringLiteral("cmd") || suffix == QStringLiteral("bat") ||
            suffix == QStringLiteral("ps1")) {
            const DiscoveryContext context{platform, environment, {}, {}};
            systemDirectory = joinedPath(environmentValue(context, QStringLiteral("SystemRoot")),
                                         QStringLiteral("System32"), platform);
            if (!isAbsolute(systemDirectory, platform))
                return {{},
                        {},
                        {},
                        QStringLiteral("Windows SystemRoot must be an absolute path "
                                       "to launch the Copilot CLI script wrapper.")};
        }
        QString nativePath = path;
        nativePath.replace(QLatin1Char('/'), QLatin1Char('\\'));
        if (suffix == QStringLiteral("cmd") || suffix == QStringLiteral("bat")) {
            // Percent expansion happens even inside quotes; refuse rather than execute a
            // different path. Delayed expansion is disabled so literal '!' remains safe.
            if (nativePath.contains(QLatin1Char('%')) || nativePath.contains(QLatin1Char('"')) ||
                mcpConfigFile.contains(QLatin1Char('%')) ||
                mcpConfigFile.contains(QLatin1Char('"')))
                return {
                    {},
                    {},
                    {},
                    QStringLiteral("Copilot's Windows command-wrapper or MCP configuration path "
                                   "cannot contain percent or quote characters. "
                                   "Use another install or temporary directory.")};
            QString command =
                QStringLiteral("\"\"%1\" %2").arg(nativePath, mode.join(QLatin1Char(' ')));
            if (!mcpConfigFile.isEmpty())
                command += QStringLiteral(" --additional-mcp-config \"@%1\"").arg(mcpConfigFile);
            command += QLatin1Char('"');
            return {systemDirectory + QStringLiteral("/cmd.exe"),
                    {QStringLiteral("/d"), QStringLiteral("/v:off"), QStringLiteral("/s"),
                     QStringLiteral("/c")},
                    command,
                    {}};
        }
        if (suffix == QStringLiteral("ps1"))
            return {systemDirectory + QStringLiteral("/WindowsPowerShell/v1.0/powershell.exe"),
                    QStringList{QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                                QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                                QStringLiteral("-File"), nativePath} +
                        arguments,
                    {},
                    {}};
    }
    return {path, arguments, {}, {}};
}

} // namespace

ProcessInvocation processInvocation(const QString& executable, Platform platform,
                                    const QProcessEnvironment& environment,
                                    const QString& mcpConfigFile) {
    return invocationFor(executable, platform, environment, mcpConfigFile,
                         {QStringLiteral("--acp"), QStringLiteral("--stdio")});
}

ProcessInvocation versionInvocation(const QString& executable, Platform platform,
                                    const QProcessEnvironment& environment) {
    return invocationFor(executable, platform, environment, {}, {QStringLiteral("--version")});
}

bool isAuthenticationFailure(const Failure& failure) {
    if (hasAuthDiagnostic(failure.acpError.value(QStringLiteral("message")).toString()))
        return true;
    const auto data = failure.acpError.value(QStringLiteral("data")).toObject();
    for (const auto& key : {QStringLiteral("message"), QStringLiteral("details")})
        if (hasAuthDiagnostic(data.value(key).toString()))
            return true;
    return failure.exitCode.has_value() && *failure.exitCode != 0 &&
           hasAuthDiagnostic(failure.standardError);
}

QString notAuthenticatedMessage() {
    return QStringLiteral(
        "GitHub Copilot CLI needs sign-in. Run `copilot login` in a terminal on the machine "
        "running FaifoEngine, then retry. For headless use, configure a supported "
        "Copilot token in that FaifoEngine's environment.");
}

QString authenticationGuidance(const Failure& failure) {
    return isAuthenticationFailure(failure) ? notAuthenticatedMessage() : QString();
}

} // namespace faifocode::daemon::copilot_cli
