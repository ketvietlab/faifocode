#include "FileEventHealth.h"

#include <QTemporaryDir>

using namespace faifocode::test;

Q_DECLARE_METATYPE(FileEventDelays)

// The check MachineEndToEndTest makes before it waits for watched changes, on made-up delays.
class FileEventHealthTest final : public QObject {
    Q_OBJECT

  private slots:
    void judgesDelays_data() {
        QTest::addColumn<FileEventDelays>("delays");
        QTest::addColumn<bool>("late");
        QTest::newRow("fast") << FileEventDelays{12, 40, 63, 9, 11, 13, fileEventLimitMs, 10}
                              << false;
        QTest::newRow("slow once") << FileEventDelays{80, 240, 1'648} << true;
        QTest::newRow("no report") << FileEventDelays{348, std::nullopt} << true;
        QTest::newRow("not measured") << FileEventDelays{} << false;
    }
    void judgesDelays() {
        QFETCH(const FileEventDelays, delays);
        QFETCH(const bool, late);
        QCOMPARE(!lateFileEvents(delays).isEmpty(), late);
    }

    void namesEveryMeasurement() {
        const auto reason = lateFileEvents({80, 1'648, std::nullopt});
        QVERIFY2(reason.contains("80 ms, 1648 ms, none in 5000 ms"), qPrintable(reason));
        QVERIFY2(reason.contains("fseventsd"), qPrintable(reason));
    }

    // The delays themselves depend on the computer, so only their number is checked.
    void timesNewFiles() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QCOMPARE(measureFileEvents(directory.path()).size(), fileEventSamples);
    }

    void measuresNothingWithoutAFolder() {
        QVERIFY(measureFileEvents("/nonexistent/file-events").isEmpty());
    }
};

QTEST_GUILESS_MAIN(FileEventHealthTest)
#include "FileEventHealthTest.moc"
