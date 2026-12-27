#include "AutoreleaseProbe.h"
#include "service/DaemonApplication.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QEvent>
#include <QEventLoop>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <malloc/malloc.h>

using namespace faifocode::daemon;
using namespace faifocode::test;

namespace {

const auto probeEventType = static_cast<QEvent::Type>(QEvent::registerEventType());

// Runs its handler for each probe event it receives, on the thread it lives in.
class ProbeReceiver final : public QObject {
  public:
    explicit ProbeReceiver(std::function<void()> handler = autoreleaseProbe)
        : handler_(std::move(handler)) {}

    bool event(QEvent* event) override {
        if (event->type() != probeEventType)
            return QObject::event(event);
        handler_();
        return true;
    }

  private:
    std::function<void()> handler_;
};

void postProbes(QObject* receiver, int count) {
    for (int index = 0; index < count; ++index)
        QCoreApplication::postEvent(receiver, new QEvent(probeEventType));
}

qint64 allocatedBytes() {
    malloc_statistics_t statistics{};
    malloc_zone_statistics(nullptr, &statistics);
    return qint64(statistics.size_in_use);
}

} // namespace

// QCoreApplication's event loop on macOS never drains an autorelease pool, so an object that Qt
// or a framework autoreleases while the daemon handles an event must be released by the pool
// DaemonApplication puts around that delivery, not when the process exits.
class DaemonAutoreleasePoolTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() { resetReleasedProbes(); }

    void postedEventsReleaseWhatTheyAutorelease() {
        ProbeReceiver receiver;
        postProbes(&receiver, 50);
        QCoreApplication::sendPostedEvents(&receiver, probeEventType);
        QCOMPARE(releasedProbes(), 50);
    }

    void timerCallbacksReleaseWhatTheyAutorelease() {
        QTimer::singleShot(0, this, [] { autoreleaseProbe(); });
        QTRY_COMPARE(releasedProbes(), 1);
    }

    void workerThreadEventsReleaseWhatTheyAutorelease() {
        QThread thread;
        ProbeReceiver receiver;
        receiver.moveToThread(&thread);
        thread.start();
        const auto stop = qScopeGuard([&thread] {
            thread.quit();
            thread.wait();
        });
        postProbes(&receiver, 50);
        // Delivered after the probes, so they have all been handled when it returns.
        QMetaObject::invokeMethod(&receiver, [] {}, Qt::BlockingQueuedConnection);
        QCOMPARE(releasedProbes(), 50);
    }

    void aNestedEventLoopKeepsThePoolsBalanced() {
        int releasedInside = -1;
        ProbeReceiver receiver([&releasedInside] {
            autoreleaseProbe();
            QEventLoop loop;
            QTimer::singleShot(0, &loop, [&loop] {
                autoreleaseProbe();
                loop.quit();
            });
            loop.exec();
            // The inner delivery has its own pool; the outer one is still open.
            releasedInside = releasedProbes();
        });
        postProbes(&receiver, 1);
        QCoreApplication::sendPostedEvents(&receiver, probeEventType);
        QCOMPARE(releasedInside, 1);
        QCOMPARE(releasedProbes(), 2);
    }

    // A pool thread handles no events, so nothing drains what Qt autoreleases there when it reads
    // the environment for each git run. The heartbeat's thread kept every copy that way.
    void gitReadsOnAPoolThreadKeepNoEnvironment() {
        QTemporaryDir repository;
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.setWorkingDirectory(repository.path());
            process.start(QStringLiteral("git"), arguments);
            return process.waitForFinished(10'000) && process.exitCode() == 0;
        };
        QVERIFY(git({"init"}));
        QVERIFY(git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "--allow-empty", "-m", "Fixture"}));

        // One copy of the environment is then at least 200 KB.
        QList<QByteArray> names;
        for (int index = 0; index < 100; ++index)
            names.append("FAIFOCODE_TEST_VARIABLE_" + QByteArray::number(index));
        for (const QByteArray& name : std::as_const(names))
            qputenv(name.constData(), QByteArray(2'000, 'x'));
        const auto restore = qScopeGuard([&names] {
            for (const QByteArray& name : std::as_const(names))
                qunsetenv(name.constData());
        });

        // The count covers the whole process, where blocks of 128 KB to 16 MB come and go on their
        // own, in either direction. A leak grows every window by megabytes, so take the third
        // smallest of nine: passing blocks can inflate six windows or free memory in two.
        const auto growthOf = [](const std::function<void()>& work) {
            QList<qint64> grown;
            QThreadPool pool;
            pool.start([&work, &grown] {
                work(); // What the first call keeps for good is not growth.
                for (int window = 0; window < 9; ++window) {
                    const qint64 before = allocatedBytes();
                    for (int round = 0; round < 20; ++round)
                        work();
                    grown.append(allocatedBytes() - before);
                }
            });
            pool.waitForDone();
            std::sort(grown.begin(), grown.end());
            return grown.at(2);
        };
        const qint64 oneCopy = 200'000;
        QCOMPARE_LT(growthOf([] { (void)ReadOnlyWorkspaceFiles::hardenedGitEnvironment(); }),
                    oneCopy);
        const WorkspaceFileScope scope{QStringLiteral("owner"),    QStringLiteral("workspace"),
                                       QStringLiteral("machine"),  QStringLiteral("repository"),
                                       QStringLiteral("worktree"), repository.path()};
        QString revision;
        QCOMPARE_LT(
            growthOf([&revision, &scope] { revision = ReadOnlyWorkspaceFiles(scope).revision(); }),
            oneCopy);
        QVERIFY(!revision.isEmpty());
    }
};

int main(int argc, char* argv[]) {
    DaemonApplication application(argc, argv);
    DaemonAutoreleasePoolTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "DaemonAutoreleasePoolTest.moc"
