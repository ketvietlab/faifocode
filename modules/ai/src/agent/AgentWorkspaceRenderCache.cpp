#include "agent/AgentMessageModel.h"
#include "agent/AgentWorkspaceView.h"

#include <QMetaObject>
#include <QQuickItem>
#include <QQuickView>

namespace faifocode {

void AgentWorkspaceView::touchRenderTranscript(const QString& scope) {
    activeRenderScope_ = scope;
    renderLastUsed_.insert(scope, transcript_cache::nextUse());
    transcript_cache::enforce();
}

void AgentWorkspaceView::collectRenderTranscripts(std::vector<transcript_cache::Entry>& entries) {
    for (auto it = renderLastUsed_.cbegin(); it != renderLastUsed_.cend(); ++it) {
        const auto model = messageModels_.value(it.key());
        if (!model)
            continue;
        // A model shares its strings with the session rows; its blocks, indexes and
        // geometry add about half as much again.
        transcript_cache::Entry entry{it.value(), model->estimatedSourceBytes() / 2, {}};
        if (it.key() != activeRenderScope_)
            entry.release = [this, scope = it.key()] { releaseRenderTranscript(scope); };
        entries.push_back(std::move(entry));
    }
}

void AgentWorkspaceView::releaseRenderTranscript(const QString& scope) {
    if (!view_ || !view_->rootObject() || activeRenderScope_ == scope)
        return;
    QMetaObject::invokeMethod(view_->rootObject(), "releaseSessionTranscript",
                              Q_ARG(QVariant, scope));
    renderLastUsed_.remove(scope);
    if (auto model = messageModels_.take(scope))
        model->deleteLater();
}

int AgentWorkspaceView::benchmarkWarmTranscriptCount() const {
    if (!view_ || !view_->rootObject())
        return 0;
    QVariant count;
    QMetaObject::invokeMethod(view_->rootObject(), "warmTranscriptCount",
                              Q_RETURN_ARG(QVariant, count));
    return count.toInt();
}

bool AgentWorkspaceView::benchmarkUsableViewport() const {
    if (!view_ || !view_->rootObject())
        return false;
    QList<QQuickItem*> pending{view_->rootObject()};
    while (!pending.isEmpty()) {
        auto* item = pending.takeLast();
        pending.append(item->childItems());
        if (item->objectName() == QStringLiteral("messageBody") &&
            item->property("renderInViewport").toBool() &&
            item->property("sourceInitialized").toBool() &&
            !item->property("text").toString().isEmpty())
            return true;
    }
    return false;
}

} // namespace faifocode
