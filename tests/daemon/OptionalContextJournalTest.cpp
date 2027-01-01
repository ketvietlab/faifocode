#include "prefix_memory/OptionalContextJournal.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <atomic>
#include <thread>

using namespace faifocode::daemon::prefix_memory;

namespace {
Window window() {
    return {"principal", "machine", "repo", "account", "codex", "model", "thread", "generation"};
}

Candidate candidate(const QString& id, Tokens size, Kind kind = Kind::ExplicitRecall) {
    return {id, kind, id, "version", "digest", "scope", "source", "permission", size};
}

BudgetReading reading(const Window& key, Tokens used = 1000, qint64 epoch = 1,
                      qint64 revision = 1) {
    return {
        {Occupancy{key, 32000, used}, {}, 0, {}, {0, 0, 0, 0, 0, 0, 0, 0, 0}}, {}, epoch, revision};
}

Tokens charged(const JournalState& state) {
    Tokens total = 0;
    for (const auto& receipt : state.receipts) {
        if (receipt.delivery != Delivery::Rejected)
            total += receipt.candidate.tokens;
    }
    return total;
}
} // namespace

class OptionalContextJournalTest : public QObject {
    Q_OBJECT

  private slots:
    void explicitPriorityAndWireOrder() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        QVERIFY(journal.initializeVerifiedWindow(window()));
        // Carry 1,300 charged tokens, leaving 300 for this dispatch. The 160 prefix
        // would fit on its own, but the 180 explicit selection must be reserved first.
        auto constrained = window();
        constrained.generation = "constrained";
        QVERIFY(journal.initializeVerifiedWindow(
            constrained, {{"prior", candidate("prior", 1300), Delivery::Accepted}}));
        auto limited = reading(constrained, 20000);
        limited.coveredAttempts.insert("prior");
        const auto recall = candidate("recall", 180);
        const auto prefix = candidate("prefix", 160, Kind::Prefix);
        auto allocation = journal.reserve(constrained, "turn", limited, {prefix, recall});
        QVERIFY(allocation);
        QCOMPARE(allocation->items, QVector<Candidate>{recall});
        QCOMPARE(charged(*journal.read(constrained)), 1480);
        allocation = journal.reserve(window(), "turn", reading(window()),
                                     {recall, prefix, candidate("auto", 15, Kind::Automatic)});
        QVERIFY(allocation);
        QCOMPARE(allocation->items, (QVector<Candidate>{prefix, recall}));
    }

    void explicitAndAutomaticShareRecallIdentity() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        const auto key = window();
        QVERIFY(journal.initializeVerifiedWindow(key));
        const auto explicitRecall = candidate("explicit", 180);
        auto automatic = explicitRecall;
        automatic.attempt = "automatic";
        automatic.kind = Kind::Automatic;
        const auto allocation =
            journal.reserve(key, "turn", reading(key), {automatic, explicitRecall}, true);
        QVERIFY(allocation);
        QCOMPARE(allocation->items, QVector<Candidate>{explicitRecall});
        QCOMPARE(charged(*journal.read(key)), 180);
        QVERIFY(journal.recordOutcome(key, explicitRecall.attempt, Delivery::Accepted));
        const auto later = journal.reserve(key, "next", reading(key), {automatic}, true);
        QVERIFY(later);
        QVERIFY(later->items.isEmpty());
        QCOMPARE(charged(*journal.read(key)), 180);
    }

    void recoveryAndResend() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        const auto a = window();
        auto b = a;
        b.thread = "thread-b";
        QVERIFY(journal.initializeVerifiedWindow(a));
        auto readA = reading(a);
        auto original = candidate("first", 490);
        QCOMPARE(journal.reserve(a, "task-a-turn", readA, {original})->items.size(), 1);
        QVERIFY(journal.recordOutcome(a, original.attempt, Delivery::Unknown));
        QVERIFY(journal.initializeVerifiedWindow(b));
        QCOMPARE(journal.reserve(b, "task-b-turn", reading(b), {original})->items.size(), 1);

        OptionalContextJournal restarted(dir.path());
        QCOMPARE(restarted.read(a)->receipts.size(), 1);
        QCOMPARE(restarted.read(a)->receipts.first().delivery, Delivery::Unknown);
        QCOMPARE(restarted.read(b)->receipts.first().delivery, Delivery::Reserved);
        QCOMPARE(charged(*restarted.read(a)), 490);
        QCOMPARE(restarted.reserve(a, "task-a-turn", readA, {original})->items.size(), 0);
        auto resend = original;
        resend.attempt = "resend";
        QCOMPARE(restarted.reserve(a, "return-a", readA, {resend})->items.size(), 0);
        QVERIFY(restarted.recordOutcome(a, original.attempt, Delivery::Accepted));
        QVERIFY(restarted.recordOutcome(a, original.attempt, Delivery::Accepted));
        QCOMPARE(charged(*restarted.read(a)), 490);
        readA.coveredAttempts.insert(original.attempt);
        QCOMPARE(restarted.reserve(a, "renamed-task-turn", readA, {resend})->items.size(), 0);

        QVERIFY(restarted.invalidateObservation(a));
        QVERIFY(!restarted.reserve(a, "compact", readA, {resend}));
        readA = reading(a, 1000, 2);
        QCOMPARE(restarted.reserve(a, "compact", readA, {resend})->items.size(), 0);
        QVERIFY(!restarted.recordProvenAbsence(a, original.attempt, 1));
        QVERIFY(restarted.recordProvenAbsence(a, original.attempt, 2));
        QCOMPARE(restarted.reserve(a, "compact", readA, {resend})->items.size(), 1);
        QVERIFY(restarted.recordOutcome(a, resend.attempt, Delivery::Accepted));
        QCOMPARE(charged(*restarted.read(a)), 980);

        auto fresh = a;
        fresh.generation = "fresh";
        QVERIFY(!restarted.read(fresh));
        QVERIFY(!restarted.reserve(fresh, "start", reading(fresh), {original}));
        QVERIFY(restarted.initializeVerifiedWindow(fresh));
        QCOMPARE(charged(*restarted.read(fresh)), 0);
        QCOMPARE(restarted.reserve(fresh, "start", reading(fresh), {original})->items.size(), 1);
    }

    void acceptedCoverageAndDefiniteRejection() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        const auto key = window();
        QVERIFY(journal.initializeVerifiedWindow(key));
        auto first = candidate("first", 300);
        auto next = candidate("next", 300);
        auto edge = reading(key, 28200);
        QCOMPARE(journal.reserve(key, "turn", edge, {first})->items.size(), 1);
        QVERIFY(journal.recordOutcome(key, first.attempt, Delivery::Accepted));
        QVERIFY(!journal.recordOutcome(key, first.attempt, Delivery::Rejected));
        edge.revision = 2;
        edge.envelope.observation->occupied = 28500;
        QCOMPARE(journal.reserve(key, "turn", edge, {next})->items.size(), 0);
        edge.revision = 3;
        edge.coveredAttempts.insert(first.attempt);
        QCOMPARE(journal.reserve(key, "turn", edge, {next})->items.size(), 1);
        QVERIFY(journal.recordOutcome(key, next.attempt, Delivery::Rejected));
        QVERIFY(journal.recordOutcome(key, next.attempt, Delivery::Rejected));
        QCOMPARE(charged(*journal.read(key)), 300);
        QCOMPARE(journal.reserve(key, "turn", edge, {next})->items.size(), 0);
        next.attempt = "new-attempt";
        QCOMPARE(journal.reserve(key, "turn", edge, {next})->items.size(), 1);
        QCOMPARE(charged(*journal.read(key)), 600);
        edge.revision = 2;
        QVERIFY(!journal.reserve(key, "turn", edge, {candidate("stale", 1)}));
    }

    void concurrentReservationsAndCrashBeforeAcknowledgement() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        const auto key = window();
        QVERIFY(journal.initializeVerifiedWindow(key));
        const auto edge = reading(key, 28500);
        std::atomic<int> ready{0};
        std::atomic<bool> start{false};
        std::optional<Allocation> first, second;
        const auto reserve = [&](const QString& id, std::optional<Allocation>& result) {
            OptionalContextJournal contender(dir.path());
            ++ready;
            while (!start.load())
                std::this_thread::yield();
            result = contender.reserve(key, "turn", edge, {candidate(id, 300)});
        };
        std::thread one(reserve, "one", std::ref(first));
        std::thread two(reserve, "two", std::ref(second));
        while (ready.load() != 2)
            std::this_thread::yield();
        start = true;
        one.join();
        two.join();
        QVERIFY(first && second);
        QCOMPARE(first->items.size() + second->items.size(), 1);
        OptionalContextJournal reopened(dir.path());
        const auto state = reopened.read(key);
        QCOMPARE(charged(*state), 300);
        const auto winner = state->receipts.first();
        QCOMPARE(winner.delivery, Delivery::Reserved);
        auto unproven = edge;
        unproven.coveredAttempts.insert(winner.candidate.attempt);
        QVERIFY(!reopened.reserve(key, "turn", unproven, {candidate("third", 1)}));
        QCOMPARE(reopened.reserve(key, "turn", edge, {candidate("third", 1)})->items.size(), 0);
    }

    void carriedHistoryAndCorruptJournal() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        OptionalContextJournal journal(dir.path());
        const auto key = window();
        const Receipt carried{"prior", candidate("carried", 1500, Kind::Prefix),
                              Delivery::Accepted};
        QVERIFY(journal.initializeVerifiedWindow(key, {carried}));
        QVERIFY(journal.initializeVerifiedWindow(key, {carried}));
        auto invalid = carried;
        invalid.candidate.digest = "different";
        QVERIFY(!journal.initializeVerifiedWindow(key, {invalid}));
        const auto edge = reading(key);
        QCOMPARE(journal.reserve(key, "turn", edge, {candidate("too-large", 101)})->items.size(),
                 0);
        QCOMPARE(journal.reserve(key, "turn", edge, {candidate("last", 100)})->items.size(), 1);
        QCOMPARE(charged(*journal.read(key)), 1600);

        const auto files = QDir(dir.path()).entryList({"*.json"}, QDir::Files);
        QCOMPARE(files.size(), 1);
        QFile file(QDir(dir.path()).filePath(files.first()));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write("{"), 1);
        file.close();
        QVERIFY(!journal.initializeVerifiedWindow(key));
        QVERIFY(!journal.read(key));
        QVERIFY(!journal.reserve(key, "turn", edge, {candidate("later", 1)}));
    }
};

QTEST_GUILESS_MAIN(OptionalContextJournalTest)
#include "OptionalContextJournalTest.moc"
