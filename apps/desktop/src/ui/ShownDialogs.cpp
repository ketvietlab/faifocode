#include "ui/ShownDialogs.h"

#include "FaifoDialog.h"

#include <QApplication>

#include <algorithm>

namespace faifocode {

ShownDialogs::ShownDialogs(QWidget* window, QObject* parent) : QObject(parent), window_(window) {
    qApp->installEventFilter(this);
}

bool ShownDialogs::eventFilter(QObject* watched, QEvent* event) {
    const auto type = event->type();
    if (type != QEvent::Show && type != QEvent::Hide)
        return false;
    if (auto* dialog = qobject_cast<faifo::Dialog*>(watched);
        dialog && dialog->window() == window_) {
        if (!dialogs_.contains(dialog)) {
            dialogs_.append(dialog);
            // A widget reports its end while it still looks alive, so it is dropped here.
            connect(dialog, &QObject::destroyed, this, [this](QObject* gone) {
                dialogs_.removeIf([gone](const QWidget* listed) { return listed == gone; });
                report();
            });
        }
        report();
    }
    return false;
}

void ShownDialogs::report() {
    emit changed(std::ranges::any_of(dialogs_, [this](const QWidget* dialog) {
        return dialog->isVisible() && dialog->window() == window_;
    }));
}

} // namespace faifocode
