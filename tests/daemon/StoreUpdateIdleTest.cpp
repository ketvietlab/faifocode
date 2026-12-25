// ADR 2026-12-08: an engine with no window steps aside only for a downloaded version, after it
// has been quiet, once a day, and leaves still held when Windows never says how it ended.
#include "service/StoreUpdateIdle.h"

#include "StoreUpdateFakes.h"

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

using faifocode::daemon::StoreUpdateEngine;
using faifocode::daemon::StoreUpdateIdle;
using store_fakes::Result;

namespace {

struct Rig final {
    // `file` shares the choices and the last attempt with an engine that came before.
    explicit Rig(const QString& file = {}) {
        auto fakeStore = std::make_unique<store_fakes::FakeStore>(&calls);
        auto fakeHelper = std::make_unique<store_fakes::FakeRelauncher>(&calls);
        store = fakeStore.get();
        helper = fakeHelper.get();
        StoreUpdateEngine engine;
        engine.ownerPresent = [this] { return owner; };
        engine.quiet = [this](const QDateTime&) { return quiet; };
        engine.hold = [this] {
            calls.append("hold");
            return true;
        };
        engine.release = [this] { calls.append("release"); };
        engine.finish = [this] { calls.append("finish"); };
        auto fakePreferences = std::make_unique<faifocode::store::UpdatePreferences>(
            file.isEmpty() ? directory.filePath("u.ini") : file);
        preferences = fakePreferences.get();
        idle = std::make_unique<StoreUpdateIdle>(std::move(engine), std::move(fakeStore),
                                                 std::move(fakeHelper), std::move(fakePreferences));
    }

    // One step each minute, `minutes` times.
    void pass(int minutes) {
        for (int minute = 0; minute < minutes; ++minute) {
            now = now.addSecs(60);
            idle->step(now);
        }
    }

    QTemporaryDir directory;
    QStringList calls;
    store_fakes::FakeStore* store{nullptr};
    store_fakes::FakeRelauncher* helper{nullptr};
    faifocode::store::UpdatePreferences* preferences{nullptr};
    std::unique_ptr<StoreUpdateIdle> idle;
    QDateTime now{QDate(2026, 12, 24), QTime(8, 0), QTimeZone::UTC};
    bool owner{false};
    bool quiet{true};
};

} // namespace

class StoreUpdateIdleTest final : public QObject {
    Q_OBJECT

  private slots:
    void installsAfterFiveQuietMinutes() {
        Rig rig;
        rig.pass(5);
        QCOMPARE(rig.calls, QStringList({"check", "download"}));
        rig.pass(1);
        QCOMPARE(rig.calls, QStringList({"check", "download", "hold", "helper for engine",
                                         "install", "finish"}));
    }

    void startsTheFiveMinutesAgainAfterAnyWork() {
        Rig rig;
        rig.pass(4);
        rig.quiet = false;
        rig.pass(1);
        rig.quiet = true;
        rig.pass(5);
        QVERIFY(!rig.calls.contains("hold"));
        rig.pass(1);
        QVERIFY(rig.calls.contains("install"));
    }

    void leavesEverythingToAnOpenWindow() {
        Rig rig;
        rig.owner = true;
        rig.pass(30);
        QVERIFY(rig.calls.isEmpty());
    }

    void stepsAsideForNothingThatIsNotWaiting() {
        Rig rig;
        rig.store->found = {true, false, {}};
        rig.pass(30);
        QCOMPARE(rig.calls, QStringList{"check"});
    }

    void doesNothingWhenAChoiceIsOff() {
        Rig rig;
        rig.preferences->setAutomaticDownloads(false);
        rig.pass(30);
        QVERIFY(rig.calls.isEmpty());
    }

    void triesOnceADay() {
        Rig rig;
        rig.store->installed = Result::Failed;
        rig.pass(60);
        QCOMPARE(rig.calls.count("install"), 1);
        QVERIFY(rig.calls.contains("release"));
        QVERIFY(!rig.calls.contains("finish"));
    }

