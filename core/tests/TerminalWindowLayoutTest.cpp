// The saved form of FaifoTerm's windows (#612): where they go, the format and the file.
#include "terminal_app/groups/TerminalWindowLayout.h"
#include "terminal_app/groups/WindowGroupStore.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

const TerminalScreen laptop{QStringLiteral("Laptop"), QRect(0, 25, 1440, 875)};
const TerminalScreen desk{QStringLiteral("Desk"), QRect(1440, 25, 2560, 1415)};

TerminalWindowLayout windowAt(const QRect& geometry, const TerminalScreen& screen) {
    TerminalWindowLayout window;
    window.geometry = geometry;
    window.screen = screen;
    window.tabs.append(TerminalTabLayout{
        TerminalPaneTree({QStringLiteral("/tmp"), QStringLiteral("standard")}), {}});
    return window;
}

TerminalArrangement sample() {
    TerminalPaneTree panes({QStringLiteral("/tmp/api"), QStringLiteral("server")});
    const int first = panes.focusedPane();
    const int second = panes.split(first, Qt::Vertical);
    panes.setSpec(second, {QStringLiteral("/tmp/web"), QStringLiteral("standard")});
    panes.setZoomed(true);
    TerminalWindowLayout window = windowAt(QRect(1500, 100, 900, 600), desk);
    window.state = TerminalWindowLayout::State::Maximized;
    window.customTitle = QStringLiteral("On call");
    window.tabs.append(
        TerminalTabLayout{panes,
                          {QStringLiteral("Servers"),
                           TerminalTitlePart::WorkingFolder | TerminalTitlePart::Dimensions}});
    window.currentTab = 1;
    TerminalArrangement arrangement;
    arrangement.windows = {windowAt(QRect(10, 60, 800, 500), laptop), window};
    arrangement.front = 1;
    return arrangement;
}

TerminalArrangement readBack(const QJsonObject& json) {
    return TerminalArrangement::fromJson(
        QJsonDocument::fromJson(QJsonDocument(json).toJson()).object());
}

// A window group file as the first version wrote it. Do not change it: every later version has to
// open it.
const QByteArray versionOne = R"({"version":1,"startup":"g1","groups":[{"id":"g1","name":"Work",
"front":1,"windows":[
{"geometry":{"x":40,"y":80,"width":800,"height":500},
"screen":{"name":"Laptop","x":0,"y":25,"width":1440,"height":875},
"state":"normal","title":"","currentTab":0,"tabs":[{"title":{"custom":"","show":["program"]},
"panes":{"version":1,"focused":0,"zoomed":false,
"root":{"share":1,"directory":"/tmp","profile":"standard"}}}]},
{"geometry":{"x":1500,"y":100,"width":900,"height":600},
"screen":{"name":"Desk","x":1440,"y":25,"width":2560,"height":1415},
"state":"fullScreen","title":"On call","currentTab":1,"tabs":[
{"title":{"custom":"Logs","show":["folder","size"]},"panes":{"version":1,"focused":0,"zoomed":false,
"root":{"share":1,"directory":"/var/log","profile":"standard"}}},
{"title":{"custom":"","show":["program"]},"panes":{"version":1,"focused":1,"zoomed":true,
"root":{"share":1,"split":"down","panes":[
{"share":0.75,"directory":"/tmp/api","profile":"server"},
{"share":0.25,"directory":"/tmp/web","profile":"standard"}]}}}]}]}]})";

} // namespace

class TerminalWindowLayoutTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        folder_ = std::make_unique<QTemporaryDir>();
        QVERIFY(folder_->isValid());
        path_ = folder_->filePath(QStringLiteral("app/window-groups.json"));
    }

    void placesAWindowWhereItWas() {
        const auto window = windowAt(QRect(1500, 100, 900, 600), desk);
        QCOMPARE(placeTerminalWindow(window, {laptop, desk}), window.geometry);
    }

    void followsAScreenThatMoved() {
        const TerminalScreen moved{desk.name, QRect(-2560, -300, 2560, 1415)};
        QCOMPARE(placeTerminalWindow(windowAt(QRect(1500, 100, 900, 600), desk), {laptop, moved}),
                 QRect(-2500, -225, 900, 600));
    }

    void picksTheUnmovedOneOfTwoAlikeScreens() {
        const TerminalScreen twin{desk.name, QRect(4000, 25, 2560, 1415)};
        const auto window = windowAt(QRect(4100, 100, 900, 600), twin);
        QCOMPARE(placeTerminalWindow(window, {laptop, desk, twin}), window.geometry);
        QCOMPARE(placeTerminalWindow(window, {laptop, twin, desk}), window.geometry);
    }

    void keepsEveryWindowOnAVisibleScreen_data() {
        QTest::addColumn<QRect>("geometry");
        QTest::newRow("on a screen that is gone") << QRect(3000, 900, 900, 500);
        QTest::newRow("larger than the screen") << QRect(1440, 25, 2560, 1415);
        QTest::newRow("beyond every screen") << QRect(90000, -90000, 700, 400);
        QTest::newRow("partly outside its screen") << QRect(1200, -200, 700, 400);
        QTest::newRow("no geometry") << QRect();
    }

    void keepsEveryWindowOnAVisibleScreen() {
        QFETCH(QRect, geometry);
        const QMargins frame(0, 28, 0, 0);
        for (const TerminalScreen& saved : {desk, laptop, TerminalScreen{}}) {
            const QRect placed = placeTerminalWindow(windowAt(geometry, saved), {laptop}, frame);
            QVERIFY(placed.isValid());
            QVERIFY(laptop.available.contains(placed.marginsAdded(frame)));
        }
    }

    void readsBackWhatItWrote() {
        const TerminalArrangement before = sample();
        const TerminalArrangement after = readBack(before.toJson());
        QCOMPARE(after.toJson(), readBack(after.toJson()).toJson());
        QCOMPARE(after.front, 1);
        QCOMPARE(after.windows.size(), 2);
        const TerminalWindowLayout& window = after.windows.at(1);
        QCOMPARE(window.geometry, QRect(1500, 100, 900, 600));
        QCOMPARE(window.screen, desk);
        QCOMPARE(window.state, TerminalWindowLayout::State::Maximized);
        QCOMPARE(window.customTitle, QStringLiteral("On call"));
        QCOMPARE(window.currentTab, 1);
        QCOMPARE(window.tabs.at(1).title, before.windows.at(1).tabs.at(1).title);
        const TerminalPaneTree& panes = window.tabs.at(1).panes;
        QCOMPARE(panes.panes().size(), 2);
        QVERIFY(panes.isZoomed());
        QCOMPARE(panes.spec(panes.panes().at(0)).profileId, QStringLiteral("server"));
        QCOMPARE(panes.spec(panes.panes().at(1)).directory, QStringLiteral("/tmp/web"));
        QCOMPARE(after.summary(), QStringLiteral("2 windows, 3 tabs"));
    }

    void leavesOutWhatItCannotRead() {
        QJsonObject json = sample().toJson();
        QJsonArray windows = json.value(QStringLiteral("windows")).toArray();
        QJsonObject last = windows.at(1).toObject();
        QJsonArray tabs = last.value(QStringLiteral("tabs")).toArray();
        tabs.prepend(QStringLiteral("not a tab"));
        last.insert(QStringLiteral("tabs"), tabs);
        last.insert(QStringLiteral("currentTab"), 2);
        last.insert(QStringLiteral("state"), 7);
        last.insert(QStringLiteral("geometry"), QJsonObject{{QStringLiteral("x"), 1e300}});
        last.insert(QStringLiteral("title"), QStringLiteral("a\nb\u202e") + QString(5000, u'c'));
        windows = {QJsonObject(), 3, windows.at(0), last};
        json.insert(QStringLiteral("windows"), windows);
        json.insert(QStringLiteral("front"), 3);

        const TerminalArrangement read = readBack(json);
        QCOMPARE(read.windows.size(), 2);
        QCOMPARE(read.front, 1); // Still the same window and, in it, the same tab.
        QCOMPARE(read.windows.at(1).tabs.size(), 2);
        QCOMPARE(read.windows.at(1).currentTab, 1);
        QCOMPARE(read.windows.at(1).state, TerminalWindowLayout::State::Normal);
        QVERIFY(!read.windows.at(1).geometry.isValid());
        QCOMPARE(read.windows.at(1).customTitle.size(), 120);
        QVERIFY(read.windows.at(1).customTitle.startsWith(QStringLiteral("a bc")));
    }

    void limitsWhatAFileCanOpen() {
        const auto window = windowAt(QRect(0, 0, 600, 400), laptop);
        TerminalArrangement many;
        many.windows = QList<TerminalWindowLayout>(TerminalArrangement::maximumWindows + 5, window);
        QVERIFY(!many.fitsLimits());
        QCOMPARE(readBack(many.toJson()).windows.size(), TerminalArrangement::maximumWindows);

        for (TerminalWindowLayout& item : many.windows)
            item.tabs = QList<TerminalTabLayout>(TerminalArrangement::maximumTabs + 5,
                                                 window.tabs.constFirst());
        const TerminalArrangement read = readBack(many.toJson());
        QCOMPARE(read.windows.constFirst().tabs.size(), TerminalArrangement::maximumTabs);
        QCOMPARE(read.paneCount(), TerminalArrangement::maximumPanes);
        QVERIFY(read.fitsLimits());

        TerminalArrangement odd;
        odd.windows = {window, window};
        odd.windows[0].tabs[0].panes = TerminalPaneTree({QString(5000, u'x'), QString(5000, u'y')});
        odd.windows[1].tabs[0].panes = TerminalPaneTree({QStringLiteral("/tmp") + QChar(0), {}});
        const TerminalArrangement repaired = readBack(odd.toJson());
        for (const TerminalWindowLayout& item : repaired.windows) {
            const TerminalPaneTree& panes = item.tabs.constFirst().panes;
            QVERIFY(panes.spec(panes.focusedPane()).directory.isEmpty());
            QVERIFY(panes.spec(panes.focusedPane()).profileId.size() <= 128);
        }
    }

    // Resume (#613) adds "session" to a pane; a group must neither fail on it nor keep it.
    void ignoresTheSessionOfAPane() {
        QByteArray content = versionOne;
        content.replace(R"("directory":"/var/log")",
                        R"("session":{"scrollback":"secret","marks":[1]},"directory":"/var/log")");
        write(content);
        WindowGroupStore store(path_);
        QCOMPARE(store.groups().size(), 1);
        QCOMPARE(store.groups().constFirst().arrangement.tabCount(), 3);
        QCOMPARE(store.setStartup({}), QString());
        QVERIFY(!read(path_).contains("secret"));
        QVERIFY(!read(path_).contains("session"));
    }

    void opensAFileOfTheFirstVersion() {
        write(versionOne);
        WindowGroupStore store(path_);
        QVERIFY(store.notice().isEmpty());
        QCOMPARE(store.startupId(), QStringLiteral("g1"));
        const WindowGroup* work = store.groupNamed(QStringLiteral(" work "));
        QVERIFY(work != nullptr);
        QCOMPARE(work->arrangement.front, 1);
        const TerminalWindowLayout& window = work->arrangement.windows.at(1);
        QCOMPARE(window.geometry, QRect(1500, 100, 900, 600));
        QCOMPARE(window.screen, desk);
        QCOMPARE(window.state, TerminalWindowLayout::State::FullScreen);
        QCOMPARE(window.customTitle, QStringLiteral("On call"));
        QCOMPARE(window.currentTab, 1);
        QCOMPARE(
            window.tabs.at(0).title,
            (TerminalTitleSettings{QStringLiteral("Logs"), TerminalTitlePart::WorkingFolder |
                                                               TerminalTitlePart::Dimensions}));
        const TerminalPaneTree& panes = window.tabs.at(1).panes;
        QCOMPARE(panes.focusedPane(), panes.panes().at(1));
        QVERIFY(panes.isZoomed());
        QCOMPARE(panes.spec(panes.panes().at(0)),
                 (TerminalPaneSpec{QStringLiteral("/tmp/api"), QStringLiteral("server")}));
    }

    void savesRenamesAndRemoves() {
        WindowGroupStore store(path_);
        QSignalSpy changed(&store, &WindowGroupStore::changed);
        QVERIFY(store.groups().isEmpty());
        QCOMPARE(store.save(QStringLiteral("  Work\n"), sample(), true), QString());
        QCOMPARE(store.save(QStringLiteral("Home"), sample(), false), QString());
        const QString work = store.groupNamed(QStringLiteral("Work"))->id;
        const QString home = store.groupNamed(QStringLiteral("Home"))->id;
        QCOMPARE(store.startupId(), work);

        // The same name replaces the group and keeps its id, so it still opens at startup.
        TerminalArrangement smaller = sample();
        smaller.windows.removeLast();
        smaller.front = 0;
        QCOMPARE(store.save(QStringLiteral("WORK"), smaller, false), QString());
        QCOMPARE(store.groups().size(), 2);
        QCOMPARE(store.group(work)->arrangement.windows.size(), 1);
        QCOMPARE(store.startupId(), work);

        QVERIFY(!store.rename(home, QStringLiteral("work")).isEmpty());
        QVERIFY(!store.rename(home, QStringLiteral(" ")).isEmpty());
        QCOMPARE(store.group(home)->name, QStringLiteral("Home"));
        QCOMPARE(store.rename(home, QStringLiteral("house")), QString());
        QCOMPARE(store.rename(home, QStringLiteral("House")), QString());

        WindowGroupStore again(path_);
        QCOMPARE(again.group(home)->name, QStringLiteral("House"));
        QCOMPARE(again.startupId(), work);
        QCOMPARE(again.remove(work), QString());
        QVERIFY(again.startupId().isEmpty());

        // The other one reads that change before it makes its own.
        QCOMPARE(store.setStartup(home), QString());
        QCOMPARE(store.groups().size(), 1);
        QCOMPARE(changed.size(), 6);
        QVERIFY(!QFile::exists(store.backupPath()));
        QCOMPARE(QFile::permissions(path_) & (QFile::ReadGroup | QFile::ReadOther),
                 QFile::Permissions());
        QCOMPARE(QDir(folder_->filePath(QStringLiteral("app"))).entryList(QDir::Files).size(), 1);
    }

    // A copy made without a reason would take the place of one that had a reason.
    void doesNotCopyAFileItWroteItself() {
        TerminalPaneTree panes({QStringLiteral("/tmp"), QStringLiteral("standard")});
        for (int count = 0; count < 6; ++count)
            panes.split(panes.focusedPane(), Qt::Horizontal);
        TerminalArrangement arrangement = sample();
        arrangement.windows[0].tabs[0].panes = panes;
        WindowGroupStore store(path_);
        for (int count = 0; count < 5; ++count)
            QCOMPARE(store.save(QStringLiteral("Work"), arrangement, count % 2 == 0), QString());
        QCOMPARE(store.setStartup({}), QString());
        QVERIFY(!QFile::exists(store.backupPath()));
    }

    void refusesWhatItCouldNotReadAgain() {
        WindowGroupStore store(path_);
        QVERIFY(!store.save({}, sample(), false).isEmpty());
        QVERIFY(!store.save(QStringLiteral("None"), {}, false).isEmpty());
        TerminalArrangement many = sample();
        while (many.windows.size() <= TerminalArrangement::maximumWindows)
            many.windows.append(many.windows.constFirst());
        QVERIFY(!store.save(QStringLiteral("Many"), many, false).isEmpty());
        QVERIFY(!QFile::exists(path_));
    }

    void keepsACopyOfADamagedFile_data() {
        QTest::addColumn<QByteArray>("content");
        QTest::addColumn<int>("groups");
        QTest::newRow("cut short") << versionOne.left(400) << 0;
        QTest::newRow("empty") << QByteArray() << 0;
        QTest::newRow("binary") << QByteArray(3000, '\xff') << 0;
        QTest::newRow("another kind") << QByteArray("[1,2,3]") << 0;
        QTest::newRow("no version") << QByteArray(R"({"groups":[{"windows":[]}]})") << 0;
        QTest::newRow("odd version") << QByteArray(R"({"version":"x","groups":{}})") << 0;
        QTest::newRow("deep") << QByteArray(R"({"version":1,"groups":)") + QByteArray(5000, '[')
                              << 0;
        QByteArray half = versionOne;
        half.replace(R"("groups":[)", R"("groups":[5,{"id":"g1","name":"Lost","windows":[{}]},)");
        QTest::newRow("some groups damaged") << half << 1;
    }

    void keepsACopyOfADamagedFile() {
        QFETCH(QByteArray, content);
        QFETCH(int, groups);
        write(content);
        WindowGroupStore store(path_);
        QCOMPARE(store.groups().size(), groups);
        QVERIFY(!store.notice().isEmpty());
        QCOMPARE(read(path_), content); // Reading changes nothing.
        QCOMPARE(store.save(QStringLiteral("New"), sample(), false), QString());
        QCOMPARE(read(store.backupPath()), content);
        QVERIFY(store.notice().isEmpty());
        QCOMPARE(WindowGroupStore(path_).groups().size(), groups + 1);
    }

    void repairsIdsAndNames() {
        const QJsonObject group = QJsonDocument::fromJson(versionOne)
                                      .object()
                                      .value(QStringLiteral("groups"))
                                      .toArray()
                                      .at(0)
                                      .toObject();
        QJsonObject nameless = group;
        nameless.remove(QStringLiteral("name"));
        write(QJsonDocument(QJsonObject{{QStringLiteral("version"), 1},
                                        {QStringLiteral("startup"), QStringLiteral("nobody")},
                                        {QStringLiteral("groups"), QJsonArray{group, nameless}}})
                  .toJson());
        const WindowGroupStore store(path_);
        QCOMPARE(store.groups().size(), 2);
        QVERIFY(store.groups().at(0).id != store.groups().at(1).id);
        QCOMPARE(store.groups().at(1).id, WindowGroupStore(path_).groups().at(1).id);
        QVERIFY(!store.groups().at(1).name.isEmpty());
        QVERIFY(store.startupId().isEmpty());
    }

    void leavesANewerFileAlone() {
        const QByteArray newer = R"({"version":2,"layout":"unknown","groups":[]})";
        write(newer);
        WindowGroupStore store(path_);
        QVERIFY(store.groups().isEmpty());
        QCOMPARE(store.save(QStringLiteral("Work"), sample(), true), store.notice());
        QCOMPARE(store.rename(QStringLiteral("g1"), QStringLiteral("x")), store.notice());
        QCOMPARE(store.remove(QStringLiteral("g1")), store.notice());
        QCOMPARE(store.setStartup({}), store.notice());
        QVERIFY(!store.notice().isEmpty());
        QVERIFY(store.groups().isEmpty());
        QCOMPARE(read(path_), newer);
        QVERIFY(!QFile::exists(store.backupPath()));
    }

    void keepsTheOldFileWhenItCannotWrite() {
        write(versionOne);
        const QString directory = QFileInfo(path_).absolutePath();
        QVERIFY(QFile::setPermissions(directory, QFile::ReadOwner | QFile::ExeOwner));
        WindowGroupStore store(path_);
        const QString problem = store.remove(QStringLiteral("g1"));
        QVERIFY(QFile::setPermissions(directory,
                                      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(!problem.isEmpty());
        QCOMPARE(store.groups().size(), 1);
        QCOMPARE(read(path_), versionOne);
    }

  private:
    void write(const QByteArray& content) const {
        QVERIFY(QDir().mkpath(QFileInfo(path_).absolutePath()));
        QFile file(path_);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
    }

    static QByteArray read(const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(no file)");
    }

    std::unique_ptr<QTemporaryDir> folder_;
    QString path_;
};

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::TerminalWindowLayoutTest)
#include "TerminalWindowLayoutTest.moc"
