#pragma once

#include "terminal/notice/CommandNotice.h"

#include <QObject>

namespace faifocode {

// Shows notifications through the operating system. An application makes the one for its platform
// at start; without one, as in tests, nothing leaves the process.
class DesktopNotifier : public QObject {
    Q_OBJECT

  public:
    using QObject::QObject;

    // Replaces the notification with the same id, if it still shows.
    virtual void post(const QString& id, const CommandNotice& notice) = 0;
    virtual void withdraw(const QString& id) = 0;

    // Null when the application has none. The caller of setShared keeps the ownership.
    [[nodiscard]] static DesktopNotifier* shared();
    static void setShared(DesktopNotifier* notifier);

  signals:
    // The user clicked the notification.
    void activated(const QString& id);
};

} // namespace faifocode
