#include "agent/AgentWorkspaceView.h"

#include <algorithm>

// The composer's side of a message whose images go to a remote host first (ADR 0144): its state
// per conversation, and the draft it leaves behind once the host has taken it.
namespace faifocode {

bool AgentWorkspaceView::imageSendActive() const {
    return imageSends_.value(composerScope_).value(QStringLiteral("active")).toBool();
}

void AgentWorkspaceView::setImageSendState(const QString& path, const QString& conversationId,
                                           const QVariantMap& state) {
    const QString scope = path + QLatin1Char(':') + conversationId;
    if (state.isEmpty())
        imageSends_.remove(scope);
    else
        imageSends_.insert(scope, state);
    // Guidance with images reports here instead of through finishSteering, and holds back only
    // its own conversation while they are sent.
    if (steeringPending_ && steeringScope_ == scope) {
        steeringPending_ = false;
        steeringAttachments_.clear();
        emit steeringPendingChanged();
        emit presentationStateChanged();
    }
    if (scope == composerScope_)
        emit imageSendChanged();
}

void AgentWorkspaceView::acceptImageSend(const QString& path, const QString& conversationId,
                                         const QVariantList& attachments) {
    const QString scope = path + QLatin1Char(':') + conversationId;
    dropSentAttachments(scope, attachments);
    emit steeringAccepted(scope, submittedDrafts_.take(scope));
}

void AgentWorkspaceView::dropSentAttachments(const QString& scope, const QVariantList& sent) {
    if (sent.isEmpty())
        return;
    const auto unsent = [&sent](QVariantList attachments) {
        attachments.removeIf([&sent](const QVariant& item) {
            const QString path = item.toMap().value(QStringLiteral("path")).toString();
            return std::any_of(sent.cbegin(), sent.cend(), [&path](const QVariant& taken) {
                return taken.toMap().value(QStringLiteral("path")).toString() == path;
            });
        });
        return attachments;
    };
    if (scope == composerScope_) {
        attachments_ = unsent(attachments_);
        attachmentDrafts_.insert(scope, attachments_);
        emit attachmentsChanged();
        saveAttachmentDraft(scope);
        return;
    }
    const QVariantList remaining =
        unsent(attachmentDrafts_.contains(scope) ? attachmentDrafts_.value(scope)
                                                 : loadAttachmentDraft(scope));
    attachmentDrafts_.insert(scope, remaining);
    saveAttachmentDraft(scope, remaining);
}

bool AgentWorkspaceView::imageSendHolds(const QString& path) const {
    const QVariantMap state = imageSends_.value(composerScope_);
    return state.value(QStringLiteral("active")).toBool() &&
           (state.value(QStringLiteral("files")).toStringList().contains(path) ||
            state.value(QStringLiteral("images")).toMap().contains(path));
}

bool AgentWorkspaceView::imageSendSubmitting(const QString& path) const {
    return imageSendHolds(path) &&
           imageSends_.value(composerScope_).value(QStringLiteral("phase")).toString() ==
               QStringLiteral("submitting");
}

void AgentWorkspaceView::settleImageSendAfterRemoval(const QString& path) {
    const auto found = imageSends_.find(composerScope_);
    if (found == imageSends_.end())
        return;
    QVariantMap images = found->value(QStringLiteral("images")).toMap();
    if (found->value(QStringLiteral("active")).toBool()) {
        if (imageSendHolds(path))
            emit imageSendCancelRequested();
        return;
    }
    // The error may be about the images together, so any removal is an answer to it.
    images.remove(path);
    if (images.isEmpty())
        imageSends_.erase(found);
    else
        found->insert(QStringLiteral("images"), images);
    emit imageSendChanged();
}

} // namespace faifocode
