#pragma once

#include "agents/AgentBroker.h"
#include "storage/AgentMessageRecord.h"

#include <QJsonArray>
#include <QList>
#include <QString>

namespace faifocode::daemon::agent_messaging {

// "4821" from "4821", "#4821" or "@agent/4821", trimmed; other text unchanged.
[[nodiscard]] QString bareNumber(const QString& reference);
// Host policy for the injected faifocode_agents tools, followed by commandInstructions().
[[nodiscard]] QString toolInstructions();
// How every conversation writes the shell commands it runs: the user reads them in the
// transcript, so each step goes on its own line under a comment that says what it does.
[[nodiscard]] QString commandInstructions();
// ADR 0114: conversation-specific team settings. The developer lane is a name.
struct TeamRoleContext final {
    QString team;
    QString goal;
    QString role;
    QString lane;
    QString mergePolicy;
    QString integrationBranch;
    bool leaderWritesRequirements{true};
    // The user plans with the leader first; no task is created until the user ends planning.
    bool planning{false};
    // Planning by pull request: the plan branch while planning is open, and whether the team
    // keeps its plan in Git rather than in the shared Markdown document.
    QString planBranch;
    bool planInGit{false};
    // Content fallback (auto/en/vi). Prompt instructions win; application chrome is English.
    QString language;
};
[[nodiscard]] QString teamInstructions(const QString& role);
[[nodiscard]] QString conversationContext(const QString& number, const TeamRoleContext& context);
// Provider input for delivered messages: each is framed as a peer's message, not user text.
[[nodiscard]] QString deliveryText(const QList<AgentMessageRecord>& messages);
// True for text deliveryText framed, or a title or preview cut from it: the envelope's marker
// is delivery metadata, never a conversation's subject (T-26).
[[nodiscard]] bool isDeliveryText(const QString& text);
// Replaces the user-facing response guidance in turns a message started. `messages` are the
// delivered `agent_messages`; whether one expects a reply decides if the final message is sent.
[[nodiscard]] QString automaticTurnGuidance(const QJsonArray& messages,
                                            bool keepsWorkReport = true);
// The turn's worktree and context revision: whole when they changed since the last turn this
// provider thread completed, one line of facts otherwise (ADR 2026-12-21).
[[nodiscard]] QString executionContextText(const QJsonObject& context, bool changed);
// Conversations the user referenced with `#NNNN` or `@agent/NNNN`.
[[nodiscard]] QString referenceText(const QList<AgentConversation>& conversations);

} // namespace faifocode::daemon::agent_messaging
