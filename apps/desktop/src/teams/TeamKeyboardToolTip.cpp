#include "teams/TeamKeyboardToolTip.h"

#include <QEvent>
#include <QFocusEvent>
#include <QTimer>
#include <QToolTip>
#include <QWidget>

#include <utility>

namespace faifocode {
namespace {

class KeyboardToolTip final : public QObject {
  public:
    KeyboardToolTip(QWidget* control, std::function<bool()> wanted)
        : QObject(control), wanted_(std::move(wanted)) {
        control->installEventFilter(this);
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* control = static_cast<QWidget*>(watched);
        if (event->type() == QEvent::FocusIn) {
            const Qt::FocusReason reason = static_cast<QFocusEvent*>(event)->reason();
            // Qt closes a tooltip on any focus event, so it opens once this one is over.
            if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason)
                QTimer::singleShot(0, this, [this, control] {
                    if (control->hasFocus() && (!wanted_ || wanted_()))
                        openToolTip(control);
                });
        } else if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
            QToolTip::hideText();
        }
        return false;
    }

  private:
    std::function<bool()> wanted_;
};

} // namespace

void openToolTipForKeyboard(QWidget* control, std::function<bool()> wanted) {
    new KeyboardToolTip(control, std::move(wanted));
}

void openToolTip(QWidget* control) {
    QToolTip::showText(control->mapToGlobal(QPoint(0, control->height())), control->toolTip(),
                       control);
}

} // namespace faifocode
