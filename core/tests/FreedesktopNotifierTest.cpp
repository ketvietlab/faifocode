// Notifications against a stand-in for the desktop's notification service, on a bus of their own.
#include "app/FreedesktopNotifier.h"

#include <QDBusConnection>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QtTest>

#include <array>
#include <csignal>
#include <cstdio>
#include <memory>

namespace {

const QString serviceName = QStringLiteral("org.freedesktop.Notifications");

class FakeService final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")

  public:
    struct Shown final {
        uint id;
        uint replaces;
        QString title;
        QString body;
        QStringList actions;
        QVariantMap hints;
    };

    explicit FakeService(QStringList capabilities, const uint firstId = 7)
        : capabilities_(std::move(capabilities)), nextId_(firstId) {
        QVERIFY(bus().registerObject(QStringLiteral("/org/freedesktop/Notifications"), this,
                                     QDBusConnection::ExportAllSlots |
                                         QDBusConnection::ExportAllSignals));
        QVERIFY(bus().registerService(serviceName));
    }
    ~FakeService() override {
        bus().unregisterService(serviceName);
        bus().unregisterObject(QStringLiteral("/org/freedesktop/Notifications"));
    }

    static QDBusConnection bus() {
        static const QDBusConnection connection = QDBusConnection::connectToBus(
            qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS"), QStringLiteral("service"));
        return connection;
    }

    QList<Shown> shown;
    QList<uint> closed;

  public slots:
    QStringList GetCapabilities() { return capabilities_; }
    uint Notify(const QString& /*application*/, const uint replaces, const QString& /*icon*/,
                const QString& title, const QString& body, const QStringList& actions,
                const QVariantMap& hints, int /*timeout*/) {
        const uint id = replaces != 0 ? replaces : nextId_++;
        shown.append({id, replaces, title, body, actions, hints});
        return id;
    }
    void CloseNotification(const uint id) { closed.append(id); }

  signals:
    void ActionInvoked(uint id, const QString& action);
    void NotificationClosed(uint id, uint reason);

  private:
    QStringList capabilities_;
    uint nextId_;
};

QStringList fullService() {
    return {QStringLiteral("body"), QStringLiteral("body-markup"), QStringLiteral("actions")};
}

faifocode::CommandNotice notice(const QString& command, const QString& title = {}) {
    faifocode::CommandNotice made;
    made.title = title.isEmpty() ? QStringLiteral("Command failed") : title;
    made.command = command;
    made.result = QStringLiteral("Exit code 2 after 12 s");
    return made;
}

const QString first = QStringLiteral("first");
const QString second = QStringLiteral("second");

} // namespace

class FreedesktopNotifierTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        if (qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS"))
            QSKIP("dbus-daemon is not installed.");
        QVERIFY(FakeService::bus().isConnected());
    }

    void anUntrustedCommandIsNotMarkup() {
        const FakeService service(fullService());
        faifocode::FreedesktopNotifier notifier;
        notifier.post(first, notice(QStringLiteral("<a href=\"x:y\">a</a> && <b>b</b>")));
        QTRY_COMPARE(service.shown.size(), 1);
        const FakeService::Shown& shown = service.shown.constFirst();
        QCOMPARE(shown.title, QStringLiteral("Command failed"));
        QCOMPARE(shown.body, QStringLiteral("&lt;a href=&quot;x:y&quot;&gt;a&lt;/a&gt; &amp;&amp; "
                                            "&lt;b&gt;b&lt;/b&gt;\nExit code 2 after 12 s"));
        QCOMPARE(shown.actions, (QStringList{QStringLiteral("default"), QStringLiteral("Show")}));
        QCOMPARE(shown.hints.value(QStringLiteral("desktop-entry")).toString(),
                 QStringLiteral("faifocode"));
    }

    void aPlainServiceGetsPlainText() {
        const FakeService service({QStringLiteral("body")});
        faifocode::FreedesktopNotifier notifier;
        notifier.post(first, notice(QStringLiteral("a && b")));
        QTRY_COMPARE(service.shown.size(), 1);
        QCOMPARE(service.shown.constFirst().body, QStringLiteral("a && b\nExit code 2 after 12 s"));
        QVERIFY(service.shown.constFirst().actions.isEmpty());
        // Without the command there is no empty line either.
        QCOMPARE(faifocode::FreedesktopNotifier::body(notice({}), true),
                 QStringLiteral("Exit code 2 after 12 s"));
    }

    void theSameIdReplacesItsNotification() {
        const FakeService service(fullService());
        faifocode::FreedesktopNotifier notifier;
        // Before the service answers, only the newest counts.
        notifier.post(first, notice(QStringLiteral("one")));
        notifier.post(first, notice(QStringLiteral("two")));
        QTRY_COMPARE(service.shown.size(), 1);
        QVERIFY(service.shown.at(0).body.startsWith(QStringLiteral("two")));
        notifier.post(second, notice(QStringLiteral("other")));
        QTRY_COMPARE(service.shown.size(), 2);
        QCOMPARE(service.shown.at(1).replaces, 0U);
        QTest::qWait(50); // The answer to the first call has to arrive.
        notifier.post(first, notice(QStringLiteral("three")));
        QTRY_COMPARE(service.shown.size(), 3);
        QCOMPARE(service.shown.at(2).replaces, service.shown.at(0).id);
    }

    void onlyAClickOnAnOwnNotificationActivates() {
        FakeService service(fullService());
        faifocode::FreedesktopNotifier notifier;
        QSignalSpy activated(&notifier, &faifocode::DesktopNotifier::activated);
        notifier.post(first, notice(QStringLiteral("one")));
        notifier.post(second, notice(QStringLiteral("two")));
        QTRY_COMPARE(service.shown.size(), 2);
        QTest::qWait(50);
        const uint own = service.shown.at(0).id;
        const bool ownIsFirst = service.shown.at(0).body.startsWith(QStringLiteral("one"));

        emit service.ActionInvoked(4000, QStringLiteral("default")); // Another application's.
        emit service.ActionInvoked(0, QStringLiteral("default"));
        emit service.ActionInvoked(own, QStringLiteral("open"));
        emit service.ActionInvoked(own, QStringLiteral("default"));
        QTRY_COMPARE(activated.size(), 1);
        QTest::qWait(50);
        QCOMPARE(activated.size(), 1);
        QCOMPARE(activated.at(0).at(0).toString(), ownIsFirst ? first : second);
    }

    void aWithdrawnNotificationIsClosed() {
        const FakeService service(fullService());
        faifocode::FreedesktopNotifier notifier;
        notifier.withdraw(first);
        notifier.post(first, notice(QStringLiteral("one")));
        QTRY_COMPARE(service.shown.size(), 1);
        // Either the answer has arrived or it closes once it does.
        notifier.withdraw(first);
        QTRY_COMPARE(service.closed, QList<uint>{service.shown.at(0).id});
        notifier.post(first, notice(QStringLiteral("two")));
        QTRY_COMPARE(service.shown.size(), 2);
        QCOMPARE(service.shown.at(1).replaces, 0U);
    }

    void aClosedNotificationIsNotReplaced() {
        FakeService service(fullService());
        faifocode::FreedesktopNotifier notifier;
        QSignalSpy activated(&notifier, &faifocode::DesktopNotifier::activated);
        notifier.post(first, notice(QStringLiteral("one")));
        QTRY_COMPARE(service.shown.size(), 1);
        QTest::qWait(50);
        const uint old = service.shown.at(0).id;
        emit service.NotificationClosed(old, 2);
        emit service.ActionInvoked(old, QStringLiteral("default"));
        QTest::qWait(50);
        QCOMPARE(activated.size(), 0);
        notifier.post(first, notice(QStringLiteral("two")));
        QTRY_COMPARE(service.shown.size(), 2);
        QCOMPARE(service.shown.at(1).replaces, 0U);
    }

    void withoutAServiceItWaitsForTheNextCommand() {
        faifocode::FreedesktopNotifier notifier;
        QSignalSpy activated(&notifier, &faifocode::DesktopNotifier::activated);
        notifier.post(first, notice(QStringLiteral("lost")));
        QTest::qWait(200);
        auto service = std::make_unique<FakeService>(fullService());
        QTest::qWait(50);
        QCOMPARE(service->shown.size(), 0);
        notifier.post(first, notice(QStringLiteral("shown")));
        QTRY_COMPARE(service->shown.size(), 1);
        QTest::qWait(50);
        const uint old = service->shown.at(0).id;

        // The next service gives the same id to someone else. The old one leaves first: both use
        // one name and path.
        service.reset();
        service = std::make_unique<FakeService>(QStringList{QStringLiteral("body")}, old + 1);
        QTest::qWait(50);
        emit service->ActionInvoked(old, QStringLiteral("default"));
        QTest::qWait(50);
        QCOMPARE(activated.size(), 0);
        notifier.post(first, notice(QStringLiteral("a & b")));
        QTRY_COMPARE(service->shown.size(), 1);
        QCOMPARE(service->shown.at(0).replaces, 0U);
        QVERIFY(service->shown.at(0).body.startsWith(QStringLiteral("a & b")));
    }
};

int main(int argc, char* argv[]) {
    // Before Qt looks for a session bus: never the user's own.
    qunsetenv("DBUS_SESSION_BUS_ADDRESS");
    pid_t daemon = 0;
    if (FILE* output = popen("dbus-daemon --session --fork --print-address=1 --print-pid=1", "r")) {
        std::array<char, 512> line{};
        if (std::fgets(line.data(), line.size(), output) != nullptr)
            qputenv("DBUS_SESSION_BUS_ADDRESS", QByteArray(line.data()).trimmed());
        if (std::fgets(line.data(), line.size(), output) != nullptr)
            daemon = QByteArray(line.data()).trimmed().toInt();
        pclose(output);
    }
    int result = 1;
    {
        QGuiApplication application(argc, argv);
        QGuiApplication::setDesktopFileName(QStringLiteral("faifocode"));
        FreedesktopNotifierTest test;
        result = QTest::qExec(&test, argc, argv);
    }
    if (daemon > 0)
        kill(daemon, SIGTERM);
    return result;
}

#include "FreedesktopNotifierTest.moc"