    void leavesStillHeldWhenTheStoreNeverAnswers() {
        Rig rig;
        rig.store->hangs = true;
        rig.pass(6);
        QTRY_VERIFY(rig.calls.contains("finish"));
        QCOMPARE(rig.store->patience, std::chrono::milliseconds(faifocode::store::enginePatience));
        const QStringList left{"check",   "download",     "hold",  "helper for engine",
                               "install", "cancel asked", "finish"};
        QCOMPARE(rig.calls, left);
        // Neither released nor asked again, and the helper is left to start the engine.
        rig.pass(30);
        QCOMPARE(rig.calls, left);
    }

    void aLateAnswerAfterLeavingChangesNothing_data() {
        QTest::addColumn<int>("answer");
        QTest::newRow("installed") << int(Result::Done);
        QTest::newRow("cancelled") << int(Result::Cancelled);
        QTest::newRow("failed") << int(Result::Failed);
    }

    void aLateAnswerAfterLeavingChangesNothing() {
        QFETCH(int, answer);
        Rig rig;
        rig.store->hangs = true;
        rig.pass(6);
        QTRY_VERIFY(rig.calls.contains("finish"));
        const QStringList left = rig.calls;
        rig.store->answerInstall(Result(answer));
        QCOMPARE(rig.calls, left);
    }

    void theEngineStartedAgainAsksNothingForADay() {
        QTemporaryDir shared;
        const QString file = shared.filePath("u.ini");
        {
            Rig first(file);
            first.store->hangs = true;
            first.pass(6);
            QTRY_VERIFY(first.calls.contains("finish"));
        }
        Rig next(file);
        next.pass(60);
        QVERIFY(!next.calls.contains("install"));
        next.now = next.now.addDays(1);
        next.pass(10);
        QCOMPARE(next.calls.count("install"), 1);
    }

    void aVersionThatArrivedAfterTheEngineLeftClearsTheAttempt() {
        const QString before = QCoreApplication::applicationVersion();
        const auto restore =
            qScopeGuard([&before] { QCoreApplication::setApplicationVersion(before); });
        QTemporaryDir shared;
        const QString file = shared.filePath("u.ini");
        QCoreApplication::setApplicationVersion("1.0.0");
        QDateTime left;
        {
            Rig first(file);
            first.store->hangs = true;
            first.pass(6);
            QTRY_VERIFY(first.calls.contains("finish"));
            left = first.now;
        }
        QCoreApplication::setApplicationVersion("1.0.1");
        Rig next(file);
        QVERIFY(!next.preferences->engineAttemptedRecently("1.0.0", left));
        // A further version is not held back by the attempt that led here.
        next.pass(6);
        QCOMPARE(next.calls.count("install"), 1);
    }

    void installsNothingWithoutAHelper() {
        Rig rig;
        rig.helper->ready = false;
        rig.pass(8);
        QVERIFY(!rig.calls.contains("install"));
        QVERIFY(rig.calls.contains("release"));
    }

    void givesWayToAWindowThatOpenedMeanwhile() {
        Rig rig;
        rig.helper->slow = true;
        rig.pass(6);
        rig.owner = true;
        rig.helper->answer();
        QVERIFY(!rig.calls.contains("install"));
        QVERIFY(rig.calls.endsWith("release"));
    }

    void aQaRunNeverReachesTheStore() {
        const QByteArray before = qgetenv("FAIFOCODE_QA_SETTINGS_DIR");
        const auto restore = qScopeGuard([&before] {
            if (before.isNull())
                qunsetenv("FAIFOCODE_QA_SETTINGS_DIR");
            else
                qputenv("FAIFOCODE_QA_SETTINGS_DIR", before);
        });
        int asked = 0;
        const auto packaged = [&asked]() -> std::unique_ptr<faifocode::store::StoreUpdates> {
            ++asked;
            return nullptr;
        };
        qunsetenv("FAIFOCODE_QA_SETTINGS_DIR");
        QVERIFY(!faifocode::daemon::createStoreUpdateIdle(nullptr, nullptr, packaged));
        QCOMPARE(asked, 1);
        qputenv("FAIFOCODE_QA_SETTINGS_DIR", "qa-settings");
        QVERIFY(!faifocode::daemon::createStoreUpdateIdle(nullptr, nullptr, packaged));
        QCOMPARE(asked, 1);
    }
};

QTEST_GUILESS_MAIN(StoreUpdateIdleTest)
#include "StoreUpdateIdleTest.moc"
