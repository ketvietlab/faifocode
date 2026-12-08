#include "editor/EditorWidget.h"

#include "FaifoAppearance.h"
#include "FaifoChrome.h"

#include <QDir>
#include <QHBoxLayout>
#include <QResizeEvent>

namespace faifocode {

void EditorWidget::setBreadcrumbPath(const QString& path) {
    if (!breadcrumb_) {
        breadcrumb_ = new faifo::Breadcrumb(this);
        breadcrumb_->setObjectName(QStringLiteral("editorBreadcrumb"));
        connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
                [this] { updateBreadcrumbGeometry(); });
    }
    breadcrumb_->setPath(QDir::fromNativeSeparators(path).split('/', Qt::SkipEmptyParts));
    breadcrumb_->setToolTip(path);
    breadcrumb_->setVisible(!path.isEmpty());
    updateBreadcrumbGeometry();
}

void EditorWidget::addBreadcrumbAction(QWidget* action) {
    if (!breadcrumb_)
        setBreadcrumbPath({});
    breadcrumb_->actions()->addWidget(action);
}

void EditorWidget::updateBreadcrumbGeometry() {
    const int height = breadcrumb_ && !breadcrumb_->isHidden() ? breadcrumb_->height() : 0;
    if (viewportMargins().top() != height)
        setViewportMargins(0, height, 0, 0);
    if (breadcrumb_)
        breadcrumb_->setGeometry(contentsRect().left(), contentsRect().top(),
                                 contentsRect().width(), height);
}

void EditorWidget::resizeEvent(QResizeEvent* event) {
    ScintillaEditBase::resizeEvent(event);
    updateBreadcrumbGeometry();
}

} // namespace faifocode
