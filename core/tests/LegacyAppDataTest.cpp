#include "core/LegacyAppData.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

bool writeFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void removePath(const QString& path) {
    const QFileInfo info(path);
    if (info.isSymLink())
        QFile::remove(path);
    else if (info.exists())
        QDir(path).removeRecursively();
}

} // namespace

class LegacyAppDataTest final : public QObject {
    Q_OBJECT

    QTemporaryDir settingsDirectory_;
    QString current_;
    QString legacy_;

    void clean() {
        removePath(current_);
        removePath(legacy_);
    }

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(settingsDirectory_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory_.path());
        legacy_ = faifocode::legacyProductDataDirectory();
        current_ = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
                       .filePath("Ketsuite/FaifoCode");
        QVERIFY(legacy_.endsWith("/Ketsuite/KetPlus"));
    }
    void init() { clean(); }
    void cleanupTestCase() { clean(); }

    void theNewDirectoryIsUsedUnlessOnlyTheOldOneExists() {
        QCOMPARE(faifocode::productDataDirectory(), current_);
        QVERIFY(QDir().mkpath(legacy_));
        QCOMPARE(faifocode::productDataDirectory(), legacy_);
        QVERIFY(QDir().mkpath(current_));
        QCOMPARE(faifocode::productDataDirectory(), current_);
    }

    void theOldDirectoryMovesWhenNoDaemonHoldsIt() {
        QVERIFY(writeFile(QDir(legacy_).filePath("ssh/machines.json"), "machines"));
        const QString lock = QDir(legacy_).filePath("daemon/journal.sqlite3.lock");

        QVERIFY(faifocode::moveLegacyProductDataDirectory(lock));

        QCOMPARE(faifocode::productDataDirectory(), current_);
        QCOMPARE(readFile(QDir(current_).filePath("ssh/machines.json")), QByteArray("machines"));
        QVERIFY(!QFileInfo::exists(QDir(current_).filePath("daemon/journal.sqlite3.lock")));
#if !defined(Q_OS_WIN)
        // A path read before the move still reaches the data.
        QVERIFY(QFileInfo(legacy_).isSymLink());
        QCOMPARE(readFile(QDir(legacy_).filePath("ssh/machines.json")), QByteArray("machines"));
#endif
        // Moved once; another start leaves it.
        QVERIFY(faifocode::moveLegacyProductDataDirectory(lock));
    }

    void aRunningDaemonDefersTheMove() {
        QVERIFY(QDir().mkpath(QDir(legacy_).filePath("daemon")));
        QLockFile running(QDir(legacy_).filePath("daemon/journal.sqlite3.lock"));
        QVERIFY(running.tryLock(0));

        QVERIFY(!faifocode::moveLegacyProductDataDirectory(
            QDir(legacy_).filePath("daemon/journal.sqlite3.lock")));

        QCOMPARE(faifocode::productDataDirectory(), legacy_);
        QVERIFY(!QFileInfo::exists(current_));
        running.unlock();
    }

    void applicationSettingsAndDataMoveToTheNewNames() {
        QCoreApplication::setOrganizationName("LegacyAppDataOld");
        QCoreApplication::setApplicationName("Old App");
        const QString oldData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        removePath(oldData);
        QVERIFY(writeFile(QDir(oldData).filePath("backups/tab-1"), "unsaved"));
        {
            QSettings old;
            old.clear();
            old.setValue("theme/name", "dark");
            old.setValue("session/tabs",
                         QVariantList{QVariantMap{{"path", "/tmp/a.txt"},
                                                  {"backup", oldData + "/backups/tab-1"}}});
        }

        QCoreApplication::setOrganizationName("LegacyAppDataNew");
        QCoreApplication::setApplicationName("New App");
        const QString newData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        removePath(newData);
        QSettings().clear();

        faifocode::importLegacyApplicationData("LegacyAppDataOld", "Old App");

        QSettings settings;
        QCOMPARE(settings.value("theme/name").toString(), QStringLiteral("dark"));
        const auto tab = settings.value("session/tabs").toList().value(0).toMap();
        QCOMPARE(tab.value("path").toString(), QStringLiteral("/tmp/a.txt"));
        QCOMPARE(tab.value("backup").toString(), newData + "/backups/tab-1");
        QCOMPARE(readFile(newData + "/backups/tab-1"), QByteArray("unsaved"));
        // The old store stays for a downgrade.
        QCOMPARE(
            QSettings(QSettings::IniFormat, QSettings::UserScope, "LegacyAppDataOld", "Old App")
                .value("theme/name")
                .toString(),
            QStringLiteral("dark"));
        QCOMPARE(QCoreApplication::organizationName(), QStringLiteral("LegacyAppDataNew"));
        QCOMPARE(QCoreApplication::applicationName(), QStringLiteral("New App"));

        // Settings saved under the new names are never replaced.
        settings.setValue("theme/name", "light");
        settings.sync();
        faifocode::importLegacyApplicationData("LegacyAppDataOld", "Old App");
        QCOMPARE(QSettings().value("theme/name").toString(), QStringLiteral("light"));

        removePath(newData);
        removePath(oldData);
    }
};

QTEST_GUILESS_MAIN(LegacyAppDataTest)
#include "LegacyAppDataTest.moc"
