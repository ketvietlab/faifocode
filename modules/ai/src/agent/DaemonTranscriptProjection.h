#pragma once

#include "agent/McpToolResultMedia.h"

#include <QJsonObject>
#include <QSet>
#include <QVariantList>

namespace faifocode::agent_message {

struct DaemonDisplayState final {
    QString status;
    bool running;
};
DaemonDisplayState daemonDisplayState(const QString& state);

// Canonical transcript identities shared by the window projection and live
// event handling, so a live echo and its replayed row compare equal.
QString daemonMessageKey(qint64 turnSequence, const QString& itemId);
QString daemonTurnId(qint64 turnSequence);
QString daemonUserItemId(qint64 cursor);
QString daemonNoticeItemId(qint64 cursor);

// Muted transcript note for a `provider.request_declined` daemon event.
QString providerRequestDeclinedText(const QJsonObject& data);
// Note and title for a `provider.protocol_error` event (ADR 0015 §5): a known provider
// message lacked a required field and was skipped.
QString providerProtocolErrorText(const QJsonObject& data);
QString providerProtocolErrorTitle();
// Title of the note for a `provider.runtime` event (an untested or unreadable CLI version).
QString providerRuntimeNoticeTitle();
// Title of a provider failure's row, live or projected from `runtime.error`.
QString agentErrorTitle();
// What an approval asks to use, as the mock's "Approval needed · <tool>": Background task,
// Command, File change, an MCP server's tool, or the Claude or Cursor tool.
QString approvalToolLabel(const QJsonObject& details);
// An approval's end: "approved", "denied" or "expired"; "resolved" when the journal predates
// the decision.
QString approvalOutcome(const QString& eventType, const QJsonObject& data);
// One approval from two rows with its key: a request and its receipt from different pages, or
// a pending card and the receipt that settled it. The receipt wins; the request keeps its
// tool and command. A row without them stays hidden until its request is read.
QVariantMap joinedApprovalRows(const QVariantMap& older, const QVariantMap& newer);
// A failure's row as the mock words it when the provider's message says what happened: its
// process exited, or the model is at capacity (subtype "modelCapacity", which offers to
// switch the model). Other failures keep agentErrorTitle() and the message.
void presentAgentError(QVariantMap& entry, const QString& message);
QVariantMap providerNoticeMessage(const QString& text, const QString& itemId,
                                  const QString& title = QStringLiteral("Request declined"));
// A user.message the daemon wrote itself, a background task's wake or an idle compaction
// (ADR 0139), as a notice; empty for anything a person or an agent sent.
QVariantMap backgroundTaskWakeNotice(const QJsonObject& data, const QString& itemId);
// ADR 0027: a user row another conversation's agent wrote (`origin: agent`) shows its sender.
void markAgentOrigin(QVariantMap& entry, const QJsonArray& agentMessages);
// Note and title for an `agent_message.state` event (held, failed or expired message).
QString agentMessageStateText(const QJsonObject& data);
QString agentMessageNoticeTitle();
QVariantMap agentMessageNotice(const QJsonObject& data, const QString& itemId);

// Pure presentation projection. Historical events must never change runtime
// lifecycle or submit/resolve approvals.
// Rows are labelled "Codex" by the shared formatter; a row another provider wrote says so.
void labelProvider(QVariantMap& entry, const QString& provider);

QVariantMap daemonActivityGroupMessage(const QJsonObject& summary, qint64 turnSequence,
                                       mcp_media::Machine machine = mcp_media::Machine::This);
// The reasoning item still running at the end of the newest window, if any. A state-only
// thought has no row, so it is read from the events.
QSet<QString> openThoughts(const QJsonObject& page);

QVariantList daemonWindowMessages(const QJsonObject& page,
                                  mcp_media::Machine machine = mcp_media::Machine::This);
QVariantList mergeDaemonHistory(const QVariantList& older, const QVariantList& newer);
QVariantMap decisionCard(const QJsonObject& request, bool active, const QJsonObject& receipt = {});

} // namespace faifocode::agent_message
