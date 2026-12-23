#pragma once

#include "agent/AgentWorkspaceView.h"
#include "app/MainWindow.h"
#include "ui/CaptionButtons.h"
#include "ui/TitleBand.h"

#include "FaifoSegmentedControl.h"

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QComboBox>
#include <QGuiApplication>
#include <QLineEdit>
#include <QQuickItem>
#include <QQuickView>
#include <QTabBar>

#include <utility>

// What the tests of the one-band header (OneBandHeader) share: where things sit in a main
// window, the widgets and the QML items of the conversation headers alike.
namespace title_band_test {

inline QRect inWindow(const QWidget* widget) {
    return {widget->mapTo(widget->window(), QPoint()), widget->size()};
}

// What of a widget can show: its rectangle clipped by every parent below the window.
inline QRect shownInWindow(const QWidget* widget) {
    QRect rect = inWindow(widget);
    for (const auto* parent = widget->parentWidget(); parent != nullptr && !parent->isWindow();
         parent = parent->parentWidget())
        rect &= inWindow(parent);
    return rect;
}

inline faifocode::CaptionButtons* captions(const faifocode::MainWindow& window) {
    return window.findChild<faifocode::CaptionButtons*>(QStringLiteral("captionButtons"));
}

inline faifocode::TitleBand* productBand(const faifocode::MainWindow& window) {
    return window.findChild<faifocode::TitleBand*>(QStringLiteral("productTitleBand"));
}

inline QQuickItem* headerItem(const faifocode::MainWindow& window, const char* name) {
    auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
    if (view == nullptr || view->quickView()->rootObject() == nullptr)
        return nullptr;
    return view->quickView()->rootObject()->findChild<QQuickItem*>(QString::fromLatin1(name));
}

struct Control {
    QString name;
    QRect rect; // in the window
};

inline void collectPressable(QQuickItem* item, const QPoint& viewOrigin, QList<Control>& found) {
    for (QQuickItem* child : item->childItems()) {
        if (!child->isVisible())
            continue;
        if (child->acceptedMouseButtons() != Qt::NoButton && child->width() > 0 &&
            child->height() > 0 && child->objectName() != QStringLiteral("headerDragArea")) {
            const QRect rect =
                child->mapRectToScene(child->boundingRect()).toAlignedRect().translated(viewOrigin);
            found.append({child->objectName().isEmpty()
                              ? QString::fromLatin1(child->metaObject()->className())
                              : child->objectName(),
                          rect});
        }
        collectPressable(child, viewOrigin, found);
    }
}

// The controls of every conversation header that is on screen.
inline QList<Control> headerControls(const faifocode::MainWindow& window) {
    QList<Control> found;
    const QPoint origin = window.mapToGlobal(QPoint());
    for (QWindow* each : QGuiApplication::allWindows()) {
        auto* view = qobject_cast<QQuickView*>(each);
        if (view == nullptr || !view->isVisible() || view->rootObject() == nullptr)
            continue;
        const auto name = QStringLiteral("agentWorkspaceHeader");
        QQuickItem* root = view->rootObject();
        auto* header = root->objectName() == name ? root : root->findChild<QQuickItem*>(name);
        if (header != nullptr && header->isVisible())
            collectPressable(header, view->mapToGlobal(QPoint()) - origin, found);
    }
    return found;
}

// Every visible control of the window, header items included, leaving the window buttons out.
inline QList<Control> controls(const faifocode::MainWindow& window) {
    const auto* buttons = captions(window);
    QList<Control> found = headerControls(window);
    for (const auto* widget : window.findChildren<QWidget*>()) {
        if (!widget->isVisible() || widget->window() != &window ||
            (buttons != nullptr && (widget == buttons || buttons->isAncestorOf(widget))))
            continue;
        const QString name = widget->objectName().isEmpty()
                                 ? QString::fromLatin1(widget->metaObject()->className())
                                 : widget->objectName();
        if (const auto* bar = qobject_cast<const QTabBar*>(widget)) {
            for (int index = 0; index < bar->count(); ++index) {
                const QRect tab =
                    bar->tabRect(index).translated(inWindow(bar).topLeft()) & shownInWindow(bar);
                if (!tab.isEmpty())
                    found.append({QStringLiteral("tab %1").arg(bar->tabText(index)), tab});
            }
            continue;
        }
        if (qobject_cast<const QAbstractButton*>(widget) == nullptr &&
            qobject_cast<const QAbstractSlider*>(widget) == nullptr &&
            qobject_cast<const QComboBox*>(widget) == nullptr &&
            qobject_cast<const QLineEdit*>(widget) == nullptr &&
            qobject_cast<const faifo::SegmentedControl*>(widget) == nullptr &&
            name != QStringLiteral("productSidebarResizeHandle"))
            continue;
        const QRect rect = shownInWindow(widget);
        if (!rect.isEmpty())
            found.append({name, rect});
    }
    return found;
}

// The names of the controls that reach into `area`; empty when it is clear.
inline QString controlsIn(const faifocode::MainWindow& window, const QRect& area) {
    QStringList found;
    for (const auto& control : controls(window)) {
        if (control.rect.intersects(area))
            found.append(control.name);
    }
    return found.join(QStringLiteral(", "));
}

inline QString underButtons(const faifocode::MainWindow& window) {
    return controlsIn(window, inWindow(captions(window)));
}

} // namespace title_band_test
