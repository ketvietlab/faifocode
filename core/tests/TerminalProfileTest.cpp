#include "terminal/TerminalProfileStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace faifocode {
namespace {

const QString profilesKey = QString::fromLatin1(TerminalProfileStore::settingsKey);
const QString standard = QString::fromLatin1(TerminalProfileStore::standardId);

TerminalProfile fullProfile() {
    TerminalProfile profile;
    profile.id = QStringLiteral("work");
    profile.name = QStringLiteral("Work");
    profile.fontFamily = QStringLiteral("Menlo");
    profile.fontSizePixels = 17;
    profile.lineHeightPixels = 25;
    profile.colorSchemeId = QStringLiteral("solarized");
    profile.colors = {{QStringLiteral("bg"), QStringLiteral("#102030")},
                      {QStringLiteral("ansi9"), QStringLiteral("#ff0000")}};
    profile.cursorShape = TerminalCursorShape::Underline;
    profile.cursorBlink = false;
    profile.scrollbackLines = 1234;
    profile.launch.command = QStringLiteral("npm run dev");
    profile.launch.environment = {QStringLiteral("PORT=8080"), QStringLiteral("EMPTY=")};
    profile.startFolder = TerminalStartFolder::Custom;
    profile.customFolder = QStringLiteral("~/work");
    profile.exitBehavior = TerminalExitBehavior::KeepOnFailure;
    return profile;
}

} // namespace

class TerminalProfileTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeTerminalProfileTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalProfileTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    }

    void init() { QSettings().clear(); }

    void everyFieldSurvivesSaving() {
        const TerminalProfile profile = fullProfile();
        QCOMPARE(TerminalProfile::fromJson(profile.toJson()), profile);
    }

    void missingFieldsTakeTheirDefaults() {
        const TerminalProfile profile =
            TerminalProfile::fromJson({{QStringLiteral("id"), QStringLiteral("a")},
                                       {QStringLiteral("name"), QStringLiteral("A")}});
        TerminalProfile expected;
        expected.id = QStringLiteral("a");
        expected.name = QStringLiteral("A");
        QCOMPARE(profile, expected);
    }

    void damagedFieldsTakeTheirDefaultsOnTheirOwn() {
        QJsonObject json = fullProfile().toJson();
        json[QStringLiteral("name")] = QStringLiteral("  ");
        json[QStringLiteral("fontSizePixels")] = QStringLiteral("large");
        json[QStringLiteral("lineHeightPixels")] = -4;
        json[QStringLiteral("colors")] =
            QJsonObject{{QStringLiteral("bg"), QStringLiteral("red")},
                        {QStringLiteral("nothing"), QStringLiteral("#ffffff")},
                        {QStringLiteral("fg"), QStringLiteral("#ABCDEF")}};
        json[QStringLiteral("cursorShape")] = QStringLiteral("star");
        json[QStringLiteral("cursorBlink")] = QStringLiteral("no");
        json[QStringLiteral("scrollbackLines")] = 2000000000;
        json[QStringLiteral("environment")] = QJsonArray{
            QStringLiteral("GOOD=1"), QStringLiteral("no value"), QStringLiteral("1BAD=2"), 7};
        json[QStringLiteral("startFolder")] = 3;
        json[QStringLiteral("onExit")] = QJsonValue();

        const TerminalProfile profile = TerminalProfile::fromJson(json);
        QCOMPARE(profile.id, QStringLiteral("work"));
        QCOMPARE(profile.name, QStringLiteral("Profile"));
        QCOMPARE(profile.fontFamily, QStringLiteral("Menlo"));
        QCOMPARE(profile.fontSizePixels, 14);
        QCOMPARE(profile.lineHeightPixels, 14); // At least the text's own height.
        QCOMPARE(profile.colors.size(), 1);
        QCOMPARE(profile.colors.value(QStringLiteral("fg")), QStringLiteral("#ABCDEF"));
        QCOMPARE(profile.cursorShape, TerminalCursorShape::Block);
        QVERIFY(profile.cursorBlink);
        QCOMPARE(profile.scrollbackLines, TerminalProfile::maximumScrollbackLines);
        QCOMPARE(profile.launch.command, QStringLiteral("npm run dev"));
        QCOMPARE(profile.launch.environment, QStringList{QStringLiteral("GOOD=1")});
        QCOMPARE(profile.startFolder, TerminalStartFolder::CurrentTab);
        QCOMPARE(profile.exitBehavior, TerminalExitBehavior::Keep);
    }

    void unreadableDataGivesTheStandardProfile_data() {
        QTest::addColumn<QString>("saved");
        QTest::newRow("empty") << QString();
        QTest::newRow("cut off") << QStringLiteral(R"({"version":1,"profiles":[{"id":"a")");
        QTest::newRow("not an object") << QStringLiteral("[1,2]");
        QTest::newRow("no profiles") << QStringLiteral(R"({"profiles":[]})");
        QTest::newRow("entries of the wrong type")
            << QStringLiteral(R"({"profiles":[1,"a",null]})");
    }

    void unreadableDataGivesTheStandardProfile() {
        QFETCH(QString, saved);
        QSettings().setValue(profilesKey, saved);
        const TerminalProfileStore store;
        QCOMPARE(store.profiles().size(), 1);
        QCOMPARE(store.defaultId(), standard);
        QCOMPARE(store.defaultProfile().name, QStringLiteral("Standard"));
    }

    void earlierSettingsBecomeTheStandardProfile() {
        QSettings().setValue(QStringLiteral("terminal/fontFamily"), QStringLiteral("Menlo"));
        // FaifoTerm ignored these two, so taking them now would change how it looks.
        QSettings().setValue(QStringLiteral("terminal/fontSizePixels"), 20);
        QSettings().setValue(QStringLiteral("terminal/lineHeightPixels"), 40);

        TerminalProfileStore store;
        TerminalProfile expected; // The defaults are FaifoTerm's appearance before profiles.
        expected.id = standard;
        expected.name = QStringLiteral("Standard");
        expected.fontFamily = QStringLiteral("Menlo");
        QCOMPARE(store.defaultProfile(), expected);
        QCOMPARE(expected.fontSizePixels, 14);
        QCOMPARE(expected.lineHeightPixels, 22);
        QCOMPARE(expected.scrollbackLines, 5000);
        QCOMPARE(expected.exitBehavior, TerminalExitBehavior::Keep);
        // Reading alone writes nothing; the first change saves the family with the profile.
        QVERIFY(!QSettings().contains(profilesKey));
        store.add();
        QSettings().remove(QStringLiteral("terminal/fontFamily"));
        QCOMPARE(TerminalProfileStore().defaultProfile(), expected);
    }

    void changesAreSavedAndKeepEachProfilesId() {
        TerminalProfileStore store;
        QSignalSpy changed(&store, &TerminalProfileStore::changed);
        const QString first = store.add();
        const QString second = store.add();
        QCOMPARE(store.profile(second).name, QStringLiteral("New profile 2"));
        const QString copy = store.duplicate(first);
        QCOMPARE(store.indexOf(copy), store.indexOf(first) + 1);
        QCOMPARE(store.profile(copy).name, QStringLiteral("New profile copy"));

        TerminalProfile renamed = store.profile(first);
        renamed.name = QStringLiteral("Server");
        renamed.scrollbackLines = 200;
        store.update(renamed);
        store.move(first, 3);
        store.setDefault(first);
        QCOMPARE(changed.count(), 6);
        // Nothing to do, nothing announced.
        store.update(renamed);
        store.move(first, 3);
        store.move(first, 9);
        store.setDefault(QStringLiteral("missing"));
        QCOMPARE(changed.count(), 6);

        const TerminalProfileStore again;
        QCOMPARE(again.profiles(), store.profiles());
        QCOMPARE(again.defaultId(), first);
        QCOMPARE(again.indexOf(first), 3);
        QCOMPARE(again.profile(first).name, QStringLiteral("Server"));
        QCOMPARE(again.indexOf(copy), 1);
    }

    void removedProfilesFallBackToTheDefault() {
        TerminalProfileStore store;
        const QString other = store.add();
        store.setDefault(other);
        QVERIFY(store.remove(other));
        QCOMPARE(store.defaultId(), standard);
        QCOMPARE(store.profile(other).id, standard);
        QVERIFY(!store.remove(standard)); // The last one stays.
        QVERIFY(!store.remove(QStringLiteral("missing")));
        QCOMPARE(store.profiles().size(), 1);
    }

    void missingAndRepeatedIdsAreReplacedTheSameWayEachTime() {
        QSettings().setValue(
            profilesKey,
            QStringLiteral(
                R"({"default":"gone","profiles":[{"id":"a"},{"id":"a"},{"name":"No id"}]})"));
        const TerminalProfileStore store;
        QCOMPARE(store.profiles().size(), 3);
        QCOMPARE(store.defaultId(), QStringLiteral("a"));
        QVERIFY(!store.profiles().at(1).id.isEmpty());
        QVERIFY(store.profiles().at(1).id != QStringLiteral("a"));
        QVERIFY(store.profiles().at(1).id != store.profiles().at(2).id);
        QCOMPARE(TerminalProfileStore().profiles(), store.profiles());
    }

    void startFolderFollowsTheProfile() {
        const QString tab = settings_.path();
        TerminalProfile profile;
        QCOMPARE(profile.directoryFor(tab), tab);
        QCOMPARE(profile.directoryFor({}), QDir::homePath());
        profile.startFolder = TerminalStartFolder::Home;
        QCOMPARE(profile.directoryFor(tab), QDir::homePath());
        profile.startFolder = TerminalStartFolder::Custom;
        profile.customFolder = tab;
        QCOMPARE(profile.directoryFor({}), QDir::cleanPath(tab));
        profile.customFolder = QStringLiteral("~");
        QCOMPARE(profile.directoryFor(tab), QDir::homePath());
        profile.customFolder = tab + QStringLiteral("/gone");
        QCOMPARE(profile.directoryFor(tab), QDir::homePath());
    }

    void exitBehaviorDecidesWhetherTheTabCloses() {
        TerminalProfile profile;
        QVERIFY(!profile.closesAfterExit(0));
        profile.exitBehavior = TerminalExitBehavior::Close;
        QVERIFY(profile.closesAfterExit(0));
        QVERIFY(profile.closesAfterExit(1));
        profile.exitBehavior = TerminalExitBehavior::KeepOnFailure;
        QVERIFY(profile.closesAfterExit(0));
        QVERIFY(!profile.closesAfterExit(130));
    }

  private:
    QTemporaryDir settings_;
};

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::TerminalProfileTest)
#include "TerminalProfileTest.moc"
