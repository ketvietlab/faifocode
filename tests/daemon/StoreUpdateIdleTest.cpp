// ADR 2026-12-08: an engine with no window steps aside only for a downloaded version, after it
// has been quiet, once a day.
#include "service/StoreUpdateIdle.h"

#include "StoreUpdateFakes.h"

#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

using faifocode::daemon::StoreUpdateEngine;
using faifocode::daemon::StoreUpdateIdle;
using store_fakes::Result;

namespace {

struct Rig final {
    Rig() {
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
        auto fakePreferences =
            std::make_unique<faifocode::store::UpdatePreferences>(directory.filePath("u.ini"));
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
};

QTEST_GUILESS_MAIN(StoreUpdateIdleTest)
#include "StoreUpdateIdleTest.moc"
