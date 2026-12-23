#include "runtime/executor/LinuxJobContainment.h"

#include <QElapsedTimer>
#include <QtTest>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <functional>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

using namespace faifocode::daemon::executor;

namespace {

// A cgroup.events reader that answers `answers` in order and repeats the last one.
struct Events {
    QList<std::optional<QByteArray>> answers;
    int reads = 0;
    std::optional<QByteArray> operator()() {
        const auto answer = answers.at(std::min<qsizetype>(reads, answers.size() - 1));
        ++reads;
        return answer;
    }
};

// Time in milliseconds that passes only in the sleeps a wait asks for and in what a test adds.
struct FakeClock {
    qint64 now = 0;
    QList<qint64> sleeps;
    LinuxWaitClock clock() {
        return {[this] { return std::chrono::milliseconds(now); },
                [this](const std::chrono::nanoseconds time) {
                    sleeps.append(
                        std::chrono::duration_cast<std::chrono::milliseconds>(time).count());
                    now += sleeps.constLast();
                }};
    }
    // `read`, ended after 100 calls so that a wait that misses its deadline fails instead of
    // hanging.
    std::function<std::optional<QByteArray>()>
    limited(std::function<std::optional<QByteArray>()> read) {
        return [read = std::move(read), calls = 0]() mutable {
            return ++calls > 100 ? std::nullopt : read();
        };
    }
};

// The wait status of a real child that ends as `child` makes it.
int statusOf(void (*child)()) {
    const pid_t pid = fork();
    if (pid == 0) {
        child();
        _exit(0);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return status;
}

} // namespace

class LinuxProbeWaitTest final : public QObject {
    Q_OBJECT

  private slots:
    void readsThePopulatedLineOnly() {
        QCOMPARE(linuxPopulatedOf("populated 0\nfrozen 0"), LinuxPopulated::Empty);
        QCOMPARE(linuxPopulatedOf("frozen 1\npopulated 1"), LinuxPopulated::Populated);
        for (const QByteArray& unclear :
             {QByteArray(), QByteArray("frozen 0"), QByteArray("populated 2"),
              QByteArray("populated  0"), QByteArray("populated"), QByteArray("populated 0 "),
              QByteArray("populated 0\npopulated 0"), QByteArray("populated 1\npopulated 0")})
            QCOMPARE(linuxPopulatedOf(unclear), LinuxPopulated::Unknown);
    }

    // (1) A boundary that still reports populated 1 and then 0 is empty.
    void populatedThenEmptyIsEmpty() {
        Events events{{QByteArray("populated 1\nfrozen 0"), QByteArray("populated 0\nfrozen 0")}};
        QVERIFY(linuxAwaitEmpty(std::ref(events), 1000, 5));
        QCOMPARE(events.reads, 2);
    }

    // (2) Still populated at the deadline fails, and the wait ends exactly there: every sleep is
    // the poll, cut to the time left before the deadline.
    void stillPopulatedAtTheDeadlineFails_data() {
        QTest::addColumn<int>("poll");
        QTest::addColumn<QList<qint64>>("sleeps");
        QTest::newRow("poll-divides-the-deadline") << 50 << QList<qint64>{50, 50, 50, 50};
        QTest::newRow("last-sleep-is-cut") << 60 << QList<qint64>{60, 60, 60, 20};
        QTest::newRow("poll-beyond-the-deadline") << 60'000 << QList<qint64>{200};
    }

    void stillPopulatedAtTheDeadlineFails() {
        QFETCH(int, poll);
        QFETCH(QList<qint64>, sleeps);
        FakeClock clock;
        Events events{{QByteArray("populated 1")}};
        QVERIFY(!linuxAwaitEmpty(clock.limited(std::ref(events)), 200, poll, clock.clock()));
        QCOMPARE(clock.sleeps, sleeps);
        QCOMPARE(clock.now, 200);
        QCOMPARE(events.reads, sleeps.size() + 1);
    }

    // The deadline is fixed when the wait starts: slow reads do not extend it, and the sleep before
    // the last read is cut to it, so only that read can end later.
    void slowReadsDoNotExtendTheDeadline() {
        FakeClock clock;
        Events events{{QByteArray("populated 1")}};
        const auto slowRead = [&] {
            clock.now += 60;
            return events();
        };
        QVERIFY(!linuxAwaitEmpty(clock.limited(slowRead), 200, 50, clock.clock()));
        QCOMPARE(clock.sleeps, QList<qint64>({50, 30}));
        QCOMPARE(clock.now, 260);
        QCOMPARE(events.reads, 3);
    }

    // The clock the daemon uses: it advances with real time and sleeps at least as long as asked.
    // How much longer is the scheduler's doing, so there is no upper bound here.
    void theMonotonicClockSleeps() {
        const auto clock = LinuxWaitClock::monotonic();
        QElapsedTimer elapsed;
        elapsed.start();
        const auto before = clock.now();
        clock.sleep(std::chrono::milliseconds(20));
        QVERIFY(clock.now() - before >= std::chrono::milliseconds(20));
        QVERIFY(elapsed.nsecsElapsed() >= 20'000'000);
    }

