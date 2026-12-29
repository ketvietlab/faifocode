// SPDX-License-Identifier: MPL-2.0
// What the desktop's tabs for the agent's browser ask of the conversation and its transcript.
#include "agent/AgentMessageModel.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentSessionState.h"
#include "agent/CodexAppServer.h"
#include "agent/TranscriptActivityGroups.h"

namespace faifocode {

QString AgentSessionManager::activeSessionId(const QString& worktreePath) const {
    const auto found = sessions_.constFind(normalizedPath(worktreePath));
    return found == sessions_.cend() || !server_->usesDaemon() ? QString{} : (*found)->threadId;
}

QString AgentSessionManager::runningTurnId(const QString& sessionId) const {
    const SessionPtr session = sessionForThread(sessionId);
    return session ? session->turnId : QString{};
}

QString AgentMessageModel::latestBrowserKey() const {
    const QString server = QStringLiteral("faifocode_browser");
    for (auto row = items_.crbegin(); row != items_.crend(); ++row) {
        const QString subtype = row->value(QStringLiteral("subtype")).toString();
        const bool step = subtype == QStringLiteral("faifocodeBrowser") &&
                          !row->value(QStringLiteral("presentationHidden")).toBool();
        // A group of an older turn comes from the engine as a summary of its steps.
        const bool summary = subtype == QStringLiteral("daemonGroup") &&
                             row->value(QStringLiteral("groupSummary")).toString().contains(server);
        if (!step && !summary)
            continue;
        const QString leader = row->value(agent_message::activityGroupLeaderKeyName()).toString();
        if (step && !leader.isEmpty() && !groupExpanded(leader))
            return leader;
        return row->value(QStringLiteral("messageKey")).toString();
    }
    return {};
}

} // namespace faifocode
