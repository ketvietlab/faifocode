#pragma once

#include "terminal/notice/DesktopNotifier.h"

#include <memory>

namespace faifocode {

// Notifications through org.freedesktop.Notifications, the desktop notification service of Linux.
// Every call is asynchronous. Without the service a notification is dropped in silence.
class FreedesktopNotifier final : public DesktopNotifier {
    Q_OBJECT

  public:
    explicit FreedesktopNotifier(QObject* parent = nullptr);
    ~FreedesktopNotifier() override;

    void post(const QString& id, const CommandNotice& notice) override;
    void withdraw(const QString& id) override;

    // The text below the title. A service may read it as markup, and the command is not trusted.
    [[nodiscard]] static QString body(const CommandNotice& notice, bool markup);

  private slots:
    // Signals of the service, which reports the notifications of every application.
    void actionInvoked(uint serverId, const QString& action);
    void activationToken(uint serverId, const QString& token);
    void notificationClosed(uint serverId, uint reason);

  private:
    struct Private;
    void connectToService();
    void askCapabilities();
    void send(const QString& id);
    void sent(const QString& id, uint serverId);
    [[nodiscard]] QString idOf(uint serverId) const;

    std::unique_ptr<Private> d;
};

} // namespace faifocode
