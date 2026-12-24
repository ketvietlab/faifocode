#include "app/LinuxLauncherBadge.h"

#include <QDBusConnection>
#include <QGuiApplication>
#include <QVariantMap>

namespace faifocode {

QDBusMessage launcherBadgeUpdate(const int count) {
    // The launcher finds the entry by its desktop file; the path only has to be valid.
    auto update = QDBusMessage::createSignal(
        QStringLiteral("/com/ketsuite/faifocode/LauncherEntry"),
        QStringLiteral("com.canonical.Unity.LauncherEntry"), QStringLiteral("Update"));
    update << QStringLiteral("application://%1.desktop").arg(QGuiApplication::desktopFileName())
           << QVariantMap{{QStringLiteral("count"), qint64{count}},
                          {QStringLiteral("count-visible"), count > 0}};
    return update;
}

void setLinuxLauncherBadge(const int count) {
    // Without a session bus there is no launcher to tell.
    auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected())
        bus.send(launcherBadgeUpdate(count));
}

} // namespace faifocode
