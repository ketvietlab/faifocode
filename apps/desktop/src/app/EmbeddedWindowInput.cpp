#include "app/EmbeddedWindowInput.h"

#include <QApplication>
#include <QWidget>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

namespace faifocode {
namespace {

bool isContainer(const QObject* object) {
    return object->isWidgetType() && object->inherits("QWindowContainer");
}

bool shows(const QWidget* container, const QWindow* window) {
    return container->isVisible() && window->isVisible() &&
           window->geometry() ==
               QRect(container->mapTo(container->window(), QPoint()), container->size());
}

// Qt offers no way from a container to its window or back; they share a place in the top level.
QWindow* embeddedWindow(const QWidget* container) {
    const auto* top = container->window()->windowHandle();
    if (top == nullptr)
        return nullptr;
    for (auto* window : top->findChildren<QWindow*>(Qt::FindDirectChildrenOnly)) {
        if (shows(container, window))
            return window;
    }
    return nullptr;
}

QWidget* containerOf(const QWindow* window) {
    for (auto* top : QApplication::topLevelWidgets()) {
        if (top->windowHandle() == nullptr || top->windowHandle() != window->parent())
            continue;
        for (auto* widget : top->findChildren<QWidget*>()) {
            if (isContainer(widget) && widget->window() == top && shows(widget, window))
                return widget;
        }
    }
    return nullptr;
}

} // namespace

EmbeddedWindowInput::EmbeddedWindowInput(QObject* parent) : QObject(parent) {
    QCoreApplication::instance()->installEventFilter(this);
    connect(qApp, &QApplication::focusChanged, this,
            [](QWidget*, const QWidget* now) { widgetFocused(now); });
}

bool EmbeddedWindowInput::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::MouseButtonPress:
        // The press lands on the embedded window, so the container would not take the focus.
        if (watched->isWindowType()) {
            const auto* window = static_cast<QWindow*>(watched);
            if (window->parent() == nullptr)
                break;
            if (auto* container = containerOf(window);
                container != nullptr && !container->hasFocus() &&
                (container->focusPolicy() & Qt::ClickFocus) != 0)
                container->setFocus(Qt::MouseFocusReason);
        }
        break;
    case QEvent::FocusIn:
        // Also when the whole window becomes active again, which changes no widget's focus.
        if (isContainer(watched))
            widgetFocused(static_cast<QWidget*>(watched));
        break;
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::ShortcutOverride:
        if (isContainer(watched)) {
            if (auto* window = embeddedWindow(static_cast<QWidget*>(watched))) {
                QCoreApplication::sendEvent(window, event);
                return event->isAccepted();
            }
        }
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void EmbeddedWindowInput::widgetFocused(const QWidget* widget) {
    const auto* current = QGuiApplication::focusWindow();
    if (widget == nullptr || current == nullptr)
        return;
    auto* top = widget->window()->windowHandle();
    // The focus moves only inside the window the compositor gave the keyboard to.
    if (top == nullptr || (current != top && current->parent() != top))
        return;
    auto* target = isContainer(widget) ? embeddedWindow(widget) : top;
    if (target != nullptr && target != current)
        QWindowSystemInterface::handleFocusWindowChanged(target);
}

} // namespace faifocode
