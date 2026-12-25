#pragma once

#include "providers/CliDiscovery.h"

#include <QJsonObject>

// The user-installed xAI Grok Build CLI (`grok agent stdio`). Sign-in stays with the CLI.
namespace faifocode::daemon::grok_cli {

using cli_discovery::DiscoveryContext;
using cli_discovery::Platform;
using cli_discovery::systemDiscoveryContext;

struct DiscoveryResult final {
    QString executable;
    QString error;
};

[[nodiscard]] QStringList wellKnownCandidates(const DiscoveryContext& context);
// Overrides (--grok, FAIFOCODE_GROK) must be runnable absolute file paths and do not fall
// through to discovery. `agent` is never looked for: the Cursor CLI owns that name too.
[[nodiscard]] DiscoveryResult findExecutable(const QString& explicitPath,
                                             const DiscoveryContext& context);

struct ProcessInvocation final {
    QString program;
    QStringList arguments;
    QString error;
};
// `arguments` for `executable`; a Windows npm shim is replaced by node and its bin script.
[[nodiscard]] ProcessInvocation processInvocation(const QString& executable,
                                                  const QStringList& arguments);
// `--permission-mode default` outranks an always-approve setting in the user's config.
[[nodiscard]] QStringList agentArguments();
[[nodiscard]] QStringList versionArguments();

[[nodiscard]] QString installCommand();
[[nodiscard]] QString loginCommand(const QString& executable, bool remote);
[[nodiscard]] QString missingExecutableMessage();
[[nodiscard]] QString notAuthenticatedMessage();
[[nodiscard]] QString noVersionMessage(const QString& executable);
// Provider output is untrusted; drop anything shaped like an xAI key or token.
[[nodiscard]] QString safeExplanation(QString text);

} // namespace faifocode::daemon::grok_cli
