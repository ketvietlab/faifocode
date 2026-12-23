// AppleScript in FaifoTerm (#616). The scripts are real and run in this process, which carries
// FaifoTerm.sdef like the app: macOS lets a process send Apple events to itself without the
// Automation permission, so nothing here asks for it or depends on it.
#import <Cocoa/Cocoa.h>

#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/resume/TerminalResume.h"
#include "terminal_app/scripting/ScriptingBridge.h"
#include "terminal_app/scripting/TerminalScripting.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QMenu>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>

namespace faifocode {
namespace {

QString textOf(NSAppleEventDescriptor* value) {
    if (value.descriptorType != typeAEList)
        return QString::fromNSString(value.stringValue);
    QStringList items;
    for (NSInteger index = 1; index <= value.numberOfItems; ++index)
        items.append(textOf([value descriptorAtIndex:index]));
    return items.join(QLatin1Char('|'));
}

// Runs the lines in a tell block. The answer as text, lists with | between, or "error <number>:
// <message>".
QString script(const QString& lines) {
    @autoreleasepool {
        const QString source =
            QStringLiteral("using terms from application \"%1\"\ntell current application\n%2\n"
                           "end tell\nend using terms from")
                .arg(QString::fromNSString(NSBundle.mainBundle.bundlePath), lines);
        NSDictionary<NSString*, id>* error = nil;
        NSAppleScript* compiled = [[NSAppleScript alloc] initWithSource:source.toNSString()];
        NSAppleEventDescriptor* answer = [compiled executeAndReturnError:&error];
        if (answer != nil)
            return textOf(answer);
        return QStringLiteral("error %1: %2")
            .arg([error[NSAppleScriptErrorNumber] intValue])
            .arg(QString::fromNSString(error[NSAppleScriptErrorMessage]));
    }
}

TerminalSession* sessionOf(const TerminalTab* pane) { return pane->findChild<TerminalSession*>(); }

QByteArray received(const QSignalSpy& input) {
    QByteArray bytes;
    for (const QList<QVariant>& arguments : input)
        bytes += arguments.constFirst().toByteArray();
    return bytes;
}

bool allRun(const TerminalWindow* window) {
    const QList<TerminalTab*> panes = window->panes();
    return std::all_of(panes.begin(), panes.end(),
                       [](const TerminalTab* pane) { return pane->isRunning(); });
}

// Refuses to close its window, and says when it was asked.
class KeepsOpen final : public QObject {
  public:
    explicit KeepsOpen(std::function<void()> asked) : asked_(std::move(asked)) {}
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Close)
            return QObject::eventFilter(watched, event);
        asked_();
        event->ignore();
        return true;
    }

  private:
    std::function<void()> asked_;
};

} // namespace

class TerminalScriptingTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalScriptingTest"));
        QCoreApplication::setApplicationVersion(QStringLiteral("1.2.3"));
        QApplication::setQuitOnLastWindowClosed(false);
        QSettings().clear();
        [NSApplication sharedApplication];
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void init() {
        folder_ = std::make_unique<QTemporaryDir>(QStringLiteral("/private/tmp/faifoterm-XXXXXX"));
        QVERIFY(folder_->isValid());
        groups_ = std::make_unique<WindowGroupStore>(folder_->filePath(QStringLiteral("g.json")));
        windows_ = std::make_unique<TerminalWindows>(*groups_, nullptr);
        launches_ = 0;
        scripting_ = std::make_unique<TerminalScripting>(*windows_, *groups_, [this] {
            if (launches_++ == 0)
                windows_->openAtLaunch();
        });
        setScriptingTarget(scripting_.get());
    }

    void cleanup() {
        setScriptingTarget(nullptr);
        for (TerminalWindow* window : windows_->windows())
            window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        scripting_.reset();
        windows_.reset();
        groups_.reset();
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    // The sample of the documentation.
    void aScriptOpensATabInAFolderRunsACommandAndReadsItsTitle() {
        QCOMPARE(script(QStringLiteral("set theTab to create tab at folder \"%1\"\n"
                                       "do script \"printf '\\\\033]0;built here\\\\007'; pwd\" in "
                                       "theTab\n"
                                       "return busy of theTab")
                            .arg(folder_->path())),
                 QStringLiteral("true"));
        const QString tab = QStringLiteral("current tab of window 1");
        QTRY_COMPARE_WITH_TIMEOUT(script(QStringLiteral("title of ") + tab),
                                  QStringLiteral("built here"), 15000);
        QTRY_VERIFY(script(QStringLiteral("contents of ") + tab)
                        .contains(QLatin1Char('\n') + folder_->path()));
        QTRY_COMPARE(script(QStringLiteral("busy of ") + tab), QStringLiteral("false"));
        QCOMPARE(script(QStringLiteral("working directory of ") + tab), folder_->path());
        QCOMPARE(script(QStringLiteral("count tabs of window 1")), QStringLiteral("2"));
    }

    void nothingHappensBeforeAScriptCalls() {
        TerminalWindow* window = windows_->open();
        QVERIFY(QTest::qWaitFor([&] { return window->currentTab()->isRunning(); }));
        QCOMPARE(launches_, 0);
        QVERIFY(!window->property("faifoTermScriptId").isValid());
        QCOMPARE(script(QStringLiteral("count windows")), QStringLiteral("1"));
        QVERIFY(launches_ > 0);
    }

    void theFirstCallSeesTheAppAsItOpensAtLaunch() {
        QVERIFY(windows_->windows().isEmpty());
        QCOMPARE(script(QStringLiteral("count windows")), QStringLiteral("1"));
        QCOMPARE(script(QStringLiteral("count tabs of front window")), QStringLiteral("1"));
    }

    void theApplicationNamesItsProfilesAndGroups() {
        TerminalWindow* window = windows_->open();
        QCOMPARE(groups_->save(QStringLiteral("Két"), windows_->arrangement(), false), QString());
        const QString profile = TerminalProfileStore::shared().add();
        const QString name = TerminalProfileStore::shared().profile(profile).name;
        QCOMPARE(script(QStringLiteral("version")), QStringLiteral("1.2.3"));
        QVERIFY(script(QStringLiteral("profile names")).split(QLatin1Char('|')).contains(name));
        QCOMPARE(script(QStringLiteral("window group names")), QStringLiteral("Két"));
        QCOMPARE(script(QStringLiteral("title of window 1")), window->windowTitle());
    }

    void titlesCanBeSet() {
        TerminalWindow* window = windows_->open();
        QCOMPARE(script(QStringLiteral("set custom title of window 1 to \"Máy chủ\"\n"
                                       "set custom title of tab 1 of window 1 to \"nhật ký\"\n"
                                       "return {custom title of window 1, title of window 1, "
                                       "custom title of tab 1 of window 1, title of tab 1 of "
                                       "window 1}")),
                 QStringLiteral("Máy chủ|Máy chủ|nhật ký|nhật ký"));
        QCOMPARE(window->currentPanes()->titleSettings().customTitle, QStringLiteral("nhật ký"));
        QCOMPARE(script(QStringLiteral("set custom title of tab 1 of window 1 to \"\"\n"
                                       "custom title of tab 1 of window 1")),
                 QString());
    }

    void aProfileIsChosenByName() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile profile = store.profile(store.add());
        profile.name = QStringLiteral("Két server");
        store.update(profile);
        QCOMPARE(script(QStringLiteral("set w to create window with profile \"Két server\"\n"
                                       "set t to create tab in w with profile \"két SERVER\"\n"
                                       "return {profile of tab 1 of w, profile of t}")),
                 QStringLiteral("Két server|Két server"));
    }

    void whatDoesNotExistIsAnErrorAndOpensNothing_data() {
        QTest::addColumn<QString>("lines");
        QTest::addColumn<QString>("answer");
        const auto row = [](const char* name, const char* lines, const char* answer) {
            QTest::newRow(name) << QString::fromUtf8(lines) << QString::fromUtf8(answer);
        };
        row("profile", "create window with profile \"none\"",
            "error -1728: There is no profile named “none”.");
        row("profile of a tab", "create tab in window 1 with profile \"none\"",
            "error -1728: There is no profile named “none”.");
        row("folder", "create tab at folder \"/no/such\"",
            "error -43: The folder “/no/such” could not be opened.");
        row("file", "create tab at folder \"/etc/hosts\"",
            "error -43: The folder “/etc/hosts” could not be opened.");
        row("relative folder", "create window at folder \"tmp\"",
            "error -50: “tmp” is not a full path to a folder.");
        row("group", "open window group \"none\"",
            "error -1728: There is no window group named “none”.");
    }

    void whatDoesNotExistIsAnErrorAndOpensNothing() {
        QFETCH(QString, lines);
        QFETCH(QString, answer);
        QCOMPARE(script(QStringLiteral("count windows")), QStringLiteral("1"));
        QVERIFY2(script(lines).endsWith(answer.mid(answer.indexOf(QLatin1Char(':')) + 2)) &&
                     script(lines).startsWith(answer.left(answer.indexOf(QLatin1Char(':')))),
                 qPrintable(script(lines)));
        QCOMPARE(script(QStringLiteral("{count windows, count tabs of window 1}")),
                 QStringLiteral("1|1"));
    }

    void aFolderMayBeAFileReference() {
        QCOMPARE(script(QStringLiteral("set t to create tab at folder (POSIX file \"%1\")\n"
                                       "return working directory of t")
                            .arg(folder_->path())),
                 folder_->path());
        QCOMPARE(script(QStringLiteral("working directory of (create tab at folder \"~\")")),
                 QDir::homePath());
    }

    void aReferenceToWhatWasClosedIsAnError() {
        const QString kept = script(QStringLiteral("set t to create tab\nid of t"));
        QCOMPARE(script(QStringLiteral("set t to tab id %1 of window 1\n"
                                       "close t\n"
                                       "return exists t")
                            .arg(kept)),
                 QStringLiteral("false"));
        const QString gone = QStringLiteral("tab id %1 of window 1").arg(kept);
        for (const QString& lines :
             {QStringLiteral("title of ") + gone, QStringLiteral("do script \"ls\" in ") + gone,
              QStringLiteral("close ") + gone, QStringLiteral("split ") + gone})
            QVERIFY2(script(lines).startsWith(QLatin1String("error -1728:")),
                     qPrintable(script(lines)));
        // The next one does not take its number.
        QVERIFY(script(QStringLiteral("id of (create tab)")).toInt() > kept.toInt());
        QVERIFY(
            script(QStringLiteral("title of window 9")).startsWith(QLatin1String("error -1719:")));
    }

    void aTabKeepsItsReferenceWhenItsPlaceChanges() {
        QCOMPARE(
            script(QStringLiteral("set a to create tab\n"
                                  "set b to create tab\n"
                                  "close tab 1 of window 1\n"
                                  "close a\n"
                                  "return {exists b, (id of b) is (id of tab 1 of window 1)}")),
            QStringLiteral("true|true"));
    }

    void commandsWaitForTheShellAndRunInOrder() {
        const QString file = folder_->filePath(QStringLiteral("out"));
        script(QStringLiteral("set t to do script \"echo one >> '%1'\"\n"
                              "do script \"echo two >> '%1'\n echo three >> '%1'\" in t")
                   .arg(file));
        const auto written = [&] {
            QFile out(file);
            return out.open(QIODevice::ReadOnly) ? out.readAll() : QByteArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(written(), QByteArray("one\ntwo\nthree\n"), 15000);
    }

    void aCommandGoesToTheProgramThatRuns() {
        script(QStringLiteral("do script \"cat\""));
        TerminalTab* pane = windows_->windows().constLast()->currentTab();
        const QString tab = QStringLiteral("current tab of window id %1")
                                .arg(TerminalScripting::idOf(windows_->windows().constLast()));
        QTRY_VERIFY_WITH_TIMEOUT(!pane->isAboutToRun(), 15000);
        QCOMPARE(script(QStringLiteral("busy of ") + tab), QStringLiteral("true"));
        script(QStringLiteral("do script \"xin chào\" in ") + tab);
        // Once from the terminal's echo and once from cat.
        QTRY_COMPARE(script(QStringLiteral("contents of ") + tab).count(QStringLiteral("xin chào")),
                     2);
    }

    void controlCharactersTypeNothing() {
        TerminalWindow* window = windows_->open();
        QVERIFY(QTest::qWaitFor([&] { return window->currentTab()->isRunning(); }));
        const QSignalSpy input(sessionOf(window->currentTab()), &TerminalSession::inputGenerated);
        const QString answer =
            script(QStringLiteral("do script \"echo a\" & (character id 27) & \"b\" in window 1"));
        QVERIFY2(answer.startsWith(QLatin1String("error -50:")), qPrintable(answer));
        QVERIFY(script(QStringLiteral("do script \"rm no-su\" & (character id 9) in window 1"))
                    .startsWith(QLatin1String("error -50:")));
        QVERIFY(script(QStringLiteral("do script (character id 3)"))
                    .startsWith(QLatin1String("error -50:")));
        QCOMPARE(received(input), QByteArray());
        QCOMPARE(windows_->windows().size(), 1);
    }

    void anEndedShellIsAnError() {
        TerminalWindow* window = windows_->open();
        TerminalTab* pane = window->currentTab();
        QCOMPARE(script(QStringLiteral("do script \"exit 3\" in window 1\nreturn 1")),
                 QStringLiteral("1"));
        QTRY_VERIFY_WITH_TIMEOUT(pane->hasExited(), 15000);
        const QString answer = script(QStringLiteral("do script \"ls\" in window 1"));
        QVERIFY2(answer.startsWith(QLatin1String("error -10000:")) &&
                     answer.endsWith(QLatin1String("The shell in this tab has ended.")),
                 qPrintable(answer));
        QCOMPARE(script(QStringLiteral("busy of tab 1 of window 1")), QStringLiteral("false"));
    }

    void splittingAnswersTheNewPane() {
        TerminalWindow* window = windows_->open();
        window->resize(1000, 700);
        QCOMPARE(script(QStringLiteral("set oldPane to current pane of tab 1 of window 1\n"
                                       "set p to split tab 1 of window 1 direction down\n"
                                       "do script \"echo typed-below-$((40+2))\" in p\n"
                                       "return {count panes of tab 1 of window 1, "
                                       "p is current pane of tab 1 of window 1, oldPane is p}")),
                 QStringLiteral("2|true|false"));
        const auto contents = [](int pane) {
            return script(QStringLiteral("contents of pane %1 of tab 1 of window 1").arg(pane));
        };
        const auto shown = [&] {
            return QStringLiteral("pane 1:\n%1\npane 2:\n%2").arg(contents(1), contents(2));
        };
        // Only the output has the sum. The prompt can hold any number, as in the computer's name.
        QTRY_VERIFY2_WITH_TIMEOUT(contents(2).contains(QLatin1String("typed-below-42")),
                                  qPrintable(shown()), 15000);
        QVERIFY2(!contents(1).contains(QLatin1String("typed-below-")), qPrintable(shown()));
        QCOMPARE(script(QStringLiteral("close pane 2 of tab 1 of window 1\n"
                                       "count panes of tab 1 of window 1")),
                 QStringLiteral("1"));
    }

    void aNewTabCanBeSplitAtOnce() {
        QCOMPARE(script(QStringLiteral("set t to create tab\n"
                                       "split t\n"
                                       "return count panes of t")),
                 QStringLiteral("2"));
    }

    void aTabThatWasNeverShownCanBeSplit() {
        TerminalWindow* saved = windows_->open();
        saved->resize(1000, 700);
        saved->addTab({});
        QCOMPARE(groups_->save(QStringLiteral("Two"), windows_->arrangement(), false), QString());
        QCOMPARE(script(QStringLiteral("open window group \"Two\"\nreturn 1")),
                 QStringLiteral("1"));
        TerminalWindow* window = windows_->windows().constLast();
        QVERIFY(window != saved);
        QVERIFY(window->currentPanes() != window->tabs().constFirst());
        QCOMPARE(script(QStringLiteral("set t to tab 1 of window id %1\n"
                                       "split t direction right\n"
                                       "split t direction down\n"
                                       "return count panes of t")
                            .arg(TerminalScripting::idOf(window))),
                 QStringLiteral("3"));
        QVERIFY(window->currentPanes() != window->tabs().constFirst());
    }

    void aSplitWithoutRoomChangesNothing() {
        TerminalWindow* window = windows_->open();
        QString answer;
        for (int count = 0; count < 40 && !answer.startsWith(QLatin1String("error")); ++count)
            answer = script(QStringLiteral("split pane 1 of tab 1 of window 1\nreturn 1"));
        QVERIFY2(answer.startsWith(QLatin1String("error -10000:")) &&
                     answer.endsWith(QLatin1String("There is no room for another pane.")),
                 qPrintable(answer));
        QCOMPARE(window->currentPanes()->focusedPane(), window->currentPanes()->panes().at(1));
    }

    void aGroupOpensBesideTheOpenWindows() {
        windows_->open();
        QCOMPARE(groups_->save(QStringLiteral("Két"), windows_->arrangement(), false), QString());
        QCOMPARE(script(QStringLiteral("open window group \"két\"\ncount windows")),
                 QStringLiteral("2"));
    }

    void closingEndsWhatRunsWithoutAsking() {
        script(QStringLiteral("do script \"sleep 600\""));
        QPointer<TerminalWindow> window = windows_->windows().constLast();
        QTRY_VERIFY_WITH_TIMEOUT(!window->currentTab()->isAboutToRun(), 15000);
        QCOMPARE(script(QStringLiteral("close window id %1\ncount windows")
                            .arg(TerminalScripting::idOf(window))),
                 QStringLiteral("1"));
        QTRY_VERIFY(window.isNull());
        QCOMPARE(script(QStringLiteral("close every tab of window 1\ncount windows")),
                 QStringLiteral("0"));
        QCOMPARE(script(QStringLiteral("create tab\ncount windows")), QStringLiteral("1"));
    }

    void withoutATargetEveryScriptIsRefused() {
        windows_->open();
        setScriptingTarget(nullptr);
        for (const QString& lines :
             {QStringLiteral("count windows"), QStringLiteral("contents of tab 1 of window 1"),
              QStringLiteral("profile names"), QStringLiteral("create window"),
              QStringLiteral("create tab"), QStringLiteral("do script \"ls\""),
              QStringLiteral("do script \"ls\" in window 1"),
              QStringLiteral("split tab 1 of window 1"), QStringLiteral("close window 1"),
              QStringLiteral("open window group \"none\"")})
            QVERIFY2(script(lines).startsWith(QLatin1String("error ")), qPrintable(lines));
        QCOMPARE(launches_, 0);
        QCOMPARE(windows_->windows().size(), 1);
        QCOMPARE(windows_->windows().constFirst()->tabs().size(), 1);
    }

    void anOpenPanelOrMenuHoldsUpWhatWouldBreakIt() {
        TerminalWindow* window = windows_->open();
        QVERIFY(QTest::qWaitFor([&] { return window->currentTab()->isRunning(); }));
        {
            QDialog panel(window);
            panel.setModal(true);
            panel.show();
            for (const QString& lines :
                 {QStringLiteral("close window 1"), QStringLiteral("close tab 1 of window 1"),
                  QStringLiteral("create tab"), QStringLiteral("create window"),
                  QStringLiteral("split tab 1 of window 1"), QStringLiteral("do script \"ls\"")})
                QVERIFY2(script(lines).startsWith(QLatin1String("error -10000:")),
                         qPrintable(lines));
            QCOMPARE(script(QStringLiteral("count tabs of window 1")), QStringLiteral("1"));
            QCOMPARE(script(QStringLiteral("do script \"\" in window 1\nreturn 1")),
                     QStringLiteral("1"));
        }
        QMenu menu(window);
        menu.addAction(QStringLiteral("Copy"));
        menu.popup(window->mapToGlobal(QPoint(50, 50)));
        QVERIFY(QTest::qWaitFor([&] { return QApplication::activePopupWidget() != nullptr; }));
        QVERIFY(
            script(QStringLiteral("close window 1")).startsWith(QLatin1String("error -10000:")));
        menu.close();
        QCOMPARE(script(QStringLiteral("close window 1\ncount windows")), QStringLiteral("0"));
    }

    void theWholeScrollbackCanBeRead() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile profile = store.defaultProfile();
        profile.scrollbackLines = TerminalProfile::maximumScrollbackLines;
        store.update(profile);
        TerminalWindow* window = windows_->open();
        QVERIFY(QTest::qWaitFor([&] { return window->currentTab()->isRunning(); }));
        TerminalSession* session = sessionOf(window->currentTab());
        const QByteArray filler(session->columns() - 10, 'x');
        QByteArray output;
        for (int line = 0; line < 50500; ++line)
            output += QByteArray::number(line).rightJustified(7, '0') + ' ' + filler + "\r\n";
        session->feedOutput(output);
        QElapsedTimer timer;
        timer.start();
        const QString history = script(QStringLiteral("history of tab 1 of window 1"));
        qInfo("%lld characters in %lld ms", qlonglong(history.size()), qlonglong(timer.elapsed()));
        QVERIFY(history.contains(QLatin1String("0050499 ")));
        QVERIFY(history.count(QLatin1Char('\n')) >= 49999);
        QVERIFY(script(QStringLiteral("contents of tab 1 of window 1")).count(QLatin1Char('\n')) <
                session->rows());
        store.update(TerminalProfile(profile));
    }

    // Resume (#613) opens the saved windows when the app starts, also when a script starts it.
    void aScriptThatOpensTheAppRunsAfterTheSavedWindows() {
        {
            TerminalResume before(*windows_, resumeFolder());
            before.openAtLaunch();
            TerminalWindow* window = windows_->windows().constFirst();
            QTRY_VERIFY(allRun(window));
            sessionOf(window->currentTab())->feedOutput("\r\nearlier\r\n");
            before.saveBeforeQuit();
            window->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        QCOMPARE(textsWith("earlier"), 1);

        auto* app = static_cast<TerminalApplication*>(qApp);
        TerminalResume resume(*windows_, resumeFolder());
        int starts = 0;
        app->setLaunchedHandler([&] {
            ++starts;
            resume.openAtLaunch();
        });
        TerminalScripting scripting(*windows_, *groups_, [app] { app->finishLaunch(); });
        setScriptingTarget(&scripting);
        const auto reset = qScopeGuard([app] {
            setScriptingTarget(nullptr);
            app->setLaunchedHandler({});
        });
        QCOMPARE(script(QStringLiteral("do script \"echo after-$((40+2))\" in window 1\n"
                                       "return count windows")),
                 QStringLiteral("1"));
        app->finishLaunch(); // macOS reports the launch only after the script's first call.
        QCOMPARE(starts, 1);
        const auto lines = [] {
            return script(QStringLiteral("history of tab 1 of window 1")).split(QLatin1Char('\n'));
        };
        QTRY_VERIFY_WITH_TIMEOUT(lines().contains(QStringLiteral("after-42")), 15000);
        const QStringList shown = lines();
        const QStringList dividers = shown.filter(QStringLiteral("Session restored"));
        QCOMPARE(dividers.size(), 1);
        const qsizetype divider = shown.indexOf(dividers.constFirst());
        QVERIFY(shown.contains(QStringLiteral("earlier")));
        QVERIFY(shown.indexOf(QStringLiteral("earlier")) < divider);
        QVERIFY(divider < shown.indexOf(QStringLiteral("after-42")));
        QCOMPARE(windows_->windows().size(), 1);
    }

    void whatAScriptClosesIsNotSaved_data() {
        QTest::addColumn<QString>("closed");
        QTest::addColumn<int>("secretPane");
        QTest::addColumn<int>("left");
        QTest::newRow("pane") << QStringLiteral("pane 2 of tab 1 of ") << 1 << 3;
        QTest::newRow("tab") << QStringLiteral("tab 2 of ") << 2 << 3;
        QTest::newRow("window") << QString() << 0 << 1;
    }

    void whatAScriptClosesIsNotSaved() {
        QFETCH(QString, closed);
        QFETCH(int, secretPane);
        QFETCH(int, left);
        TerminalResume resume(*windows_, resumeFolder());
        TerminalWindow* other = windows_->open();
        TerminalWindow* window = windows_->open();
        window->resize(1000, 700);
        QVERIFY(window->currentPanes()->split(Qt::Horizontal) != nullptr);
        window->addTab({});
        resume.openAtLaunch();
        QTRY_VERIFY(allRun(other) && allRun(window));
        const QList<TerminalTab*> panes = window->panes();
        QCOMPARE(panes.size(), 3);
        for (const TerminalTab* pane : panes + other->panes())
            sessionOf(pane)->feedOutput("\r\nkept\r\n");
        sessionOf(panes.at(secretPane))->feedOutput("the secret\r\n");
        resume.takeSnapshot();
        QTRY_COMPARE(textsWith("kept"), 4);
        QCOMPARE(textsWith("the secret"), 1);
        QCOMPARE(script(QStringLiteral("close %1window id %2\nreturn 1")
                            .arg(closed)
                            .arg(TerminalScripting::idOf(window))),
                 QStringLiteral("1"));
        QTRY_COMPARE(textsWith("the secret"), 0);
        QCOMPARE(textsWith("kept"), left);
    }

    // Only AppKit with Qt's application delegate turns the event into a request to quit. Run this
    // one with QT_QPA_PLATFORM=cocoa in a login session.
    void quittingByScriptSavesBeforeTheFirstWindowCloses() {
        if (QGuiApplication::platformName() != QLatin1String("cocoa"))
            QSKIP("Needs the cocoa platform.");
        TerminalResume resume(*windows_, resumeFolder());
        resume.openAtLaunch();
        TerminalWindow* window = windows_->windows().constFirst();
        QTRY_VERIFY(allRun(window));
        sessionOf(window->currentTab())->feedOutput("\r\nearlier\r\n");
        auto* app = static_cast<TerminalApplication*>(qApp);
        int cancelled = 0;
        app->setQuitHandlers([&] { resume.saveBeforeQuit(); },
                             [&] {
                                 ++cancelled;
                                 resume.quitCancelled();
                             });
        const auto reset = qScopeGuard([app] { app->setQuitHandlers({}, {}); });
        QCOMPARE(textsWith("earlier"), 0);
        // The test goes on, because the window stays.
        int savedWhenAsked = -1;
        KeepsOpen refuses([&] { savedWhenAsked = textsWith("earlier"); });
        window->installEventFilter(&refuses);
        QEventLoop loop; // Without one, AppKit would end the process.
        QTimer::singleShot(0, &loop, [] { script(QStringLiteral("quit")); });
        QTimer::singleShot(2000, &loop, &QEventLoop::quit);
        loop.exec();
        QCOMPARE(savedWhenAsked, 1);
        QCOMPARE(cancelled, 1);
        QCOMPARE(windows_->windows().size(), 1);
        window->removeEventFilter(&refuses);
    }

  private:
    [[nodiscard]] QString resumeFolder() const {
        return folder_->filePath(QStringLiteral("resume"));
    }

    // How many saved terminals hold `text`.
    [[nodiscard]] int textsWith(const QByteArray& text) const {
        const QDir folder(resumeFolder());
        int count = 0;
        for (const QString& name : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            QFile file(folder.filePath(name));
            if (file.open(QIODevice::ReadOnly) && file.readAll().contains(text))
                ++count;
        }
        return count;
    }

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<WindowGroupStore> groups_;
    std::unique_ptr<TerminalWindows> windows_;
    std::unique_ptr<TerminalScripting> scripting_;
    int launches_{0};
};

} // namespace faifocode

int main(int argc, char* argv[]) {
    faifocode::TerminalApplication app(argc, argv);
    faifocode::TerminalScriptingTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "TerminalScriptingTest.moc"
