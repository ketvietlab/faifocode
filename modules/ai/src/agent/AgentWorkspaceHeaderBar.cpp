#include "agent/AgentWorkspaceView.h"
#include "agent/QmlViewLoader.h"

#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QtMath>

namespace faifocode {
namespace {
// Whether `point` (scene coordinates) is on an item under `item` that takes mouse presses.
bool takesPresses(QQuickItem* item, const QPointF& point) {
    for (QQuickItem* child : item->childItems()) {
        if (!child->isVisible())
            continue;
        // The header's own drag item covers it all and is not a control.
        if (child->acceptedMouseButtons() != Qt::NoButton &&
            child->objectName() != QStringLiteral("headerDragArea") &&
            child->contains(child->mapFromScene(point)))
            return true;
        if (takesPresses(child, point))
            return true;
    }
    return false;
}
} // namespace

bool AgentWorkspaceView::headerDragAreaAt(const QPoint& position) const {
    const std::pair<const QWidget*, const QQuickView*> views[] = {{container_, view_},
                                                                  {headerBar_, headerBarView_}};
    for (const auto& [container, view] : views) {
        if (container == nullptr || view == nullptr || view->rootObject() == nullptr ||
            container->window()->childAt(position) != container)
            continue;
        QQuickItem* root = view->rootObject();
        const auto name = QStringLiteral("agentWorkspaceHeader");
        auto* header = root->objectName() == name ? root : root->findChild<QQuickItem*>(name);
        if (header == nullptr || !header->isVisible())
            continue;
        const QPointF point = container->mapFrom(container->window(), position);
        if (header->contains(header->mapFromScene(point)))
            return !takesPresses(header, point);
    }
    return false;
}

void AgentWorkspaceView::setConversationView(const QString& view, const bool enabled) {
    if (view == conversationView_ && enabled == conversationViewsEnabled_)
        return;
    conversationView_ = view;
    conversationViewsEnabled_ = enabled;
    emit conversationViewChanged();
}

QWidget* AgentWorkspaceView::createHeaderBar(QWidget* parent) {
    if (headerBar_ != nullptr)
        return headerBar_;
    // The same engine, so `agentHost`, the kit's theme and its zoom are this view's own.
    headerBarView_ = new QQuickView(view_->engine(), nullptr);
    headerBarView_->setResizeMode(QQuickView::SizeRootObjectToView);
    headerBarView_->setColor(view_->color());
    loadQmlView(headerBarView_, QUrl(QStringLiteral("qrc:/agent/AgentWorkspaceHeaderBar.qml")));
    // The container owns the window from here on.
    auto* bar = QWidget::createWindowContainer(headerBarView_, parent);
    bar->setObjectName(QStringLiteral("agentWorkspaceHeaderBar"));
    bar->setFocusPolicy(Qt::ClickFocus);
    headerBar_ = bar;
    if (auto* root = headerBarView_->rootObject()) {
        const auto follow = [bar, root] { bar->setFixedHeight(qCeil(root->implicitHeight())); };
        connect(root, &QQuickItem::implicitHeightChanged, bar, follow);
        follow();
    }
    return bar;
}

void AgentWorkspaceView::destroyHeaderBar() {
    if (headerBarView_ == nullptr)
        return;
    // The bar's items bind to `agentHost` and use this view's engine: unload them first.
    if (headerBar_ != nullptr) {
        headerBarView_->setSource(QUrl());
        delete headerBar_;
    }
    headerBarView_ = nullptr;
}

} // namespace faifocode
