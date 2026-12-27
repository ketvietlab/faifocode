// git.sent_clock/1 without a daemon: the app's estimate of the daemon's clock, what the daemon
// makes of it, and the clock both are read from.
#include "ipc/SentClock.h"
#include "DaemonClock.h"
#include "SleepClock.h"
#include "protocol/DaemonProtocol.h"

#include <QJsonDocument>
#include <QThread>
#include <QtTest>

#include <limits>

using faifocode::remote::DaemonClock;
using namespace faifocode::daemon;
using namespace std::chrono_literals;

class SentClockTest final : public QObject {
    Q_OBJECT

  private slots:
    // The daemon's clock is 1000 s behind this computer's in all of these.
    void theEstimateIsNeverAhead() {
        DaemonClock clock;
        QVERIFY(!clock.at(5000s));
        QVERIFY(!clock.refreshDue(5000s));
        // Asked at 5000 s, read by the daemon at 5001 s, answered at 5004 s.
        clock.answered(5000s, 5004s, 4001s);
        QCOMPARE(*clock.at(5004s), 4001s);
        // A quicker answer comes closer.
        clock.answered(5010s, 5010s + 20ms, 4010s + 10ms);
        QCOMPARE(*clock.at(5010s + 20ms), 4010s + 10ms);
        // A slow one tells nothing new.
        clock.answered(5011s, 5020s, 4011s);
        QVERIFY(*clock.at(5020s) <= 4020s);
        QVERIFY(*clock.at(5020s) >= 4020s - 25ms);
    }
    void timeIsSetAsideForDrift() {
        DaemonClock clock;
        clock.answered(5000s, 5000s, 4000s);
        QCOMPARE(*clock.at(5100s), 4100s - 100ms);
        QVERIFY(!clock.refreshDue(5999s));
        QVERIFY(clock.refreshDue(6000s));
        QCOMPARE(*clock.at(6000s), 5000s - 1s);
        // An answer that took longer than that does not help, but is not asked for again at once.
        clock.answered(6000s, 6003s, 5000s);
        clock.refreshed(6003s);
        QVERIFY(!clock.refreshDue(6004s));
        QVERIFY(clock.refreshDue(7003s));
        QVERIFY(*clock.at(6003s) <= 5003s && *clock.at(6003s) >= 5003s - 1100ms);
        // Slow answers do not hide that the estimate is old.
        clock.answered(7000s, 7003s, 6000s);
        QVERIFY(clock.refreshDue(7003s));
        clock.answered(7010s, 7010s, 6010s);
        QVERIFY(!clock.refreshDue(7010s));
        QCOMPARE(*clock.at(7010s), 6010s);
    }
    void aClockThatStoodStillIsNoticed() {
        DaemonClock clock;
        clock.answered(5000s, 5000s, 4000s);
        // The virtual machine was paused for a minute, and its clock with it.
        clock.answered(5100s, 5101s, 4040s);
        QCOMPARE(*clock.at(5101s), 4040s);
    }
    // The daemon reads its clock when it answers, which can be long after it was asked.
    void aSlowAnswerAfterTheClockStoodStillIsNotAhead() {
        DaemonClock clock;
        clock.answered(5000s, 5000s, 4000s);
        // Paused for 70 s; then a command ran for 10 s, and its answer came at once.
        clock.answered(5100s, 5110s, 4040s);
        QCOMPARE(*clock.at(5110s), 4040s);
        // The next command is stuck for 40 s: the daemon sees all of them.
        const auto now = RequestArrivals::Clock::now();
        const QJsonValue sent(qint64(clock.at(5111s)->count()));
        QVERIFY(countedFrom(sent, 4081s, now, now) <= now - 40s);
        // A quick answer brings the estimate back up.
        clock.answered(5160s, 5160s, 4090s);
        QCOMPARE(*clock.at(5160s), 4090s);
    }
    void aDaemonThatJustStartedCanBeBelowZero() {
        DaemonClock clock;
        clock.answered(5000s, 5010s, 1s);
        QCOMPARE(*clock.at(5010s), 1s);
        clock = {};
        clock.answered(5000s, 5010s, 0s);
        QVERIFY(*clock.at(5005s) == -5s);
    }

    void theDaemonCountsFromTheEarlierMoment_data() {
        QTest::addColumn<QJsonValue>("sent"); // The daemon's clock shows 60 000.
        QTest::addColumn<qint64>("age");      // The request arrived 2 s ago.
        QTest::newRow("absent") << QJsonValue(QJsonValue::Undefined) << qint64(2'000);
        QTest::newRow("text") << QJsonValue("59000") << qint64(2'000);
        QTest::newRow("null") << QJsonValue(QJsonValue::Null) << qint64(2'000);
        QTest::newRow("infinite") << QJsonValue(-std::numeric_limits<double>::infinity())
                                  << qint64(2'000);
        QTest::newRow("not a number")
            << QJsonValue(std::numeric_limits<double>::quiet_NaN()) << qint64(2'000);
        QTest::newRow("to come") << QJsonValue(60'001) << qint64(2'000);
        QTest::newRow("after it arrived") << QJsonValue(59'000) << qint64(2'000);
        QTest::newRow("before it arrived") << QJsonValue(20'000) << qint64(40'000);
        QTest::newRow("a part of a millisecond") << QJsonValue(19'999.5) << qint64(40'001);
        QTest::newRow("before the daemon started") << QJsonValue(-5'000) << qint64(65'000);
        QTest::newRow("no clock goes back that far") << QJsonValue(-1e300) << qint64(86'400'000);
    }
    void theDaemonCountsFromTheEarlierMoment() {
        QFETCH(QJsonValue, sent);
        QFETCH(qint64, age);
        const auto now = RequestArrivals::Clock::now();
        QCOMPARE(countedFrom(sent, 60s, now, now - 2s), now - std::chrono::milliseconds(age));
    }

    // Some answers are filled up to the limit.
    void theClockNeverMakesAnAnswerTooLarge() {
        constexpr auto clock = 123'456'789ms;
        const QString text = "text";
        QJsonObject envelope{{"correlation_id", "request"}, {"payload", QJsonObject{{text, ""}}}};
        const auto fill = [&](const qsizetype size) {
            envelope.insert("payload", QJsonObject{{text, ""}});
            const auto rest = size + 4 - protocol::encodeFrame(envelope).size();
            envelope.insert("payload", QJsonObject{{text, QString(rest, 'x')}});
        };
        const qsizetype clockBytes = QByteArray(R"("clock_ms":123456789,)").size();
        fill(protocol::maximumFrameBytes - clockBytes);
        const QByteArray with = protocol::encodeAnswer(envelope, clock);
        QCOMPARE(with.size(), protocol::maximumFrameBytes + 4);
        QCOMPARE(QJsonDocument::fromJson(with.mid(4)).object().value("clock_ms").toInteger(),
                 qint64(clock.count()));
        for (const qsizetype size :
             {protocol::maximumFrameBytes - clockBytes + 1, protocol::maximumFrameBytes}) {
            fill(size);
            QCOMPARE(protocol::encodeAnswer(envelope, clock), protocol::encodeFrame(envelope));
        }
    }

    void theClockMoves() {
        const auto before = faifocode::sleepClockNow();
        QThread::msleep(100);
        const auto passed = faifocode::sleepClockNow() - before;
        QVERIFY(passed >= 80ms);
        QVERIFY(passed < 30s);
    }
};

QTEST_GUILESS_MAIN(SentClockTest)
#include "SentClockTest.moc"
