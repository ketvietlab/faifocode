#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QVariantMap>

namespace faifocode::agent_message {

// The mock's note for a message this conversation sent to another agent: "Message to
// @agent/8941", then "DS Icon · Claude · Replied" and the start of the text. One note follows
// its message: later states and the reply update it instead of adding rows.
// Empty for anything else (incoming notices, reviews), which keeps its own presentation.
QVariantMap agentNote(const QJsonObject& data, const QString& itemId);
// A note's item id, "agent-message:<id>", which keeps one key across turns and pages; empty
// when the event has no note.
inline constexpr QLatin1StringView agentNoteItemPrefix{"agent-message:"};
QString agentNoteItemId(const QJsonObject& data);
// The transcript key of the note for that message.
QString agentNoteKey(const QString& messageId);
// Folds a later state of the same message into its note, keeping what only the first knew.
QVariantMap mergedAgentNote(const QVariantMap& note, const QVariantMap& update);
// The note marked replied, when an agent's reply names its message.
QVariantMap repliedAgentNote(const QVariantMap& note);
// The messages a delivered agent turn answers (`reply_to` of its replies).
QStringList agentRepliesTo(const QJsonArray& agentMessages);

} // namespace faifocode::agent_message
