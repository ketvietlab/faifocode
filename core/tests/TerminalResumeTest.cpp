// Resume (#613): FaifoTerm's windows, their text and their files from one run to the next.
#include "terminal_app/resume/TerminalResume.h"
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/resume/ResumeFiles.h"
#include "terminal_app/resume/ResumeSettings.h"
#include "terminal_app/settings/ProfilesWindow.h"

#include "FaifoButton.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace faifocode {
namespace {

const QString dividerStart = QStringLiteral("──── Session restored");

TerminalSession* sessionOf(const TerminalTab* pane) { return pane->findChild<TerminalSession*>(); }

QStringList linesOf(const TerminalTab* pane) {
    QStringList lines;
    const TerminalSession* session = sessionOf(pane);
    for (int row = 0; row < session->contentLineCount(); ++row)
        lines.append(session->lineText(row));
    return lines;
}

qsizetype dividerRow(const TerminalTab* pane) {
    const QStringList lines = linesOf(pane);
    for (qsizetype row = 0; row < lines.size(); ++row)
        if (lines.at(row).startsWith(dividerStart))
            return row;
    return -1;
}

bool allRun(const TerminalWindow* window) {
    const QList<TerminalTab*> panes = window->panes();
    return std::all_of(panes.begin(), panes.end(),
                       [](const TerminalTab* pane) { return pane->isRunning(); });
}

// Refuses to close its window, as a question about running programs would.
class KeepsOpen final : public QObject {
  public:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Close)
            return QObject::eventFilter(watched, event);
        event->ignore();
        return true;
    }
};

// The app asks its windows to close in no fixed order. This one lets the terminals go first.
class RefusesLast final : public QWidget {
  protected:
    void closeEvent(QCloseEvent* event) override {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (qobject_cast<TerminalWindow*>(window) != nullptr)
                window->close();
        event->ignore();
    }
};

} // namespace

class TerminalResumeTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalResumeTest"));
        QApplication::setQuitOnLastWindowClosed(false);
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void init() {
        parent_ = std::make_unique<QTemporaryDir>();
        QVERIFY(parent_->isValid());
        folder_ = parent_->filePath(QStringLiteral("resume"));
        groups_ = std::make_unique<WindowGroupStore>(
            parent_->filePath(QStringLiteral("window-groups.json")));
    }

    void cleanup() {
        crash();
        groups_.reset();
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    void bringsBackWhatWasOpen() {
        const QString server = TerminalProfileStore::shared().add();
        const QString api = makeFolder(QStringLiteral("api"));
        launch();
        TerminalWindow* first = only();
        first->setGeometry(40, 50, 600, 400);
        TerminalWindow* second = windows_->open(api);
        second->setGeometry(90, 100, 700, 420);
        second->setCustomTitle(QStringLiteral("On call"));
        second->addTab(api, {}, server);
        QVERIFY(second->currentPanes()->split(Qt::Horizontal) != nullptr);
        second->currentPanes()->setTitleSettings(
            {QStringLiteral("Servers"), TerminalTitlePart::WorkingFolder});
        QTRY_VERIFY(allRun(first) && allRun(second));
        const QList<TerminalTab*> before = second->panes();
        QCOMPARE(before.size(), 3);
        for (qsizetype index = 0; index < before.size(); ++index)
            print(before.at(index), "\r\noutput of " + QByteArray::number(index) + "\r\n");
        TerminalSession* marked = sessionOf(before.at(2));
        const qint64 line = marked->lineAt(rowOf(before.at(2), QStringLiteral("output of 2")));
        marked->marks().add(
            {line, TerminalMarkKind::Bookmark, TerminalMarkOrigin::User, QStringLiteral("here")});
        marked->marks().add({line, TerminalMarkKind::Mark, TerminalMarkOrigin::User, {}});
        quit();

        launch();
        QCOMPARE(windows_->windows().size(), 2);
        QCOMPARE(windows_->windows().at(0)->geometry(), QRect(40, 50, 600, 400));
        second = windows_->windows().at(1);
        QCOMPARE(second->geometry(), QRect(90, 100, 700, 420));
        QCOMPARE(second->customTitle(), QStringLiteral("On call"));
        QCOMPARE(second->currentPanes()->titleSettings().customTitle, QStringLiteral("Servers"));
        QTRY_VERIFY(allRun(windows_->windows().at(0)) && allRun(second));
        const QList<TerminalTab*> after = second->panes();
        QCOMPARE(after.size(), 3);
        QCOMPARE(after.at(1)->profileId(), server);
        QCOMPARE(after.at(2)->workingDirectory(), api);
        for (qsizetype index = 0; index < after.size(); ++index) {
            const int row = rowOf(after.at(index), QStringLiteral("output of %1").arg(index));
            QVERIFY2(row >= 0, qPrintable(linesOf(after.at(index)).join(QLatin1Char('\n'))));
            QVERIFY(dividerRow(after.at(index)) > row);
        }
        const QList<TerminalMark>& marks = sessionOf(after.at(2))->marks().all();
        QCOMPARE(marks.size(), 2);
        for (const TerminalMark& mark : marks)
            QCOMPARE(linesOf(after.at(2)).at(sessionOf(after.at(2))->rowOfLine(mark.line)),
                     QStringLiteral("output of 2"));
        // The new shell runs below it, in the folder.
        sessionOf(after.at(2))->sendBytes("echo in $(basename \"$PWD\")\r");
        QTRY_VERIFY(rowOf(after.at(2), QStringLiteral("in api")) > dividerRow(after.at(2)));
    }

    // A tab that was never in front must not wrap its text at the width of a new terminal.
    void sizesTabsBehindOthersFirst() {
        launch();
        TerminalWindow* window = only();
        window->resize(1300, 500);
        window->addTab({});
        window->addTab({});
        QTRY_VERIFY(allRun(window));
        const QByteArray wide(120, 'w');
        for (TerminalTab* pane : window->panes())
            print(pane, "\r\n" + wide + "\r\n");
        QVERIFY(rowOf(window->panes().at(0), QString::fromLatin1(wide)) >= 0);
        quit();
        launch();
        QTRY_VERIFY(allRun(only()));
        QCOMPARE(only()->findChild<QTabWidget*>()->currentIndex(), 2);
        // The screen here is smaller, so the line wraps, and in every tab where the shown one ends.
        const auto wrapsAt = [](const TerminalTab* pane) {
            const QStringList lines = linesOf(pane);
            const auto line = std::ranges::find_if(
                lines, [](const QString& text) { return text.startsWith(QStringLiteral("www")); });
            return line == lines.end() ? qsizetype{-1} : line->size();
        };
        const qsizetype shown = wrapsAt(only()->currentTab());
        QVERIFY2(shown > 80 && shown < wide.size(), qPrintable(QString::number(shown)));
        for (const TerminalTab* pane : only()->panes())
            QCOMPARE(wrapsAt(pane), shown);
    }

    void restoredCommandsAreText() {
        launch();
        print(startedPane(), "\x1b]133;A\x07$ \x1b]133;B\x07make\r\n\x1b]133;C\x07"
                             "built\r\n"
                             "\x1b]133;D;0\x07");
        quit();
        startApp();
        int finished = 0;
        connect(windows_.get(), &TerminalWindows::opened, this, [&](TerminalWindow* window) {
            for (TerminalTab* pane : window->panes())
                connect(pane, &TerminalTab::commandFinished, this, [&finished] { ++finished; });
        });
        resume_->openAtLaunch();
        const TerminalTab* pane = startedPane();
        QVERIFY(rowOf(pane, QStringLiteral("built")) >= 0);
        QVERIFY(sessionOf(pane)->commands().isEmpty());
        QCOMPARE(finished, 0);
    }

    void outputNeverCausesAWrite() {
        launch();
        TerminalTab* pane = startedPane();
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(layoutPath()), 6000);
        QVERIFY(texts().isEmpty());
        QVERIFY(QFile::remove(layoutPath()));
        sessionOf(pane)->sendBytes("echo written\r");
        QTRY_VERIFY(rowOf(pane, QStringLiteral("written")) >= 0);
        QTest::qWait(TerminalResume::arrangementDelayMs + 1000);
        QVERIFY(!QFile::exists(layoutPath()));
        QVERIFY(texts().isEmpty());
        // Opening a tab does, a little later.
        only()->addTab({});
        QTest::qWait(500);
        QVERIFY(!QFile::exists(layoutPath()));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(layoutPath()), 6000);
    }

    void snapshotsWhatChanged() {
        launch();
        only()->addTab({});
        QTRY_VERIFY(allRun(only()));
        const QList<TerminalTab*> panes = only()->panes();
        print(panes.at(0), "\r\nfirst\r\n");
        print(panes.at(1), "\r\nsecond\r\n");
        settle();
        snapshot();
        QCOMPARE(texts().size(), 2);
        // Only the terminal that has something new is written again.
        for (const QString& name : texts())
            overwrite(name, "{}");
        print(panes.at(1), "\r\nmore\r\n");
        snapshot();
        QCOMPARE(texts().size(), 2);
        QCOMPARE(std::ranges::count_if(
                     texts(), [this](const QString& name) { return contentOf(name) == "{}"; }),
                 1);

        // The app crashes, and the next one shows the snapshot.
        crash();
        launch();
        QTRY_VERIFY(allRun(only()));
        QVERIFY(rowOf(only()->panes().at(1), QStringLiteral("more")) >= 0);
        QCOMPARE(dividerRow(only()->panes().at(0)), -1);
    }

    // Such as by another FaifoTerm, where Resume was turned off and on again.
    void writesAgainWhatWasDeleted() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        settle();
        snapshot();
        QCOMPARE(texts().size(), 1);
        QVERIFY(QDir(folder_).removeRecursively());
        snapshot();
        QCOMPARE(texts().size(), 1);
        QCOMPARE(savedWindows(), 1);
        QVERIFY(QDir(folder_).removeRecursively());
        quit();
        QCOMPARE(texts().size(), 1);
        launch();
        QVERIFY(dividerRow(startedPane()) > 0);
    }

    void windowGroupsDoNotNameTheText() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        quit();
        const auto namesText = [](const QByteArray& json) { return json.contains("\"session\""); };
        // An open window does not give the name away, but the arrangement Resume saved has it.
        const TerminalArrangement named = TerminalArrangement::fromJson(layout());
        QVERIFY(namesText(QJsonDocument(named.toJson()).toJson()));
        QCOMPARE(groups_->save(QStringLiteral("Work"), named, false), QString());
        const QString file = QStringLiteral("../window-groups.json");
        const QByteArray saved = contentOf(file);
        QVERIFY(saved.contains("Work"));
        QVERIFY(!namesText(saved));
        // An edited file is copied before the next change.
        QJsonObject edited = QJsonDocument::fromJson(saved).object();
        edited.insert(QStringLiteral("extra"), 1);
        overwrite(file, QJsonDocument(edited).toJson());
        QCOMPARE(groups_->save(QStringLiteral("Work"), named, false), QString());
        const QByteArray copy = contentOf(file + QStringLiteral(".backup"));
        QVERIFY(copy.contains("extra"));
        QVERIFY(!namesText(copy));
        QVERIFY(!namesText(contentOf(file)));
    }

    void aLastWindowThatIsClosedStaysClosed() {
        launch();
        TerminalWindow* other = windows_->open();
        QTRY_VERIFY(allRun(other) && allRun(windows_->windows().constFirst()));
        for (TerminalWindow* window : windows_->windows())
            print(window->currentTab(), "\r\ntext\r\n");
        snapshot();
        QCOMPARE(texts().size(), 2);
        other->close();
        QCOMPARE(texts().size(), 1);
        only()->close();
        QVERIFY(!QDir(folder_).exists());
        quit();
        launch();
        QCOMPARE(windows_->windows().size(), 1);
        QCOMPARE(dividerRow(startedPane()), -1);
    }

    void deletesTheTextWithTheScrollback_data() {
        QTest::addColumn<QString>("way");
        for (const char* way : {"menu", "output", "restart", "close", "profile"})
            QTest::newRow(way) << QString::fromLatin1(way);
    }

    void deletesTheTextWithTheScrollback() {
        QFETCH(QString, way);
        launch();
        only()->addTab({});
        TerminalTab* pane = startedPane();
        print(pane, "\r\nthe secret\r\n");
        settle();
        snapshot();
        const auto holdsSecret = [this] {
            const QStringList names = texts();
            return std::any_of(names.begin(), names.end(), [this](const QString& name) {
                return contentOf(name).contains("the secret");
            });
        };
        QVERIFY(holdsSecret());
        if (way == QStringLiteral("menu")) {
            sessionOf(pane)->clearScrollback();
        } else if (way == QStringLiteral("output")) {
            sessionOf(pane)->sendBytes("printf '\\033[3J'\r");
        } else if (way == QStringLiteral("restart")) {
            QVERIFY(pane->restart());
        } else if (way == QStringLiteral("close")) {
            auto* tabs = only()->findChild<QTabWidget*>();
            emit tabs->tabCloseRequested(tabs->currentIndex());
        } else {
            auto& store = TerminalProfileStore::shared();
            TerminalProfile profile = store.defaultProfile();
            profile.restoreScrollback = false;
            store.update(profile);
        }
        QTRY_VERIFY(!holdsSecret());
        if (way == QStringLiteral("profile")) {
            QVERIFY(texts().isEmpty());
            quit();
            QVERIFY(texts().isEmpty());
            launch();
            QCOMPARE(only()->panes().size(), 2);
            QTRY_VERIFY(allRun(only()));
            QCOMPARE(dividerRow(only()->currentTab()), -1);
        }
    }

    void aDeletedProfileLeavesTheDefaultOne() {
        auto& store = TerminalProfileStore::shared();
        const QString server = store.add();
        startApp();
        windows_->open({}, {}, server);
        resume_->openAtLaunch();
        print(startedPane(), "\r\ntext\r\n");
        quit();
        QCOMPARE(texts().size(), 1);
        TerminalProfile standard = store.defaultProfile();
        standard.restoreScrollback = false;
        store.update(standard);
        QVERIFY(store.remove(server));
        launch();
        QCOMPARE(startedPane()->profileId(), store.defaultId());
        QCOMPARE(dividerRow(startedPane()), -1);
        QVERIFY(texts().isEmpty());
    }

    void turningItOffDeletesEverything() {
        ProfilesWindow settings;
        auto* resume = settings.findChild<QAbstractButton*>(QStringLiteral("resumeCheckbox"));
        QVERIFY(resume != nullptr && resume->isChecked());
        launch();
        print(startedPane(), "\r\ntext\r\n");
        snapshot();
        QCOMPARE(texts().size(), 1);
        resume->click();
        QVERIFY(!ResumeSettings::isOn());
        QVERIFY(!QDir(folder_).exists());
        snapshot();
        quit();
        QVERIFY(!QDir(folder_).exists());
        launch();
        QCOMPARE(dividerRow(startedPane()), -1);
        resume->click();
        print(startedPane(), "\r\ntext\r\n");
        snapshot();
        QCOMPARE(texts().size(), 1);
    }

    // Another FaifoTerm shares the setting but sends no signal.
    void noticesThatItWasTurnedOffElsewhere() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        snapshot();
        QCOMPARE(texts().size(), 1);
        QSettings().setValue(QString::fromLatin1(ResumeSettings::settingsKey), false);
        print(startedPane(), "more\r\n");
        snapshot();
        QVERIFY(!QDir(folder_).exists());
    }

    void quittingSavesBeforeTheWindowsClose() {
        launch();
        TerminalWindow* kept = windows_->open();
        QTRY_VERIFY(allRun(kept) && allRun(windows_->windows().constFirst()));
        for (TerminalWindow* window : windows_->windows())
            print(window->currentTab(), "\r\ntext\r\n");
        auto* app = static_cast<TerminalApplication*>(qApp);
        app->setQuitHandlers([this] { resume_->saveBeforeQuit(); },
                             [this] { resume_->quitCancelled(); });
        const auto reset = qScopeGuard([app] { app->setQuitHandlers({}, {}); });
        KeepsOpen refuses;
        kept->installEventFilter(&refuses);
        QEvent cancelled(QEvent::Quit);
        QCoreApplication::sendEvent(app, &cancelled);
        QVERIFY(!cancelled.isAccepted());
        QVERIFY(kept->isVisible());

        // It goes on saving, without what did close.
        const auto open = windows_->windows().size();
        QCOMPARE(savedWindows(), open);
        QCOMPARE(texts().size(), open);
        print(kept->currentTab(), "later\r\n");
        snapshot();
        QVERIFY(std::ranges::any_of(
            texts(), [this](const QString& name) { return contentOf(name).contains("later"); }));

        kept->removeEventFilter(&refuses);
        QEvent accepted(QEvent::Quit);
        QCoreApplication::sendEvent(app, &accepted);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(windows_->windows().isEmpty());
        QCOMPARE(savedWindows(), open);
        QCOMPARE(texts().size(), open);
    }

    // Another window refused, after all terminals had closed.
    void aCancelledQuitKeepsWhatItSaved() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        auto* app = static_cast<TerminalApplication*>(qApp);
        app->setQuitHandlers([this] { resume_->saveBeforeQuit(); },
                             [this] { resume_->quitCancelled(); });
        const auto reset = qScopeGuard([app] { app->setQuitHandlers({}, {}); });
        const auto cancelQuit = [app] {
            RefusesLast other;
            other.show();
            QEvent event(QEvent::Quit);
            QCoreApplication::sendEvent(app, &event);
            return !event.isAccepted();
        };
        QVERIFY(cancelQuit());
        QVERIFY(windows_->windows().isEmpty());
        snapshot();
        QCOMPARE(savedWindows(), 1);
        QCOMPARE(texts().size(), 1);
        quit();
        launch();
        QVERIFY(dividerRow(startedPane()) > 0);

        // Once the user opened another window, closing it is their choice again.
        QVERIFY(cancelQuit());
        windows_->open()->close();
        QVERIFY(!QDir(folder_).exists());
    }

    void keepsTheRequestedWindowInFront() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        quit();
        saveStartupGroup();
        const QString api = makeFolder(QStringLiteral("api"));
        startApp();
        windows_->openPath(api);
        TerminalWindow* requested = only();
        resume_->openAtLaunch();
        // The saved window and that one, and not the startup group.
        QCOMPARE(windows_->windows().size(), 2);
        QTRY_VERIFY(requested->isActiveWindow());
        QTRY_VERIFY(allRun(windows_->windows().at(1)));
        QVERIFY(dividerRow(windows_->windows().at(1)->currentTab()) > 0);
        QCOMPARE(dividerRow(requested->currentTab()), -1);
    }

    void opensTheStartupGroupWithoutSavedWindows() {
        saveStartupGroup();
        launch();
        QCOMPARE(windows_->windows().size(), 2);
    }

    void asksAfterARestoreThatCrashed_data() {
        QTest::addColumn<bool>("reopen");
        QTest::newRow("reopen") << true;
        QTest::newRow("discard") << false;
    }

    void asksAfterARestoreThatCrashed() {
        QFETCH(bool, reopen);
        launch();
        print(startedPane(), "\r\ntext\r\n");
        quit();
        launch(); // This one ends before it has settled.
        QTRY_VERIFY(allRun(only()));
        crash();

        launch();
        QCOMPARE(dividerRow(startedPane()), -1);
        const QByteArray saved = contentOf(QStringLiteral("windows.json"));
        // Nothing is overwritten until the user has chosen, also by quitting.
        snapshot();
        quit();
        QCOMPARE(contentOf(QStringLiteral("windows.json")), saved);
        QCOMPARE(texts().size(), 1);

        launch();
        QWidget* banner = notice(QStringLiteral("resumeCrashNotice"));
        QVERIFY(banner != nullptr);
        const QString label = reopen ? QStringLiteral("Reopen Windows") : QStringLiteral("Discard");
        for (auto* button : banner->findChildren<QAbstractButton*>())
            if (button->text() == label)
                button->click();
        if (reopen) {
            QCOMPARE(windows_->windows().size(), 2);
            QTRY_VERIFY(allRun(windows_->windows().at(1)));
            QVERIFY(dividerRow(windows_->windows().at(1)->currentTab()) > 0);
        } else {
            QCOMPARE(windows_->windows().size(), 1);
            QVERIFY(texts().isEmpty());
        }
        snapshot();
        QCOMPARE(savedWindows(), windows_->windows().size());
    }

    void skipsDamagedTextsAndSaysSoOnce() {
        launch();
        only()->addTab({});
        only()->addTab({});
        QTRY_VERIFY(allRun(only()));
        const QList<TerminalTab*> panes = only()->panes();
        for (TerminalTab* pane : panes)
            print(pane, "\r\ntext\r\n");
        quit();
        QCOMPARE(texts().size(), 3);
        const QStringList names = texts();
        overwrite(names.at(0), "{");
        overwrite(names.at(1), "");
        launch();
        QTRY_VERIFY(allRun(only()));
        const QList<TerminalTab*> opened = only()->panes();
        QCOMPARE(std::ranges::count_if(
                     opened, [](const TerminalTab* pane) { return dividerRow(pane) > 0; }),
                 1);
        QCOMPARE(only()->findChildren<QWidget*>(QStringLiteral("resumeDamagedNotice")).size(), 1);
        QCOMPARE(texts().size(), 1);
        quit();
        launch();
        QVERIFY(notice(QStringLiteral("resumeDamagedNotice")) == nullptr);
    }

    void opensWithoutADamagedLayout() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        quit();
        overwrite(QStringLiteral("windows.json"), "not json");
        launch();
        QCOMPARE(dividerRow(startedPane()), -1);
        QVERIFY(notice(QStringLiteral("resumeDamagedNotice")) != nullptr);
        QVERIFY(texts().isEmpty());
        quit();
        launch();
        QVERIFY(notice(QStringLiteral("resumeDamagedNotice")) == nullptr);
    }

    void leavesANewerLayoutAlone() {
        const QByteArray newer(R"({"version":99,"windows":"unknown"})");
        QVERIFY(QDir().mkpath(folder_));
        overwrite(QStringLiteral("windows.json"), newer);
        launch();
        QVERIFY(notice(QStringLiteral("resumeNewerNotice")) != nullptr);
        print(startedPane(), "\r\ntext\r\n");
        snapshot();
        quit();
        QCOMPARE(contentOf(QStringLiteral("windows.json")), newer);
        QVERIFY(texts().isEmpty());
        launch();
        ResumeSettings::shared().setOn(false);
        QVERIFY(!QDir(folder_).exists());
    }

    void onlyOneProcessSaves() {
        launch();
        print(startedPane(), "\r\ntext\r\n");
        snapshot();
        const QByteArray saved = contentOf(QStringLiteral("windows.json"));
        WindowGroupStore groups(parent_->filePath(QStringLiteral("other-groups.json")));
        TerminalWindows windows(groups, nullptr);
        TerminalResume second(windows, folder_);
        second.openAtLaunch();
        QCOMPARE(windows.windows().size(), 1);
        TerminalWindow* window = windows.windows().constFirst();
        QTRY_VERIFY(allRun(window));
        QCOMPARE(dividerRow(window->currentTab()), -1);
        second.takeSnapshot();
        second.saveBeforeQuit();
        window->close();
        QCOMPARE(contentOf(QStringLiteral("windows.json")), saved);
        QCOMPARE(texts().size(), 1);
    }

    void keepsTheOldTextWhenTheDiskIsFull() {
        launch();
        TerminalTab* pane = startedPane();
        print(pane, "\r\nold\r\n");
        settle();
        snapshot();
        const QByteArray old = contentOf(texts().constFirst());
        // A file in the folder's place makes every write fail.
        const QString aside = folder_ + QStringLiteral(".aside");
        QVERIFY(QDir().rename(folder_, aside));
        QFile blocker(folder_);
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        print(pane, "new\r\n");
        snapshot();
        snapshot();
        QCOMPARE(only()->findChildren<QWidget*>(QStringLiteral("resumeWriteNotice")).size(), 1);
        QVERIFY(blocker.remove());
        QVERIFY(QDir().rename(aside, folder_));
        QCOMPARE(contentOf(texts().constFirst()), old);
        snapshot(); // Tries again.
        QVERIFY(contentOf(texts().constFirst()).contains("new"));
    }

    // Not a limit: it reports what one turn of the event loop costs with the largest text.
    void timeOfTheLargestText() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile profile = store.defaultProfile();
        profile.scrollbackLines = 50000;
        store.update(profile);
        launch();
        TerminalTab* pane = startedPane();
        QByteArray output;
        for (int index = 0; index < 40000; ++index)
            output += "line " + QByteArray::number(index) + " of a long build with its output\r\n";
        print(pane, output);
        QElapsedTimer clock;
        clock.start();
        resume_->saveBeforeQuit();
        const qint64 elapsed = clock.elapsed();
        const qsizetype size = contentOf(texts().constFirst()).size();
        qInfo("Saved %lld bytes of one terminal in %lld ms", static_cast<long long>(size),
              static_cast<long long>(elapsed));
        QVERIFY(size > ResumeFiles::maximumTextBytes / 2);
        QVERIFY(size <= ResumeFiles::maximumTextBytes + 1024);
        resume_->quitCancelled();
    }

  private:
    void startApp() {
        windows_ = std::make_unique<TerminalWindows>(*groups_, nullptr);
        resume_ = std::make_unique<TerminalResume>(*windows_, folder_);
    }

    void launch() {
        startApp();
        resume_->openAtLaunch();
    }

    void quit() {
        if (resume_)
            resume_->saveBeforeQuit();
        closeAll();
        resume_.reset();
        windows_.reset();
    }

    // Nothing is saved any more, and the lock is free.
    void crash() {
        resume_.reset();
        closeAll();
        windows_.reset();
    }

    static void closeAll() {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (qobject_cast<TerminalWindow*>(window) != nullptr)
                window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void saveStartupGroup() {
        TerminalWindows windows(*groups_, nullptr);
        windows.open(parent_->path());
        windows.open(parent_->path());
        QCOMPARE(groups_->save(QStringLiteral("Work"), windows.arrangement(), true), QString());
        closeAll();
    }

    void snapshot() {
        resume_->takeSnapshot();
        QTest::qWait(200); // One text in each turn, and then the arrangement.
    }

    // Lets the shells print their prompts.
    static void settle() { QTest::qWait(300); }

    [[nodiscard]] TerminalWindow* only() const { return windows_->windows().constFirst(); }

    [[nodiscard]] TerminalTab* startedPane() const {
        TerminalTab* pane = only()->currentTab();
        [&] { QTRY_VERIFY(pane->isRunning()); }();
        return pane;
    }

    static void print(const TerminalTab* pane, const QByteArray& output) {
        sessionOf(pane)->feedOutput(output);
    }

    static int rowOf(const TerminalTab* pane, const QString& text) {
        return static_cast<int>(linesOf(pane).indexOf(text));
    }

    [[nodiscard]] QWidget* notice(const QString& name) const {
        return only()->findChild<QWidget*>(name);
    }

    [[nodiscard]] QString layoutPath() const { return folder_ + QStringLiteral("/windows.json"); }

    [[nodiscard]] QStringList texts() const {
        QStringList names = QDir(folder_).entryList({QStringLiteral("*.json")}, QDir::Files);
        names.removeAll(QStringLiteral("windows.json"));
        return names;
    }

    [[nodiscard]] QByteArray contentOf(const QString& name) const {
        QFile file(folder_ + QLatin1Char('/') + name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    [[nodiscard]] QJsonObject layout() const {
        return QJsonDocument::fromJson(contentOf(QStringLiteral("windows.json"))).object();
    }

    [[nodiscard]] qsizetype savedWindows() const {
        return layout().value(QStringLiteral("windows")).toArray().size();
    }

    void overwrite(const QString& name, const QByteArray& content) const {
        QFile file(folder_ + QLatin1Char('/') + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }

    QString makeFolder(const QString& name) const {
        QDir(parent_->path()).mkpath(name);
        return parent_->filePath(name);
    }

    std::unique_ptr<QTemporaryDir> parent_;
    QString folder_;
    std::unique_ptr<WindowGroupStore> groups_;
    std::unique_ptr<TerminalWindows> windows_;
    std::unique_ptr<TerminalResume> resume_;
};

} // namespace faifocode

int main(int argc, char* argv[]) {
    faifocode::TerminalApplication app(argc, argv);
    faifocode::TerminalResumeTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "TerminalResumeTest.moc"
