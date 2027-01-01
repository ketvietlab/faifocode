#include "prefix_memory/OptionalContextBudget.h"

#include <QtTest/QTest>

using namespace faifocode::daemon::prefix_memory;

namespace {
Window window() {
    return {"principal", "machine", "repo", "account", "codex", "model", "thread", "generation"};
}

Envelope envelope(Tokens limit, Tokens occupied) {
    return {Occupancy{window(), limit, occupied}, {}, 0, {}, {0, 0, 0, 0, 0, 0, 0, 0, 0}};
}

QJsonObject sample(Tokens occupied, Tokens input, Bound cached = {}) {
    QJsonObject total{{"inputTokens", input}};
    if (cached)
        total.insert("cachedInputTokens", *cached);
    return {{"modelContextWindow", 258400},
            {"last", QJsonObject{{"totalTokens", occupied}}},
            {"total", total}};
}
} // namespace

class OptionalContextBudgetTest : public QObject {
    Q_OBJECT

  private slots:
    void workedCase() {
        auto input = envelope(32000, 18000);
        input.required = {300, 200, 300, 700, 300, 100, 100, 3500, 500};
        const auto before = capacity(window(), input, {0, 1300, 0, 0});
        QVERIFY(before);
        QCOMPARE(before->occupied, 20000);
        QCOMPARE(before->free, 8000);
        QCOMPARE(before->available(Kind::ExplicitRecall), 300);
        const auto reserved = capacity(window(), input, {180, 1480, 180, 0});
        QCOMPARE(reserved->occupied, 20180);
        QCOMPARE(reserved->available(Kind::Prefix), 120);
        input.uncoveredRequired = 180;
        const auto accepted = capacity(window(), input, {0, 1480, 180, 0});
        QCOMPARE(accepted->occupied, reserved->occupied);
        QCOMPARE(accepted->windowLeft, reserved->windowLeft);
        input.required.replyReserve = 9800;
        QCOMPARE(capacity(window(), input, {0, 1480, 180, 0})->free, 1520);
    }

    void percentageBoundaries() {
        for (const Tokens reserved : {0, 1}) {
            for (const Tokens offset : {-1, 0, 1}) {
                const Charges charges{reserved, reserved, reserved, reserved};
                const auto at = [&](Tokens boundary) {
                    return *capacity(window(), envelope(100000, boundary + offset - reserved),
                                     charges);
                };
                QCOMPARE(at(30000).available(Kind::Automatic),
                         (offset < 0 ? 2000 : 1000) - reserved);
                QCOMPARE(at(60000).available(Kind::Automatic),
                         (offset < 0 ? 1000 : 500) - reserved);
                QCOMPARE(at(80000).available(Kind::Automatic), offset < 0 ? 500 - reserved : 0);
                QCOMPARE(at(80000).available(Kind::Prefix), offset < 0 ? 800 : 0);
                QCOMPARE(at(80000).available(Kind::ExplicitRecall), 500);
                QCOMPARE(at(90000).available(Kind::ExplicitRecall), offset < 0 ? 1 : 0);
            }
        }
        QCOMPARE(capacity(window(), envelope(100001, 80000), {})->available(Kind::Prefix), 800);
        QCOMPARE(capacity(window(), envelope(100001, 80001), {})->available(Kind::Prefix), 0);
    }

    void limitsAndUnknowns() {
        auto input = envelope(100000, 1000);
        const auto budget = capacity(window(), input, {});
        QCOMPARE(budget->windowLeft, 4000);
        QCOMPARE(budget->available(Kind::ExplicitRecall), 500);
        QCOMPARE(budget->available(Kind::Prefix), 800);
        QCOMPARE(budget->available(Kind::Schema), 2000);
        input.smallerEffectiveLimit = 20000;
        QCOMPARE(capacity(window(), input, {0, 999, 0, 0})->available(Kind::Schema), 1);
        input.required.attachments.reset();
        QVERIFY(!capacity(window(), input, {}));
        input.required.attachments = 0;
        input.required.toolReserve.reset();
        QVERIFY(!capacity(window(), input, {}));
        input.required.toolReserve = 0;
        input.observation->window.thread = "other";
        QVERIFY(!capacity(window(), input, {}));
        input.observation = Occupancy{window(), 100000, -1};
        QVERIFY(!capacity(window(), input, {}));
        input.observation.reset();
        QVERIFY(!capacity(window(), input, {}));
        input.verifiedEmptyCapacity = 100000;
        input.required.nativeOverhead.reset();
        QVERIFY(!capacity(window(), input, {}));
        input.required.nativeOverhead = 250;
        QCOMPARE(capacity(window(), input, {})->occupied, 250);
    }

