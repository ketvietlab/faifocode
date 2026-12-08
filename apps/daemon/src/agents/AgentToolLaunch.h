#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode::daemon::agent_tools {

// ADR 0027: the ketplus_agents MCP server is the daemon executable in its MCP mode. It reaches
// the daemon's local socket with one conversation's capability token.
inline constexpr auto serverName = "ketplus_agents";
inline constexpr auto mcpArgument = "--mcp-agents";
inline constexpr auto socketVariable = "KETPLUS_AGENT_SOCKET";
inline constexpr auto tokenVariable = "KETPLUS_AGENT_TOKEN";
inline constexpr auto mutationVariable = "KETPLUS_AGENT_MUTATION_TOKEN";
inline constexpr auto epochVariable = "KETPLUS_AGENT_TRANSPORT_EPOCH";

inline constexpr auto preloadVariable = "KETPLUS_AGENT_PRELOAD_DEVELOPER_TOOLS";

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
// a nested `mcp_servers` object would replace them (ketplus_browser included).
[[nodiscard]] QJsonObject codexConfig(const Launch& launch);

} // namespace faifocode::daemon::agent_tools
