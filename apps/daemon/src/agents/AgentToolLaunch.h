#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode::daemon::agent_tools {

// ADR 0027: the faifocode_agents MCP server is the daemon executable in its MCP mode. It reaches
// the daemon's local socket with one conversation's capability token.
inline constexpr auto serverName = "faifocode_agents";
inline constexpr auto mcpArgument = "--mcp-agents";
inline constexpr auto socketVariable = "FAIFOCODE_AGENT_SOCKET";
inline constexpr auto tokenVariable = "FAIFOCODE_AGENT_TOKEN";
inline constexpr auto mutationVariable = "FAIFOCODE_AGENT_MUTATION_TOKEN";
inline constexpr auto epochVariable = "FAIFOCODE_AGENT_TRANSPORT_EPOCH";

inline constexpr auto preloadVariable = "FAIFOCODE_AGENT_PRELOAD_DEVELOPER_TOOLS";

struct Launch final {
    QString command;
    QString socket;
    QString token;
    QString mutationCredential;
    QString transportEpoch;
};

// Claude SDK `mcpServers` entry.
[[nodiscard]] QJsonObject claudeServer(const Launch& launch, bool preloadDeveloperTools = false);
// ACP `mcpServers` element.
[[nodiscard]] QJsonObject acpServer(const Launch& launch);
// Codex per-thread `config` entries. Dotted keys add this server beside the process-level ones;
// a nested `mcp_servers` object would replace them (faifocode_browser included).
[[nodiscard]] QJsonObject codexConfig(const Launch& launch);

} // namespace faifocode::daemon::agent_tools