    void lunaUsage() {
        CodexUsage usage(window());
        auto catalogOnly = envelope(272000, 0);
        catalogOnly.observation = usage.occupancy();
        QVERIFY(!capacity(window(), catalogOnly, {}));
        usage.beginTurn("new", true);
        usage.observe(window(), "new", 1, sample(12630, 12622));
        auto last = sample(12755, 25364);
        last.insert(
            "last",
            QJsonObject{{"totalTokens", 12755}, {"inputTokens", 12742}, {"outputTokens", 13}});
        usage.observe(window(), "new", 2, last);
        usage.observe(window(), "new", 2, last);
        usage.finishTurn("new", true);
        usage.observe(window(), "new", 2, last);
        QCOMPARE(usage.turnInput(), Bound{25364});
        QVERIFY(!usage.turnCachedInput());
        QCOMPARE(usage.occupancy()->capacity, 258400);
        QCOMPARE(usage.occupancy()->occupied, 12755);

        CodexUsage resumed(window());
        resumed.beginTurn("preceding");
        resumed.observe(window(), "preceding", 1, sample(12630, 12624, 10000));
        resumed.finishTurn("preceding", true);
        QVERIFY(!resumed.turnInput());
        resumed.beginTurn("reused");
        resumed.observe(window(), "reused", 1, sample(12695, 25315, 22000));
        resumed.finishTurn("reused", true);
        resumed.finishTurn("reused", true);
        QCOMPARE(resumed.turnInput(), Bound{12691});
        QCOMPARE(resumed.turnCachedInput(), Bound{12000});

        resumed.beginTurn("reset");
        resumed.observe(window(), "reset", 1, sample(70, 68));
        resumed.finishTurn("reset", true);
        QVERIFY(!resumed.turnInput());
        QVERIFY(!resumed.occupancy());
    }

    void cacheGapAndRegression() {
        CodexUsage usage(window());
        usage.beginTurn("turn", true);
        usage.observe(window(), "turn", 1, sample(1000, 900, 800));
        usage.observe(window(), "turn", 2, sample(1100, 1000));
        usage.observe(window(), "turn", 3, sample(1200, 1100, 700));
        usage.finishTurn("turn", true);
        QCOMPARE(usage.turnInput(), Bound{1100});
        QVERIFY(!usage.turnCachedInput());
        QCOMPARE(usage.occupancy()->occupied, 1200);
    }

    void regressedInputInvalidatesOccupancyImmediately() {
        CodexUsage usage(window());
        usage.beginTurn("turn", true);
        usage.observe(window(), "turn", 1, sample(1000, 900));
        QVERIFY(usage.occupancy());
        usage.observe(window(), "turn", 2, sample(1100, 850));
        QVERIFY(!usage.occupancy());
        usage.observe(window(), "turn", 3, sample(1200, 1000));
        QVERIFY(!usage.occupancy());
        usage.finishTurn("turn", true);
        QVERIFY(!usage.turnInput());
    }

    void cacheRollbackStaysUnknownAfterRecovery() {
        CodexUsage usage(window());
        usage.beginTurn("turn", true);
        usage.observe(window(), "turn", 1, sample(1000, 900, 800));
        usage.observe(window(), "turn", 2, sample(1100, 1000, 700));
        usage.observe(window(), "turn", 3, sample(1200, 1100, 900));
        usage.finishTurn("turn", true);
        QCOMPARE(usage.turnInput(), Bound{1100});
        QVERIFY(!usage.turnCachedInput());
        QVERIFY(usage.occupancy());
    }

    void invalidUsage() {
        CodexUsage usage(window());
        usage.beginTurn("turn", true);
        usage.observe(window(), "turn", 1, sample(20, 18));
        auto wrong = window();
        wrong.generation = "old";
        usage.observe(wrong, "turn", 2, sample(25, 23));
        QVERIFY(!usage.occupancy());
        usage.observe(window(), "turn", 2, sample(25, 23));
        auto malformed = sample(30, 28);
        malformed.insert("last", QJsonObject{{"totalTokens", 30.5}});
        usage.observe(window(), "turn", 3, malformed);
        QVERIFY(!usage.occupancy());
        usage.observe(window(), "turn", 2, sample(25, 23));
        QVERIFY(!usage.occupancy());
        usage.observe(window(), "turn", 4, sample(30, 28));
        QVERIFY(usage.occupancy());
        usage.invalidateOccupancy();
        QVERIFY(!usage.occupancy());
    }
};

QTEST_GUILESS_MAIN(OptionalContextBudgetTest)
#include "OptionalContextBudgetTest.moc"
