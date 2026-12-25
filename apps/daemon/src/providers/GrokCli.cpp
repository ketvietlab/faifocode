#include "providers/GrokCli.h"

#include "ToolLocations.h"
#include "providers/compat/ProviderCompatibility.h"

#include <QRegularExpression>

namespace faifocode::daemon::grok_cli {

using cli_discovery::environmentValue;
using cli_discovery::findOnPath;
using cli_discovery::isAbsolute;
using cli_discovery::isRunnable;
using cli_discovery::joinedPath;
using cli_discovery::normalizedPath;

QStringList wellKnownCandidates(const DiscoveryContext& context) {
    QStringList candidates;
    const auto append = [&](const QString& directory, const QString& name) {
        const QString path = joinedPath(directory, name, context.platform);
        if (isAbsolute(path, context.platform))
            candidates.append(path);
    };
    if (context.platform == Platform::Windows) {
        append(environmentValue(context, QStringLiteral("APPDATA")),
               QStringLiteral("npm/grok.cmd"));
        append(environmentValue(context, QStringLiteral("USERPROFILE")),
               QStringLiteral(".grok/bin/grok.exe"));
    } else {
        append(context.homeDirectory, QStringLiteral(".local/bin/grok"));
        append(context.homeDirectory, QStringLiteral(".grok/bin/grok"));
        if (context.platform == Platform::MacOS)
            candidates.append(QStringLiteral("/opt/homebrew/bin/grok"));
        candidates.append(QStringLiteral("/usr/local/bin/grok"));
        if (context.platform == Platform::Linux)
            candidates.append(QStringLiteral("/usr/bin/grok"));
    }
    return candidates;
}

DiscoveryResult findExecutable(const QString& explicitPath, const DiscoveryContext& context) {
    const QString override = explicitPath.isEmpty()
                                 ? environmentValue(context, QStringLiteral("FAIFOCODE_GROK"))
                                 : explicitPath;
    if (!override.isEmpty()) {
        const QString path = normalizedPath(override, context.platform);
        if (isRunnable(context, path))
            return {path, {}};
        return {{},
                QStringLiteral("The Grok Build override is not a runnable absolute file path. "
                               "Check --grok or FAIFOCODE_GROK.")};
    }
    const QString found = findOnPath(context, QStringLiteral("grok"), wellKnownCandidates(context));
    if (!found.isEmpty())
        return {found, {}};
    return {{}, missingExecutableMessage()};
}

ProcessInvocation processInvocation(const QString& executable, const QStringList& arguments) {
    if (executable.isEmpty())
        return {{}, {}, missingExecutableMessage()};
    const auto command = tool_locations::npmCliCommand(
        executable, QStringLiteral("@xai-official/grok"), QStringLiteral("grok"));
    if (!command)
        return {{},
                {},
                QStringLiteral("FaifoCode cannot start Grok Build from %1. Install it again "
                               "with `%2`.")
                    .arg(executable, installCommand())};
    return {command->program, command->leadingArguments + arguments, {}};
}

QStringList agentArguments() {
    return {QStringLiteral("--no-auto-update"), QStringLiteral("--permission-mode"),
            QStringLiteral("default"), QStringLiteral("agent"), QStringLiteral("stdio")};
}

QStringList versionArguments() {
    return {QStringLiteral("--no-auto-update"), QStringLiteral("--version")};
}

QString installCommand() { return compat::policy(QStringLiteral("grok")).updateCommandFor({}); }

QString loginCommand(const QString& executable, const bool remote) {
    const QString program = tool_locations::isScriptWrapper(executable) ? QStringLiteral("grok.cmd")
                                                                        : QStringLiteral("grok");
    return remote ? program + QStringLiteral(" login --device-auth")
                  : program + QStringLiteral(" login");
}

QString missingExecutableMessage() {
    return QStringLiteral("Grok Build was not found. Install it with `%1` (needs Node.js 20 or "
                          "newer), then retry. For a custom install, set FaifoEngine's --grok "
                          "path.")
        .arg(installCommand());
}

QString notAuthenticatedMessage() {
    return QStringLiteral(
        "Grok Build needs sign-in. On the machine running FaifoEngine run `grok login` (or "
        "`grok login --device-auth` over SSH), or set XAI_API_KEY in that FaifoEngine's "
        "environment, then retry.");
}

QString noVersionMessage(const QString& executable) {
    return QStringLiteral("The program at %1 did not answer --version, so FaifoCode cannot tell "
                          "that it is Grok Build and does not run it.")
        .arg(executable);
}

QString safeExplanation(QString text) {
    const QString key = qEnvironmentVariable("XAI_API_KEY");
    if (!key.isEmpty())
        text.replace(key, QStringLiteral("[redacted]"));
    static const QRegularExpression token(QStringLiteral("xai-[A-Za-z0-9_-]{8,}"));
    static const QRegularExpression header(
        QStringLiteral("(?i)(authorization\\s*[:=]\\s*)[^\\r\\n]+"));
    static const QRegularExpression control(
        QStringLiteral("[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f\\x7f]"));
    text.replace(token, QStringLiteral("[redacted]"));
    text.replace(header, QStringLiteral("\\1[redacted]"));
    text.remove(control);
    return text.left(2000).trimmed();
}

} // namespace faifocode::daemon::grok_cli
