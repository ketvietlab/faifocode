#pragma once

#include <QObject>

class QWidget;

namespace faifocode {

// Wayland gives the keyboard to the top-level surface only, and Qt does not pass it on to a
// QWindow embedded with QWidget::createWindowContainer(): a chat view would take clicks but no
// typing. As on X11, this makes the embedded window Qt's focus window while its container has the
// focus, so its items and the input method are active, and sends the container's keys to it.
// Other platforms do this themselves; do not install it there.
class EmbeddedWindowInput final : public QObject {
  public:
    // Watches every window of the application for as long as it lives.
    explicit EmbeddedWindowInput(QObject* parent);

    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    static void widgetFocused(const QWidget* widget);
};

} // namespace faifocode
