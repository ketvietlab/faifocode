#include "app/MachineSearchMatcher.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QThreadPool>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <optional>

using namespace faifocode;

namespace {

constexpr int patience = 20'000;

QJsonObject openFile(const QString& path) { return {{"path", path}, {"open", true}}; }

QJsonObject foundOnMachine(const QString& path, const int line, const bool more = false) {
    // Appended: older compilers read QJsonArray{QJsonArray{...}} as a copy of the inner array.
    QJsonArray matches;
    matches.append(QJsonArray{line, 0, 6, "needle"});
    QJsonObject item{{"path", path}, {"matches", matches}};
    if (more)
        item.insert("more", true);
    return item;
}

struct Results final {
    QList<WorkspaceSearchFileResult> files;
    std::optional<WorkspaceSearchSummary> summary;
    MachineSearch::Outcome outcome;

    [[nodiscard]] QStringList names() const {
        QStringList names;
        for (const auto& file : files)
            names.append(file.relativePath);
        return names;
    }
};

void start(MachineSearchMatcher& matcher, Results& results, const QString& pattern,
           const QHash<QString, QString>& openFiles, const int maximumMatches = 10'000) {
    matcher.start(
        {.root = "/machine/repo",
         .expression = QRegularExpression(pattern),
         .openFiles = openFiles,
         .maximumMatches = maximumMatches},
        [&results](const auto& file) { results.files.append(file); },
        [&results](const auto& summary, const auto& outcome) {
            results.summary = summary;
            results.outcome = outcome;
        });
}

// Each line takes the expression many steps before it gives up.
const QString slowPattern = QStringLiteral("needle|(?:a+)+$");
QString slowText() { return (QString(64, 'a') + "b\n").repeated(20'000); }

} // namespace

// ADR 0144 phase 3: the pages of a machine's search, and the tabs searched here.
class MachineSearchMatcherTest final : public QObject {
    Q_OBJECT

  private slots:
    void keepsTheOrderOfPagesAndFiles() {
        MachineSearchMatcher matcher;
        Results results;
        start(matcher, results, "needle", {{"b.txt", "one\nneedle needle\n"}, {"none.txt", "x"}});
        matcher.add({foundOnMachine("a.txt", 1, true)});
        matcher.add({foundOnMachine("a.txt", 2), openFile("b.txt"), openFile("none.txt")});
        matcher.add({foundOnMachine("c.txt", 1)});
        QVERIFY(!results.summary);
        matcher.end({"lost", true, false});
        QTRY_VERIFY_WITH_TIMEOUT(results.summary.has_value(), patience);
        QCOMPARE(results.names(), QStringList({"a.txt", "b.txt", "c.txt"}));
        QCOMPARE(results.files.at(0).path, QString("/machine/repo/a.txt"));
        QCOMPARE(results.files.at(0).matches.size(), 2);
        QCOMPARE(results.files.at(1).matches.at(1).column, 7);
        QCOMPARE(results.summary->fileCount, 3);
        QCOMPARE(results.summary->matchCount, 5);
        QVERIFY(!results.summary->truncated);
        QCOMPARE(results.outcome.error, QString("lost"));
    }

    void aTabPastTheLimitIsIncomplete_data() {
        QTest::addColumn<int>("matches");
        QTest::addColumn<bool>("truncated");
        QTest::newRow("at the limit") << 10'000 << false;
        QTest::newRow("one more") << 10'001 << true;
    }

    void aTabPastTheLimitIsIncomplete() {
        QFETCH(const int, matches);
        QFETCH(const bool, truncated);
        MachineSearchMatcher matcher;
        Results results;
        start(matcher, results, "needle", {{"tab.txt", QString("needle\n").repeated(matches)}});
        matcher.add({openFile("tab.txt")});
        matcher.end({});
        QTRY_VERIFY_WITH_TIMEOUT(results.summary.has_value(), patience);
        QCOMPARE(results.summary->matchCount, 10'000);
        QCOMPARE(results.files.at(0).matches.size(), 10'000);
        QCOMPARE(results.summary->truncated, truncated);
    }

    void aSlowExpressionLeavesTheThreadFree() {
        MachineSearchMatcher matcher;
        Results results;
        start(matcher, results, slowPattern, {{"slow.txt", slowText()}});
        QElapsedTimer clock;
        qint64 longest = 0;
        QTimer ticks;
        connect(&ticks, &QTimer::timeout, this,
                [&] { longest = std::max(longest, clock.restart()); });
        clock.start();
        ticks.start(10);
        matcher.add({foundOnMachine("a.txt", 1)});
        matcher.add({openFile("slow.txt")});
        matcher.end({});
        QTRY_COMPARE_WITH_TIMEOUT(results.files.size(), 1, patience);
        QTest::qWait(1'000);
        QVERIFY2(!results.summary, "The expression is not slow enough to test with.");
        QVERIFY2(longest < 500, qPrintable(QString::number(longest)));

        // Cancelling does not wait for the line being searched, and nothing arrives afterwards.
        QElapsedTimer cancelling;
        cancelling.start();
        matcher.cancel();
        QVERIFY2(cancelling.elapsed() < 100, qPrintable(QString::number(cancelling.elapsed())));
        // The worker stops too, long before it has read the whole tab.
        QVERIFY(QThreadPool::globalInstance()->waitForDone(patience));
        QCoreApplication::processEvents();
        QCOMPARE(results.files.size(), 1);
        QVERIFY(!results.summary);

        // The next search has its own results.
        Results next;
        start(matcher, next, "needle", {{"tab.txt", "needle"}});
        matcher.add({openFile("tab.txt")});
        matcher.end({});
        QTRY_VERIFY_WITH_TIMEOUT(next.summary.has_value(), patience);
        QCOMPARE(next.names(), QStringList{"tab.txt"});
        QCOMPARE(results.files.size(), 1);
    }

    void aLostMachineStopsTheTabBeingSearched_data() {
        QTest::addColumn<bool>("lastPageArrived");
        QTest::newRow("after the last page") << true;
        QTest::newRow("between pages") << false;
    }

    void aLostMachineStopsTheTabBeingSearched() {
        QFETCH(const bool, lastPageArrived);
        MachineSearchMatcher matcher;
        Results results;
        start(matcher, results, slowPattern, {{"slow.txt", slowText()}});
        matcher.add({foundOnMachine("a.txt", 1)});
        matcher.add({openFile("slow.txt")});
        matcher.add({foundOnMachine("waiting.txt", 1)});
        if (lastPageArrived)
            matcher.end({});
        QTRY_COMPARE_WITH_TIMEOUT(results.files.size(), 1, patience);
        QVERIFY2(!results.summary, "The expression is not slow enough to test with.");

        // It ends at once, as incomplete results, and nothing arrives afterwards.
        QElapsedTimer aborting;
        aborting.start();
        matcher.abort("lost");
        QVERIFY2(aborting.elapsed() < 100, qPrintable(QString::number(aborting.elapsed())));
        QVERIFY(results.summary.has_value());
        QCOMPARE(results.outcome.error, QString("lost"));
        QVERIFY(results.summary->truncated);
        QCOMPARE(results.summary->fileCount, 1);
        QCOMPARE(results.summary->matchCount, 1);
        results.summary.reset();
        matcher.end({});
        matcher.abort("again");
        QVERIFY(QThreadPool::globalInstance()->waitForDone(patience));
        QCoreApplication::processEvents();
        QCOMPARE(results.names(), QStringList{"a.txt"});
        QVERIFY(!results.summary);
    }

    void survivesBeingDeletedWhileItSearches() {
        Results results;
        {
            MachineSearchMatcher matcher;
            start(matcher, results, slowPattern, {{"slow.txt", slowText()}});
            matcher.add({openFile("slow.txt")});
        }
        QVERIFY(QThreadPool::globalInstance()->waitForDone(patience));
        QCoreApplication::processEvents();
        QVERIFY(results.files.isEmpty() && !results.summary);
    }
};

QTEST_GUILESS_MAIN(MachineSearchMatcherTest)
#include "MachineSearchMatcherTest.moc"
