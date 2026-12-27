#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "schedule/WakeWatch.h"
#include "storage/LocalJournal.h"

#include <QAbstractEventDispatcher>
#include <QDateTime>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <memory>
#include <thread>

#if defined(Q_OS_WIN)
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <IOKit/IOMessage.h>
#include <IOKit/OSMessageNotification.h>
#include <mach/mach.h>

#include <cstring>
#endif

using namespace faifocode::daemon;
using faifocode::daemon::schedule::WakeWatch;

namespace {
ScheduleRecord dailySchedule(const QString& id, const QString& missedPolicy,
                             const QString& nextRunAt) {
    ScheduleRecord schedule;
    schedule.id = id;
    schedule.name = id;
    schedule.enabled = true;
    schedule.prompt = QStringLiteral("Say hello");
    schedule.target.kind = QStringLiteral("conversation");
    schedule.target.sessionId = QStringLiteral("session-a");
    schedule.ruleJson = QStringLiteral(R"({"kind":"daily","time_zone":"UTC","time":"08:00"})");
    schedule.busyPolicy = QStringLiteral("queue");
    schedule.missedPolicy = missedPolicy;
    schedule.createdBy = QStringLiteral("user");
    schedule.createdAt = QStringLiteral("2026-11-13T00:00:00.000Z");
    schedule.updatedAt = schedule.createdAt;
    schedule.nextRunAt = nextRunAt;
    return schedule;
}

qsizetype runCount(const LocalJournal& journal, const QString& scheduleId) {
    const auto page = journal.scheduleRuns(scheduleId, 50);
    return page ? page->runs.size() : -1;
}
} // namespace

class ScheduleWakeTest final : public QObject {
    Q_OBJECT
  private slots:
    void aWakeCatchesUpEachMissedScheduleOnce() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LocalJournal journal(dir.filePath(QStringLiteral("journal.sqlite3")));
        QVERIFY(journal.errorString().isEmpty());
        StoredSession session;
        session.id = QStringLiteral("session-a");
        session.state = QStringLiteral("ready");
        session.adapter = QStringLiteral("codex");
        session.worktreePath = dir.path();
        QVERIFY(journal.upsertSession(session));
        CodexAdapter adapter(dir.filePath(QStringLiteral("never-start-provider")));
        SessionHost host(&journal, &adapter);

        // Written behind the running host, as a due time that passed while the machine
        // slept: no alarm is armed for it and nothing has looked since.
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QString due = now.addSecs(-3600).toString(Qt::ISODateWithMs);
        QVERIFY(journal.createSchedule(
            dailySchedule(QStringLiteral("catch-up"), QStringLiteral("run_once"), due)));
        QVERIFY(journal.createSchedule(
            dailySchedule(QStringLiteral("skip"), QStringLiteral("skip"), due)));
        QCoreApplication::processEvents();
        QCOMPARE(runCount(journal, QStringLiteral("catch-up")), 0);
        QCOMPARE(runCount(journal, QStringLiteral("skip")), 0);

        // Windows can report one resume twice.
        WakeWatch::simulateWake();
        WakeWatch::simulateWake();
        QTRY_COMPARE(runCount(journal, QStringLiteral("catch-up")), 1);
        QTRY_COMPARE(runCount(journal, QStringLiteral("skip")), 1);
        WakeWatch::simulateWake();
        QCoreApplication::processEvents();
        QCOMPARE(runCount(journal, QStringLiteral("catch-up")), 1);
        QCOMPARE(runCount(journal, QStringLiteral("skip")), 1);
        QCOMPARE(journal.scheduleRuns(QStringLiteral("skip"), 1)->runs.first().status,
                 QStringLiteral("missed"));
        for (const QString& id : {QStringLiteral("catch-up"), QStringLiteral("skip")}) {
            const QDateTime next =
                QDateTime::fromString(journal.schedule(id)->nextRunAt, Qt::ISODateWithMs);
            QVERIFY(next > now);
        }
    }

    void aWakeQueuedBeforeTheHostStopsIsHarmless() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LocalJournal journal(dir.filePath(QStringLiteral("journal.sqlite3")));
        QVERIFY(journal.errorString().isEmpty());
        CodexAdapter adapter(dir.filePath(QStringLiteral("never-start-provider")));
        auto host = std::make_unique<SessionHost>(&journal, &adapter);
        WakeWatch::simulateWake();
        host.reset();
        WakeWatch::simulateWake();
        QCoreApplication::processEvents();
    }

    void aClosedWatchRunsNothing() {
        QObject receiver;
        int woken = 0;
        auto watch = std::make_unique<WakeWatch>(&receiver, [&woken] { ++woken; });
        WakeWatch::simulateWake();
        QTRY_COMPARE(woken, 1);

        // One is queued and not yet run when the watch closes.
        WakeWatch::simulateWake();
        watch.reset();
        WakeWatch::simulateWake();
        QCoreApplication::processEvents();
        QCOMPARE(woken, 1);
    }

    void aWakeFromAnotherThreadRunsOnTheReceiversThread() {
        QObject receiver;
        QThread* ranOn = nullptr;
        const WakeWatch watch(&receiver, [&ranOn] { ranOn = QThread::currentThread(); });
        std::thread system([] { WakeWatch::simulateWake(); });
        system.join();
        QVERIFY(ranOn == nullptr);
        QTRY_VERIFY(ranOn == receiver.thread());
    }

    void theSystemRegistrationIsAccepted() {
        QObject receiver;
        const WakeWatch watch(&receiver, [] {});
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        QVERIFY(watch.subscribed());
#else
        QVERIFY(!watch.subscribed());
#endif
    }

