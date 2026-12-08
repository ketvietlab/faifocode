#include "core/LegacyEnvironment.h"

#include <QtTest/QtTest>

class LegacyEnvironmentTest final : public QObject {
    Q_OBJECT

  private slots:
    void oldNamesMoveToNewNames() {
        qputenv("KETPLUS_LEGACY_TEST_ONLY", "old");
        qunsetenv("FAIFOCODE_LEGACY_TEST_ONLY");

        faifocode::importLegacyEnvironment();

        QCOMPARE(qgetenv("FAIFOCODE_LEGACY_TEST_ONLY"), QByteArray("old"));
        QVERIFY(!qEnvironmentVariableIsSet("KETPLUS_LEGACY_TEST_ONLY"));
    }

    void aNewNameAlreadySetWins() {
        qputenv("KETPLUS_LEGACY_TEST_BOTH", "old");
        qputenv("FAIFOCODE_LEGACY_TEST_BOTH", "new");

        faifocode::importLegacyEnvironment();

        QCOMPARE(qgetenv("FAIFOCODE_LEGACY_TEST_BOTH"), QByteArray("new"));
        QVERIFY(!qEnvironmentVariableIsSet("KETPLUS_LEGACY_TEST_BOTH"));
    }

    void anEmptyOldValueStaysEmptyButSet() {
        qputenv("KETPLUS_LEGACY_TEST_EMPTY", "");
        qunsetenv("FAIFOCODE_LEGACY_TEST_EMPTY");

        faifocode::importLegacyEnvironment();

        QVERIFY(qEnvironmentVariableIsSet("FAIFOCODE_LEGACY_TEST_EMPTY"));
        QVERIFY(qEnvironmentVariableIsEmpty("FAIFOCODE_LEGACY_TEST_EMPTY"));
    }

    void syntaxLibraryOptionsKeepTheirNames() {
        qputenv("KETPLUS_SYNTAX_LEGACY_TEST", "kept");

        faifocode::importLegacyEnvironment();

        QCOMPARE(qgetenv("KETPLUS_SYNTAX_LEGACY_TEST"), QByteArray("kept"));
        QVERIFY(!qEnvironmentVariableIsSet("FAIFOCODE_SYNTAX_LEGACY_TEST"));
    }
};

QTEST_GUILESS_MAIN(LegacyEnvironmentTest)
#include "LegacyEnvironmentTest.moc"
