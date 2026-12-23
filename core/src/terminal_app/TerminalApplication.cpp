#include "terminal_app/TerminalApplication.h"

#include <QEvent>
#include <QFileOpenEvent>
#include <QUrl>

#include <utility>

#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace faifocode {

TerminalApplication::TerminalApplication(int& argc, char** argv) : QApplication(argc, argv) {
#ifdef Q_OS_MACOS
    // Finder's files arrive after the event loop's first turns, so a zero timer is too early to
    // know about them. AppKit always delivers them before it says that the launch is finished.
    if (platformName() == QLatin1StringView("cocoa")) {
        CFNotificationCenterAddObserver(
            CFNotificationCenterGetLocalCenter(), this,
            [](CFNotificationCenterRef, void* observer, CFStringRef, const void*, CFDictionaryRef) {
                static_cast<TerminalApplication*>(observer)->launched();
            },
            CFSTR("NSApplicationDidFinishLaunchingNotification"), nullptr,
            CFNotificationSuspensionBehaviorDeliverImmediately);
        return;
    }
#endif
    launched();
}

TerminalApplication::~TerminalApplication() {
#ifdef Q_OS_MACOS
    CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetLocalCenter(), this);
#endif
}

void TerminalApplication::setLaunchedHandler(std::function<void()> handler) {
    launchedHandler_ = std::move(handler);
}

void TerminalApplication::setQuitHandlers(std::function<void()> quitting,
                                          std::function<void()> cancelled) {
    quittingHandler_ = std::move(quitting);
    quitCancelledHandler_ = std::move(cancelled);
}

void TerminalApplication::launched() {
    QMetaObject::invokeMethod(this, [this] { finishLaunch(); }, Qt::QueuedConnection);
}

void TerminalApplication::finishLaunch() {
    if (const auto handler = std::exchange(launchedHandler_, {}))
        handler();
}

void TerminalApplication::setOpenPathHandler(OpenPathHandler handler) {
    openPathHandler_ = std::move(handler);
    if (!openPathHandler_) {
        return;
    }
    const QStringList pendingPaths = std::exchange(pendingPaths_, {});
    for (const QString& path : pendingPaths) {
        openPathHandler_(path);
    }
}

bool TerminalApplication::event(QEvent* event) {
    if (event->type() == QEvent::FileOpen) {
        const auto* openEvent = static_cast<QFileOpenEvent*>(event);
        QString path = openEvent->file();
        if (path.isEmpty() && openEvent->url().isLocalFile()) {
            path = openEvent->url().toLocalFile();
        }
        if (!path.isEmpty()) {
            if (openPathHandler_) {
                openPathHandler_(path);
            } else {
                pendingPaths_.append(path);
            }
            return true;
        }
    }
    if (event->type() == QEvent::Quit) {
        if (quittingHandler_)
            quittingHandler_();
        const bool handled = QApplication::event(event); // Closes the windows.
        if (!event->isAccepted() && quitCancelledHandler_)
            quitCancelledHandler_();
        return handled;
    }
    return QApplication::event(event);
}

} // namespace faifocode
