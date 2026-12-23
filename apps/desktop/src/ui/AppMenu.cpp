#include "ui/AppMenu.h"

#include "ui/TitleBand.h"

#include "FaifoAppearance.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QShortcut>

namespace faifocode {

AppMenu::AppMenu(QMainWindow* window) : QObject(window), window_(window) {
    QMenuBar* bar = window_->menuBar();
    bar->setNativeMenuBar(false);
    // Shown but flat: a hidden menu bar takes its shortcuts and mnemonics with it. The app
    // stylesheet's minimum height has to give way for that.
    bar->setStyleSheet(
        QStringLiteral("QMenuBar { min-height: 0; max-height: 0; padding: 0; border: 0; }"));
    auto* f10 = new QShortcut(QKeySequence(Qt::Key_F10), window_);
    connect(f10, &QShortcut::activated, this, qOverload<>(&AppMenu::open));
    qApp->installEventFilter(this);
}

QMenu* AppMenu::menu() const { return menu_; }

void AppMenu::open() {
    const qreal zoom = faifo::Appearance::instance().zoom();
    const qreal room = window_->isFullScreen() ? 0 : TitleBand::windowButtonsRight();
    open(QPoint(qRound(TitleBand::toggleLeft(zoom, room)), TitleBand::bandHeight(zoom)));
}

void AppMenu::open(const QPoint& position) {
    if (menu_ != nullptr)
        return;
    auto* menu = new QMenu(window_);
    menu->setObjectName(QStringLiteral("appMenu"));
    menu->setAccessibleName(tr("Menu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    // The bar's own actions, each with its menu: nothing is copied.
    menu->addActions(window_->menuBar()->actions());
    menu_ = menu;
    menu->popup(window_->mapToGlobal(position));
    // Highlights the first menu for the arrow keys; setActiveAction would open it as well.
    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(menu, &down);
}

bool AppMenu::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::ShortcutOverride: {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool alt = key->key() == Qt::Key_Alt &&
                         !key->modifiers().testAnyFlags(Qt::ControlModifier | Qt::ShiftModifier |
                                                        Qt::MetaModifier);
        if (!alt) {
            altAlone_ = false;
            break;
        }
        if (!window_->isActiveWindow() || event->type() != QEvent::KeyPress)
            break;
        altAlone_ = !key->isAutoRepeat() || altAlone_;
        // The menu bar would take a bare Alt into its own, invisible, keyboard mode.
        return true;
    }
    case QEvent::KeyRelease: {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_Alt || key->isAutoRepeat() || !altAlone_)
            break;
        altAlone_ = false;
        if (menu_ != nullptr)
            menu_->close();
        else
            open();
        return true;
    }
    case QEvent::Show: {
        // A mnemonic opens its menu under the menu bar, which is flat at the window's top:
        // move it below the band.
        auto* menu = qobject_cast<QMenu*>(watched);
        if (menu == nullptr || menu_ != nullptr ||
            !window_->menuBar()->actions().contains(menu->menuAction()))
            break;
        const qreal zoom = faifo::Appearance::instance().zoom();
        const int below = window_->mapToGlobal(QPoint(0, TitleBand::bandHeight(zoom))).y();
        if (menu->y() < below)
            menu->move(menu->x(), below);
        break;
    }
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
    case QEvent::WindowDeactivate:
    case QEvent::ApplicationDeactivate:
        altAlone_ = false;
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace faifocode