    // (3) An unreadable file or an unclear text fails at once, also after populated 1.
    void unreadableOrUnclearFailsAtOnce() {
        Events unreadable{{std::nullopt}};
        QVERIFY(!linuxAwaitEmpty(std::ref(unreadable), 1000, 5));
        QCOMPARE(unreadable.reads, 1);
        Events unclear{{QByteArray("populated x")}};
        QVERIFY(!linuxAwaitEmpty(std::ref(unclear), 1000, 5));
        QCOMPARE(unclear.reads, 1);
        Events lost{{QByteArray("populated 1"), std::nullopt}};
        QVERIFY(!linuxAwaitEmpty(std::ref(lost), 1000, 5));
        QCOMPARE(lost.reads, 2);
    }

    // (4) A launcher that was not placed, exited nonzero or was killed fails without waiting.
    void aFailedLauncherFailsWithoutWaiting() {
        int asked = 0;
        const auto emptied = [&asked] {
            ++asked;
            return true;
        };
        const int clean = statusOf([] { _exit(0); });
        const int nonzero = statusOf([] { _exit(125); });
        const int killed = statusOf([] { raise(SIGKILL); });
        QVERIFY(WIFEXITED(clean) && WEXITSTATUS(clean) == 0);
        QVERIFY(!linuxProbeSucceeded(false, clean, emptied));
        QVERIFY(!linuxProbeSucceeded(true, nonzero, emptied));
        QVERIFY(!linuxProbeSucceeded(true, killed, emptied));
        QCOMPARE(asked, 0);
        QVERIFY(linuxProbeSucceeded(true, clean, emptied));
        QCOMPARE(asked, 1);
        QVERIFY(!linuxProbeSucceeded(true, clean, [] { return false; }));
    }

    // Root is refused before the user manager is asked, so it is never told to start one.
    void anAccountIsRefusedBeforeTheProbe() {
        const QString prefix = "Background commands cannot run on this Linux machine: ";
        for (const bool hasBootIdentity : {true, false}) {
            const QString root = linuxAccountRefusal(true, hasBootIdentity);
            QVERIFY2(root.startsWith(prefix + "FaifoEngine runs as root."), qPrintable(root));
            QVERIFY(!root.contains("enable-linger"));
        }
        const QString unidentified = linuxAccountRefusal(false, false);
        QVERIFY2(unidentified.startsWith(prefix) && unidentified.contains("boot identity"),
                 qPrintable(unidentified));
        QCOMPARE(linuxAccountRefusal(false, true), QString());
    }

    void aRefusalNamesTheMissingCapability_data() {
        QTest::addColumn<QString>("diagnostic");
        QTest::addColumn<bool>("apparmor");
        QTest::addColumn<QString>("cause");
        QTest::newRow("denied-namespace")
            << "containment_unavailable: user/mount/PID/cgroup namespaces are required "
               "[stage=user_namespace op=unshare] (errno=13)"
            << false << "unprivileged user namespaces";
        QTest::newRow("denied-by-apparmor")
            << "containment_unavailable: user/mount/PID/cgroup namespaces are required "
               "[stage=uid_map op=write] (errno=1)"
            << true << "kernel.apparmor_restrict_unprivileged_userns";
        QTest::newRow("no-user-manager")
            << "Failed to connect to bus: No medium found" << false << "loginctl enable-linger";
        QTest::newRow("slow-user-manager")
            << "The user service manager did not answer within its deadline." << false
            << "Try again";
        QTest::newRow("no-delegation")
            << "containment_unavailable: The cgroup v2 hierarchy is not mounted with nsdelegate. "
               "[stage=boundary op=create] (errno=0)"
            << true << "cgroup v2 mounted with nsdelegate";
        QTest::newRow("silent") << QString() << true << "cgroup v2 mounted with nsdelegate";
        QTest::newRow("other") << "Something new" << false << "the check that isolates a command";
    }

    // The user reads what the machine lacks; the diagnostic stays, for whoever fixes it.
    void aRefusalNamesTheMissingCapability() {
        QFETCH(QString, diagnostic);
        QFETCH(bool, apparmor);
        QFETCH(QString, cause);
        const QString reason = linuxContainmentReason(diagnostic, apparmor);
        QVERIFY2(reason.startsWith("Background commands cannot run on this Linux machine: "),
                 qPrintable(reason));
        QVERIFY2(reason.contains(cause), qPrintable(reason));
        QVERIFY(!reason.contains("containment_unavailable"));
        const bool namespaceStage = !diagnostic.contains("stage=boundary") && !diagnostic.isEmpty();
        QCOMPARE(reason.contains("AppArmor"), apparmor && namespaceStage);
        QCOMPARE(reason.contains("Details: "), !diagnostic.isEmpty());
        QCOMPARE(reason.contains("errno=13"), diagnostic.contains("errno=13"));
    }
};

QTEST_GUILESS_MAIN(LinuxProbeWaitTest)
#include "LinuxProbeWaitTest.moc"