#ifdef Q_OS_MACOS
    // Before, notifications waited on the main run loop, which the engine's event loop never
    // runs. Only the kernel announces a wake, so the message it sends is put on the watch's port.
    void aNotificationOfMacOSArrivesWithoutTheMainRunLoop() {
        QVERIFY(!QAbstractEventDispatcher::instance()->inherits("QEventDispatcherCoreFoundation"));
        QObject receiver;
        int woken = 0;
        const WakeWatch watch(&receiver, [&woken] { ++woken; });
        QVERIFY(watch.subscribed());
        const auto deliver = [&watch](natural_t type) {
            OSNotificationHeader64 notification{};
            notification.size = sizeof(IOServiceInterestContent64);
            notification.type = kIOServiceMessageNotificationType;
            notification.reference[kIOInterestCalloutFuncIndex] =
                reinterpret_cast<io_user_reference_t>(&WakeWatch::powerEvent);
            notification.reference[kIOInterestCalloutRefconIndex] =
                reinterpret_cast<io_user_reference_t>(watch.context());
            IOServiceInterestContent64 content{};
            content.messageType = type;
            struct {
                mach_msg_header_t header;
                alignas(8) char body[sizeof notification + sizeof content];
            } message{};
            std::memcpy(message.body, &notification, sizeof notification);
            std::memcpy(message.body + sizeof notification, &content, sizeof content);
            message.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0);
            message.header.msgh_size = sizeof message;
            message.header.msgh_remote_port = watch.notificationPort();
            message.header.msgh_id = kOSNotificationMessageID;
            return mach_msg(&message.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof message, 0,
                            MACH_PORT_NULL, 1'000, MACH_PORT_NULL);
        };
        // Sent on the way up, before the machine is awake. The queue keeps the order.
        QCOMPARE(deliver(kIOMessageSystemWillPowerOn), KERN_SUCCESS);
        QCOMPARE(deliver(kIOMessageSystemHasPoweredOn), KERN_SUCCESS);
        QTRY_COMPARE(woken, 1);
        QCOMPARE(deliver(kIOMessageSystemHasPoweredOn), KERN_SUCCESS);
        QTRY_COMPARE(woken, 2);
    }
#endif

#ifdef Q_OS_WIN
    void onlyResumeEventsOfWindowsWake() {
        QObject receiver;
        int woken = 0;
        auto watch = std::make_unique<WakeWatch>(&receiver, [&woken] { ++woken; });
        void* const context = watch->context();
        const auto deliver = [context](unsigned long type) {
            std::thread system([context, type] { WakeWatch::powerEvent(context, type, nullptr); });
            system.join();
            QCoreApplication::processEvents();
        };
        deliver(PBT_APMSUSPEND);
        QCOMPARE(woken, 0);
        deliver(PBT_APMRESUMEAUTOMATIC);
        QCOMPARE(woken, 1);
        deliver(PBT_APMRESUMESUSPEND);
        QCOMPARE(woken, 2);
        // A callback Windows still had on its way when the watch closed.
        watch.reset();
        deliver(PBT_APMRESUMEAUTOMATIC);
        QCOMPARE(woken, 2);
    }
#endif
};

QTEST_GUILESS_MAIN(ScheduleWakeTest)
#include "ScheduleWakeTest.moc"
