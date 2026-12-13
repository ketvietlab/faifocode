// Internal to SidebarRepositoryList: what its source files share.
#pragma once

#include "FaifoConversationRow.h"

#include <QSet>
#include <QString>
#include <QVariantMap>

namespace faifocode::sidebar_list {

// Conversations a repository shows before "Show N more".
inline constexpr int kPreviewConversationCount = 5;
// The five newest, plus every running or selected conversation and every one in `revealed`:
// those are added, never take one of the five, so selecting a conversation further down does
// not hide the fifth row. All of them with `showAll`.
[[nodiscard]] QSet<QString> previewedConversationIds(const QVariantList& conversations,
                                                     bool showAll,
                                                     const QSet<QString>& revealed = {});

// A conversation's state as the sidebar shows it.
[[nodiscard]] faifo::ConversationStatus conversationStatus(const QVariantMap& conversation);
// The conversation whose message started a running turn; empty once the turn ends.
[[nodiscard]] QString runningAgentSender(const QVariantMap& conversation);
// Whether a conversation waits for the user: a question, a reply, an error, a job that needs
// attention, or a finished turn not opened yet.
[[nodiscard]] bool waitsForUser(const QVariantMap& conversation, bool seen);

} // namespace faifocode::sidebar_list
