#include "machine/MachineRichTranscript.h"

#include "ThisMachine.h"
#include "agent/AgentMessageModel.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/DaemonTranscriptProjection.h"
#include "machine/MachineConversationSession.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace faifocode {

namespace {

QString keyOf(const QVariant& row) {
    return row.toMap().value(QStringLiteral("messageKey")).toString();
}

bool sameKeys(const QVariantList& left, qsizetype leftStart, const QVariantList& right,
              qsizetype rightStart, qsizetype count) {
    for (qsizetype index = 0; index < count; ++index)
        if (keyOf(left.at(leftStart + index)) != keyOf(right.at(rightStart + index)))
            return false;
    return true;
}

// Whether the agent has moved to another worktree since the conversation began. Each prompt and
// each move carries the revision of its worktree, so the loaded events tell.
bool movedWorktree(const QJsonArray& events) {
    return std::any_of(events.cbegin(), events.cend(), [](const QJsonValue& value) {
        const QJsonObject event = value.toObject();
        return event.value(QLatin1String("event_type")) ==
                   QLatin1String("conversation.context_changed") ||
               event.value(QLatin1String("payload"))
                       .toObject()
                       .value(QLatin1String("context_revision"))
                       .toInteger() > 1;
    });
}

} // namespace

MachineRichTranscript::MachineRichTranscript(QWidget* parent) : QObject(parent) {
    view_ = new AgentWorkspaceView(parent);
    view_->setObjectName(QStringLiteral("machineRichTranscript"));
    view_->setTranscriptOnly(
        tr("This file is on the other machine. Open it there; this %1 cannot open, diff or "
           "reveal it.")
            .arg(faifocode::remote::machineNoun()));
    view_->setMachineImageReader([this](const QJsonObject& request, const auto& reply) {
        if (session_ == nullptr)
            reply({}, tr("The other computer is not connected."));
        else
            session_->readMedia(request, reply);
    });
    view_->resetMessages({}, {});
    connect(view_, &AgentWorkspaceView::composerErrorOccurred, this,
            &MachineRichTranscript::actionRefused);
    connect(view_, &AgentWorkspaceView::olderMessagesRequested, this,
            [this](double, double, const qint64 token) {
                if (token > 0)
                    requestToken_ = token;
                if (session_ != nullptr && session_->hasOlder() && !session_->loadingOlder())
                    session_->loadOlder();
                // A request the session declines (nothing older, or one in flight) still
                // completes for the renderer, so its paging never waits on it.
                publishHistory();
            });
    connect(view_, &AgentWorkspaceView::conversationCopyRequested, this,
            [this] { view_->copyText(view_->transcriptCopyText()); });
}

void MachineRichTranscript::show(MachineConversationSession* session) {
    if (session_ != session) {
        if (session_ != nullptr)
            disconnect(session_, &MachineConversationSession::reconnected, this, nullptr);
        if (session != nullptr)
            connect(session, &MachineConversationSession::reconnected, this,
                    [this] { view_->retryMachineImages(); });
    }
    session_ = session;
    if (session == nullptr) {
        sync({}, {});
    } else {
        view_->setExecutionContextSwitched(movedWorktree(session->transcript().events()));
        const QString scope = session->machineId() + QLatin1Char('\n') + session->sessionId();
        sync(scope, agent_message::daemonWindowMessages(
                        {{QStringLiteral("events"), session->transcript().events()}},
                        mcp_media::Machine::Other));
    }
    publishHistory();
}

void MachineRichTranscript::sync(const QString& scope, const QVariantList& rows) {
    if (scope != scope_ || rows_.isEmpty()) {
        scope_ = scope;
        rows_ = rows;
        view_->resetMessages(rows, scope);
        return;
    }
    if (rows == rows_)
        return;
    const QVariantList before = std::exchange(rows_, rows);
    const qsizetype added = rows.size() - before.size();
    // An older page: what was shown keeps its keys at the tail of the new rows. A row the page
    // completes (an answer streamed across both pages) is updated in place after the prepend.
    if (added > 0 && sameKeys(before, 0, rows, added, before.size())) {
        view_->prependMessages(rows.mid(0, added));
        updateChanged(rows);
        return;
    }
    // A live event: the rows shown keep their keys; the last ones changed or new ones follow.
    if (added >= 0 && sameKeys(before, 0, rows, 0, before.size())) {
        for (qsizetype index = 0; index < before.size(); ++index)
            if (before.at(index) != rows.at(index))
                view_->updateMessage(int(index), rows.at(index).toMap());
        for (qsizetype index = before.size(); index < rows.size(); ++index)
            view_->appendMessage(rows.at(index).toMap());
        return;
    }
    // An older page that joined a turn split across pages: the renderer keeps the rows that
    // stay and replaces the rest.
    if (added > 0 && sameKeys(before, 1, rows, added + 1, before.size() - 1)) {
        view_->replaceMessageWindow(rows);
        // The renderer keeps the rows that stay as they were; the page may have completed them.
        updateChanged(rows);
        return;
    }
    view_->resetMessages(rows, scope);
}

void MachineRichTranscript::updateChanged(const QVariantList& rows) {
    const AgentMessageModel* model = view_->messageModel();
    if (model == nullptr || model->sourceCount() != rows.size())
        return;
    for (qsizetype index = 0; index < rows.size(); ++index)
        if (keyOf(rows.at(index)) ==
                model->source(int(index)).value(QStringLiteral("messageKey")).toString() &&
            QVariant(model->source(int(index))) != rows.at(index))
            view_->updateMessage(int(index), rows.at(index).toMap());
}

void MachineRichTranscript::publishHistory() {
    const bool open = session_ != nullptr;
    view_->setHistoryState({{QStringLiteral("hasOlder"), open && session_->hasOlder()},
                            {QStringLiteral("hasNewer"), false},
                            {QStringLiteral("loading"), open && session_->loadingOlder()},
                            {QStringLiteral("requestToken"), requestToken_}});
}

} // namespace faifocode
