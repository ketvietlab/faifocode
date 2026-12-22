#include "terminal_app/SecureKeyboardEntry.h"

#include "terminal_app/TerminalWindow.h"

#include <QApplication>
#include <QSettings>
#include <QWindow>

#include <algorithm>
#include <utility>

#ifdef Q_OS_MACOS
#include <Carbon/Carbon.h>
#endif

namespace faifocode {

namespace {

constexpr auto secureKeyboardEntryKey = "terminal/secureKeyboardEntry";

bool terminalWindowIsActive() {
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
        return false;
    }
    const QWindow* focused = QGuiApplication::focusWindow();
    if (focused == nullptr) {
        return false;
    }
    const QWidgetList windows = QApplication::topLevelWidgets();
    return std::any_of(windows.cbegin(), windows.cend(), [focused](const QWidget* window) {
        return window->windowHandle() == focused && window->isVisible() &&
               qobject_cast<const TerminalWindow*>(window) != nullptr;
    });
}

} // namespace

std::optional<SecureEventInput> SecureEventInput::forThisSystem() {
#ifdef Q_OS_MACOS
    return SecureEventInput{[] { return EnableSecureEventInput() == noErr; },
                            [] { return DisableSecureEventInput() == noErr; }};
#else
    return std::nullopt;
#endif
}

SecureKeyboardEntry::SecureKeyboardEntry(SecureEventInput system, QObject* parent)
    : QObject(parent), system_(std::move(system)),
      on_(QSettings().value(QLatin1StringView(secureKeyboardEntryKey), false).toBool()) {}

SecureKeyboardEntry::~SecureKeyboardEntry() { shutDown(); }

void SecureKeyboardEntry::setOn(const bool on) {
    if (on_ == on) {
        return;
    }
    on_ = on;
    failed_ = false;
    QSettings().setValue(QLatin1StringView(secureKeyboardEntryKey), on);
    update();
    emit changed();
}

void SecureKeyboardEntry::setTerminalActive(const bool active) {
    terminalActive_ = active;
    const bool hadFailed = failed_;
    update();
    if (failed_ != hadFailed) {
        emit changed();
    }
}

void SecureKeyboardEntry::refreshTerminalActive() { setTerminalActive(terminalWindowIsActive()); }

void SecureKeyboardEntry::shutDown() {
    shutDown_ = true;
    update();
}

void SecureKeyboardEntry::update() {
    const bool wanted = on_ && terminalActive_ && !shutDown_;
    if (wanted == held_) {
        return;
    }
    if (wanted) {
        held_ = system_.enable();
        failed_ = !held_;
    } else if (system_.disable()) {
        held_ = false;
    }
    // A refused disable leaves held_ set, so the next change tries it again.
}

void followTerminalWindows(SecureKeyboardEntry& entry) {
    QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged, &entry,
                     &SecureKeyboardEntry::refreshTerminalActive);
    QObject::connect(qGuiApp, &QGuiApplication::focusWindowChanged, &entry,
                     &SecureKeyboardEntry::refreshTerminalActive);
    QObject::connect(qGuiApp, &QCoreApplication::aboutToQuit, &entry,
                     &SecureKeyboardEntry::shutDown);
    entry.refreshTerminalActive();
}

} // namespace faifocode
