#include "app/LinuxFileDialogs.h"
#include "app/LinuxLauncherBadge.h"
#include "app/WaitingBadge.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QGuiApplication>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTest>
#include <QThread>

using namespace faifocode;

// Stands in for the taskbar.
class Taskbar final : public QObject {
    Q_OBJECT
  public:
    QList<QDBusMessage> updates;
  public slots:
    void update(const QDBusMessage& message) { updates.append(message); }
};

// Stands in for xdg-desktop-portal.
class Portal final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileChooser")
    Q_PROPERTY(uint version READ version CONSTANT)
  public:
    [[nodiscard]] uint version() const { return 4; }
};

class LinuxDesktopServicesTest final : public QObject {
    Q_OBJECT

  private slots:
    // A bus of its own: nothing here reaches the desktop the tests run on.
    void initTestCase() {
        const auto daemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
        if (daemon.isEmpty())
            QSKIP("dbus-daemon is not installed");
        bus_.start(daemon, {QStringLiteral("--session"), QStringLiteral("--nofork"),
                            QStringLiteral("--print-address")});
        QVERIFY(bus_.waitForReadyRead(5'000));
        const auto address = bus_.readLine().trimmed();
        QVERIFY(qputenv("DBUS_SESSION_BUS_ADDRESS", address));
        QGuiApplication::setDesktopFileName(QStringLiteral("faifocode-pro"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode Pro"));
    }

    void cleanupTestCase() {
        bus_.kill();
        bus_.waitForFinished();
    }

    void theBadgeAppearsAndDisappearsOnTheTaskbar() {
        auto listener =
            QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("taskbar"));
        QVERIFY(listener.isConnected());
        Taskbar taskbar;
        QVERIFY(listener.connect({}, {}, QStringLiteral("com.canonical.Unity.LauncherEntry"),
                                 QStringLiteral("Update"), &taskbar, SLOT(update(QDBusMessage))));
        QObject window;
        auto& badge = WaitingBadge::instance();
        badge.report(&window, QStringLiteral("/synthetic"), 2);
        QTRY_COMPARE(taskbar.updates.size(), 1);
        badge.report(&window, QStringLiteral("/synthetic"), 0);
        QTRY_COMPARE(taskbar.updates.size(), 2);

        static const QRegularExpression validPath(QStringLiteral("^(/[A-Za-z0-9_]+)+$"));
        for (const auto& update : std::as_const(taskbar.updates)) {
            QVERIFY(validPath.match(update.path()).hasMatch());
            QCOMPARE(update.arguments().at(0).toString(),
                     QStringLiteral("application://faifocode-pro.desktop"));
        }
        const auto properties = [&taskbar](const int index) {
            return qdbus_cast<QVariantMap>(taskbar.updates.at(index).arguments().at(1));
        };
        QCOMPARE(properties(0).value(QStringLiteral("count")).toLongLong(), 2);
        QCOMPARE(properties(0).value(QStringLiteral("count-visible")).toBool(), true);
        QCOMPARE(properties(1).value(QStringLiteral("count-visible")).toBool(), false);
    }

    void gtkDesktopsKeepTheirOwnDialogs() {
        QVERIFY(LinuxFileDialogs::hasGtkDialogs(QStringLiteral("ubuntu:GNOME")));
        QVERIFY(LinuxFileDialogs::hasGtkDialogs(QStringLiteral("XFCE")));
        QVERIFY(!LinuxFileDialogs::hasGtkDialogs(QStringLiteral("KDE")));
        QVERIFY(!LinuxFileDialogs::hasGtkDialogs({}));
    }

    void thePortalIsChosenOnlyWhenItIsThere() {
        const auto platform = qgetenv("QT_QPA_PLATFORM");
        qunsetenv("QT_QPA_PLATFORM");
        qputenv("XDG_CURRENT_DESKTOP", "KDE");
        qunsetenv("QT_QPA_PLATFORMTHEME");
        const auto theme = [] { return qgetenv("QT_QPA_PLATFORMTHEME"); };

        QCOMPARE(LinuxFileDialogs::fileChooserPortalVersion(), 0u);
        {
            const LinuxFileDialogs dialogs;
            QVERIFY(theme().isEmpty());
        }

        auto service =
            QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("portal"));
        QThread thread; // The probe blocks this one.
        Portal portal;
        portal.moveToThread(&thread);
        thread.start();
        QVERIFY(service.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"), &portal,
                                       QDBusConnection::ExportAllProperties));
        QVERIFY(service.registerService(QStringLiteral("org.freedesktop.portal.Desktop")));
        QCOMPARE(LinuxFileDialogs::fileChooserPortalVersion(), 4u);
        {
            const LinuxFileDialogs dialogs;
            QCOMPARE(theme(), QByteArray("xdgdesktopportal"));
        }
        // Children the app starts do not inherit it.
        QVERIFY(!qEnvironmentVariableIsSet("QT_QPA_PLATFORMTHEME"));

        // The user's own choice stays, before and after.
        qputenv("QT_QPA_PLATFORMTHEME", "gtk3");
        {
            const LinuxFileDialogs dialogs;
            QCOMPARE(theme(), QByteArray("gtk3"));
        }
        QCOMPARE(theme(), QByteArray("gtk3"));
        qunsetenv("QT_QPA_PLATFORMTHEME");
        qputenv("QT_QPA_PLATFORM", platform);
        service.unregisterObject(QStringLiteral("/org/freedesktop/portal/desktop"));
        thread.quit();
        thread.wait();
    }

  private:
    QProcess bus_;
};

QTEST_MAIN(LinuxDesktopServicesTest)
#include "LinuxDesktopServicesTest.moc"
