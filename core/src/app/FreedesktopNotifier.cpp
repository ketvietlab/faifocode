#include "app/FreedesktopNotifier.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QGuiApplication>
#include <QHash>
#include <QVariantMap>

#include <optional>
#include <utility>

namespace faifocode {
namespace {

const QString service = QStringLiteral("org.freedesktop.Notifications");
const QString path = QStringLiteral("/org/freedesktop/Notifications");
const QString defaultAction = QStringLiteral("default");

QDBusMessage call(const QString& method, const QVariantList& arguments = {}) {
    QDBusMessage message = QDBusMessage::createMethodCall(service, path, service, method);
    message.setArguments(arguments);
    return message;
}

} // namespace

struct FreedesktopNotifier::Private final {
    struct Notification final {
        uint serverId{0};                  // 0 while the service does not show it.
        bool waiting{false};               // For the service's answer.
        std::optional<CommandNotice> next; // To send once that has arrived.
        bool withdrawn{false};
    };

    QDBusConnection bus{QString()}; // The session's, from the first notification on.
    bool connected{false};
    bool askedCapabilities{false};
    std::optional<QStringList> capabilities;
    QHash<QString, Notification> notifications;
    // Lets a Wayland window come to the front, sent just before the action of the same id.
    uint tokenId{0};
    QString token;
};

FreedesktopNotifier::FreedesktopNotifier(QObject* parent)
    : DesktopNotifier(parent), d(std::make_unique<Private>()) {}

FreedesktopNotifier::~FreedesktopNotifier() = default;

QString FreedesktopNotifier::body(const CommandNotice& notice, const bool markup) {
    const QString text = notice.command.isEmpty()
                             ? notice.result
                             : notice.command + QLatin1Char('\n') + notice.result;
    return markup ? text.toHtmlEscaped() : text;
}

void FreedesktopNotifier::post(const QString& id, const CommandNotice& notice) {
    connectToService();
    if (!d->bus.isConnected())
        return;
    Private::Notification& notification = d->notifications[id];
    notification.next = notice;
    notification.withdrawn = false;
    if (d->capabilities)
        send(id);
    else
        askCapabilities();
}

void FreedesktopNotifier::withdraw(const QString& id) {
    const auto notification = d->notifications.find(id);
    if (notification == d->notifications.end())
        return;
    if (notification->waiting) {
        // Its id is not known yet.
        notification->next.reset();
        notification->withdrawn = true;
        return;
    }
    if (notification->serverId != 0)
        d->bus.send(call(QStringLiteral("CloseNotification"), {notification->serverId}));
    d->notifications.erase(notification);
}

// At the first notification, so an application that never posts one does not listen.
void FreedesktopNotifier::connectToService() {
    if (std::exchange(d->connected, true))
        return;
    d->bus = QDBusConnection::sessionBus();
    if (!d->bus.isConnected())
        return;
    d->bus.connect(service, path, service, QStringLiteral("ActionInvoked"), this,
                   SLOT(actionInvoked(uint, QString)));
    d->bus.connect(service, path, service, QStringLiteral("ActivationToken"), this,
                   SLOT(activationToken(uint, QString)));
    d->bus.connect(service, path, service, QStringLiteral("NotificationClosed"), this,
                   SLOT(notificationClosed(uint, uint)));
    // A new service counts its ids from the start, so an old one could name the notification of
    // another application.
    auto* watcher =
        new QDBusServiceWatcher(service, d->bus, QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        d->capabilities.reset();
        for (Private::Notification& notification : d->notifications)
            notification.serverId = 0;
    });
}

void FreedesktopNotifier::askCapabilities() {
    if (std::exchange(d->askedCapabilities, true))
        return;
    auto* watcher = new QDBusPendingCallWatcher(
        d->bus.asyncCall(call(QStringLiteral("GetCapabilities"))), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        d->askedCapabilities = false;
        const QDBusPendingReply<QStringList> reply = *watcher;
        if (reply.isError()) {
            // No service: the badges remain, and the next command may find one.
            d->notifications.clear();
            return;
        }
        d->capabilities = reply.value();
        const QStringList ids = d->notifications.keys();
        for (const QString& id : ids)
            send(id);
    });
}

void FreedesktopNotifier::send(const QString& id) {
    Private::Notification& notification = d->notifications[id];
    if (notification.waiting || !notification.next || !d->capabilities)
        return;
    const CommandNotice notice = *std::exchange(notification.next, std::nullopt);
    const bool markup = d->capabilities->contains(QStringLiteral("body-markup"));
    // A service without actions may open a dialog for them instead.
    QStringList actions;
    if (d->capabilities->contains(QStringLiteral("actions")))
        actions = {defaultAction, tr("Show")};
    const QString application = QGuiApplication::desktopFileName();
    const QVariantMap hints{{QStringLiteral("desktop-entry"), application}};
    const int serviceDecidesHowLong = -1;

    notification.waiting = true;
    auto* watcher = new QDBusPendingCallWatcher(
        d->bus.asyncCall(
            call(QStringLiteral("Notify"),
                 {QGuiApplication::applicationDisplayName(), notification.serverId, application,
                  notice.title, body(notice, markup), actions, hints, serviceDecidesHowLong})),
        this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, id] {
        watcher->deleteLater();
        const QDBusPendingReply<uint> reply = *watcher;
        sent(id, reply.isError() ? 0 : reply.value());
    });
}

void FreedesktopNotifier::sent(const QString& id, const uint serverId) {
    const auto notification = d->notifications.find(id);
    if (notification == d->notifications.end())
        return;
    notification->waiting = false;
    notification->serverId = serverId;
    if (notification->withdrawn)
        withdraw(id);
    else if (notification->next)
        send(id);
    else if (serverId == 0)
        d->notifications.erase(notification);
}

QString FreedesktopNotifier::idOf(const uint serverId) const {
    if (serverId != 0)
        for (auto it = d->notifications.cbegin(); it != d->notifications.cend(); ++it)
            if (it->serverId == serverId)
                return it.key();
    return {};
}

void FreedesktopNotifier::activationToken(const uint serverId, const QString& token) {
    if (idOf(serverId).isEmpty())
        return;
    d->tokenId = serverId;
    d->token = token;
}

void FreedesktopNotifier::actionInvoked(const uint serverId, const QString& action) {
    const QString id = idOf(serverId);
    if (id.isEmpty() || action != defaultAction)
        return;
    // Qt reads the token from the environment while it activates a window. It is removed again
    // before a shell could inherit it.
    const QString token = std::exchange(d->token, {});
    const bool usable = std::exchange(d->tokenId, 0) == serverId && !token.isEmpty() &&
                        QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
    if (usable)
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
    emit activated(id);
    if (usable)
        qunsetenv("XDG_ACTIVATION_TOKEN");
}

void FreedesktopNotifier::notificationClosed(const uint serverId, uint /*reason*/) {
    const auto notification = d->notifications.find(idOf(serverId));
    if (notification == d->notifications.end())
        return;
    if (notification->waiting || notification->next)
        notification->serverId = 0;
    else
        d->notifications.erase(notification);
}

} // namespace faifocode
