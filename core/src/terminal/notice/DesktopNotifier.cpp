#include "terminal/notice/DesktopNotifier.h"

#include <QPointer>

namespace faifocode {
namespace {

QPointer<DesktopNotifier>& current() {
    static QPointer<DesktopNotifier> notifier;
    return notifier;
}

} // namespace

DesktopNotifier* DesktopNotifier::shared() { return current(); }

void DesktopNotifier::setShared(DesktopNotifier* notifier) { current() = notifier; }

} // namespace faifocode
