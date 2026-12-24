#include "agent/AgentWorkspaceView.h"

// Terminal text in the composer (#606): a file of ours that waits in a conversation's draft like
// any other attachment. The file goes when the user removes it or once the host has the message.
namespace faifocode {

QVariantList AgentWorkspaceView::draftAttachments(const QString& scope) const {
    if (scope == composerScope_)
        return attachments_;
    const auto draft = attachmentDrafts_.constFind(scope);
    return draft != attachmentDrafts_.cend() ? *draft : loadAttachmentDraft(scope);
}

void AgentWorkspaceView::setDraftAttachments(const QString& scope,
                                             const QVariantList& attachments) {
    attachmentDrafts_.insert(scope, attachments);
    if (scope == composerScope_) {
        attachments_ = attachments;
        emit attachmentsChanged();
    }
    saveAttachmentDraft(scope, attachments);
}

QString AgentWorkspaceView::attachTerminalText(const QString& path, const QString& conversationId,
                                               const terminal_attachment::Content& content) {
    const QString scope = path + QLatin1Char(':') + conversationId;
    QVariantList attachments = draftAttachments(scope);
    if (attachments.size() >= terminal_attachment::maximumAttachments)
        return tr("That conversation's message already has %1 attachments. Remove one first.")
            .arg(attachments.size());
    const QVariantMap attachment = terminal_attachment::save(content);
    if (attachment.isEmpty())
        return tr("The terminal text could not be saved, so nothing was attached.");
    attachments.append(attachment);
    setDraftAttachments(scope, attachments);
    return {};
}

QString AgentWorkspaceView::terminalAttachmentText(const QString& path) const {
    return terminal_attachment::read(path);
}

void AgentWorkspaceView::settleSubmission(const QString& path, const QString& conversationId,
                                          const bool failed) {
    const QString scope = path + QLatin1Char(':') + conversationId;
    const QVariantList submitted = submittedTerminalText_.take(scope);
    if (submitted.isEmpty())
        return;
    if (failed) {
        setDraftAttachments(scope, submitted + draftAttachments(scope));
        return;
    }
    for (const QVariant& attachment : submitted)
        terminal_attachment::remove(attachment.toMap().value(QStringLiteral("path")).toString());
}

void AgentWorkspaceView::dropConversationAttachments(const QString& path,
                                                     const QString& conversationId) {
    const QString scope = path + QLatin1Char(':') + conversationId;
    const QVariantList dropped = draftAttachments(scope) + submittedTerminalText_.take(scope);
    if (dropped.isEmpty())
        return;
    setDraftAttachments(scope, {});
    for (const QVariant& attachment : dropped)
        terminal_attachment::remove(attachment.toMap().value(QStringLiteral("path")).toString());
}

} // namespace faifocode
