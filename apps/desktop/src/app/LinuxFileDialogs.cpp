#include "app/LinuxFileDialogs.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QStringList>

#include <algorithm>

namespace faifocode {
namespace {

constexpr auto platformTheme = "QT_QPA_PLATFORMTHEME";
// The first version that can choose folders.
constexpr uint folderChooserVersion = 3;
constexpr int portalTimeoutMs = 1'500;

} // namespace

bool LinuxFileDialogs::hasGtkDialogs(const QString& currentDesktop) {
    static const QStringList gtkDesktops{QStringLiteral("GNOME"), QStringLiteral("X-CINNAMON"),
                                         QStringLiteral("UNITY"), QStringLiteral("MATE"),
                                         QStringLiteral("XFCE"),  QStringLiteral("PANTHEON")};
    const auto names = currentDesktop.toUpper().split(QLatin1Char(':'));
    return std::any_of(names.cbegin(), names.cend(),
                       [](const QString& name) { return gtkDesktops.contains(name); });
}

uint LinuxFileDialogs::fileChooserPortalVersion() {
    // A connection of its own: Qt's shared one must not be made before the application object.
    const auto name = QStringLiteral("faifocode-portal-probe");
    uint version = 0;
    {
        const auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
        if (bus.isConnected()) {
            auto query = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.portal.Desktop"),
                QStringLiteral("/org/freedesktop/portal/desktop"),
                QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
            query << QStringLiteral("org.freedesktop.portal.FileChooser")
                  << QStringLiteral("version");
            const auto reply = bus.call(query, QDBus::Block, portalTimeoutMs);
            if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty())
                version = reply.arguments().constFirst().value<QDBusVariant>().variant().toUInt();
        }
    }
    QDBusConnection::disconnectFromBus(name);
    return version;
}

LinuxFileDialogs::LinuxFileDialogs() {
    // The user's own choice wins, as does a run without a desktop.
    if (qEnvironmentVariableIsSet(platformTheme) ||
        qEnvironmentVariable("QT_QPA_PLATFORM") == QStringLiteral("offscreen") ||
        hasGtkDialogs(qEnvironmentVariable("XDG_CURRENT_DESKTOP")) ||
        fileChooserPortalVersion() < folderChooserVersion)
        return;
    qputenv(platformTheme, "xdgdesktopportal");
    chosen_ = true;
}

LinuxFileDialogs::~LinuxFileDialogs() {
    if (chosen_)
        qunsetenv(platformTheme);
}

} // namespace faifocode
