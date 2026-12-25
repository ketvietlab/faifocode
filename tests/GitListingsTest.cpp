// The file lists the desktop reads by itself run no program a repository names
// (core/GitInspection.h). core/tests/GitInspectionTest.cpp covers Source Control.
#include "PlantedGit.h"
#include "agent/FileMentions.h"
#include "workspace/AtlasIndex.h"

#include <QtTest>

using faifocode::test::PlantedGit;

class GitListingsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        PlantedGit::isolate();
    }

    void listingFilesRunsNoFileMonitor() {
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("harbor"));
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(planted.plant(root, QStringLiteral("fsmonitor")));
        // The plant works: plain Git runs it.
        PlantedGit::output(root, {"ls-files", "--cached", "--others", "--exclude-standard"});
        QCOMPARE(planted.ran(), QStringList{"fsmonitor"});
        planted.forget();

        QVERIFY(faifocode::file_mentions::listEntries(root).contains(QStringLiteral("edited.txt")));
        QCOMPARE(planted.ran(), QStringList());
        (void)faifocode::AtlasIndex::scan(root);
        QCOMPARE(planted.ran(), QStringList());
    }
};

QTEST_GUILESS_MAIN(GitListingsTest)
#include "GitListingsTest.moc"
