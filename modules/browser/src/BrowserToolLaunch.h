#pragma once

#include "ToolPackageRegistry.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>

namespace faifocode::browser_tools {

// Shared host policy for every provider. Missing runtime, disabled tools or invalid
// settings return no launch; provider-supplied turn input never selects a server.
[[nodiscard]] std::optional<ToolLaunch> configuredBrowserLaunch(const Settings& settings,
                                                                const QString& searchStart,
                                                                const QString& artifactsDirectory);
[[nodiscard]] std::optional<ToolLaunch> browserLaunchFromUserSettings(const QString& searchStart);
[[nodiscard]] QJsonObject claudeMcpServers(const std::optional<ToolLaunch>& launch);
[[nodiscard]] QJsonArray acpMcpServers(const std::optional<ToolLaunch>& launch);

// A host that cannot call the server's tools itself (ACP) ends a conversation's turn by writing
// the time to this file; the server then closes the browser sessions opened before it
// (apps/browser/src/mcp.mjs). One file per conversation, under the launch's artifacts directory.
inline constexpr auto turnEndFileVariable = "FAIFOCODE_BROWSER_TURN_END_FILE";
[[nodiscard]] QString turnEndSignalFile(const QString& artifactsDirectory,
                                        const QString& conversationId);
bool signalTurnEnd(const QString& path);

// The skill of the runtime the daemon launches: the bundled one, else the source checkout named
// in settings or containing `applicationDir`. Never the open repository, which may be untrusted.
[[nodiscard]] QString
browserSkillFile(const Settings& settings,
                 const QString& applicationDir = QCoreApplication::applicationDirPath());

} // namespace faifocode::browser_tools
