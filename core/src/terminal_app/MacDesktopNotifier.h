#pragma once

#include "terminal/notice/DesktopNotifier.h"

#include <QSet>

namespace faifocode {

// Notification Center, through the UserNotifications framework. macOS asks the user for
// permission when the first notification is posted, not before.
class MacDesktopNotifier final : public DesktopNotifier {
    Q_OBJECT

  public:
    // Null outside an application bundle, where the framework cannot be used.
    [[nodiscard]] static MacDesktopNotifier* create(QObject* parent);
    ~MacDesktopNotifier() override;

    void post(const QString& id, const CommandNotice& notice) override;
    void withdraw(const QString& id) override;

  private:
    explicit MacDesktopNotifier(QObject* parent);

    QSet<QString> posted_;
    void* delegate_{nullptr};
};

} // namespace faifocode
