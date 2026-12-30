// Scrolling the sidebar to what another page opened (SidebarRepositoryListReveal.cpp unfolds it).
#include "FaifoSidebarTree.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarControls.h"

#include <QCoreApplication>
#include <QLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>

namespace faifocode {

void ActivityBar::reveal(const QString& teamId, const QString& sessionId,
                         const QString& machineId) {
    auto* list = sections_->list(machineId);
    revealing_ = list != nullptr ? list : repositoryList();
    revealing_->reveal(teamId, sessionId);
}

void ActivityBar::scrollToRevealed() {
    auto* list = revealing_ ? revealing_.data() : repositoryList();
    QWidget* target = list->revealedWidget();
    if (target == nullptr || !target->isVisibleTo(list)) {
        // The filter hides it: the user asked for this one now. The rows that come back have no
        // place yet, so it scrolls once they are laid out.
        if (repositoryFilter_->clearFilter())
            QTimer::singleShot(0, this, &ActivityBar::scrollToRevealed);
        return;
    }
    QWidget* body = contextScroll_->widget();
    // The list sits inside its section, so rows just unfolded grow one level at a time, from the
    // inside out; the scroll area then makes the body as tall as they need.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    for (QWidget* part = target->parentWidget(); part != nullptr; part = part->parentWidget()) {
        if (QLayout* layout = part->layout()) {
            layout->invalidate();
            layout->activate();
        }
        if (part == body)
            break;
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    const int margin = InterfaceZoomMetrics::geometry(24, chrome_geometry::zoomPercent(this));
    // An open conversation is marked on its row. A team's branch is not, so it goes to the top,
    // with its members under it.
    if (qobject_cast<faifo::SidebarRow*>(target) != nullptr)
        contextScroll_->ensureWidgetVisible(target, 0, margin);
    else
        contextScroll_->verticalScrollBar()->setValue(target->mapTo(body, QPoint()).y() - margin);
}

} // namespace faifocode
