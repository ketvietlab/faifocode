#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/WorktreeMenu.h"
#include "terminal_app/inspector/TerminalInspector.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleOptionTab>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

QAction* actionNamed(const QMenu* menu, const QString& text) {
    for (QAction* action : menu->actions())
        if (action->text() == text)
            return action;
    return nullptr;
}

// The text the style is given to draw, which Qt may have cut.
QString drawnText(QTabBar* bar, const int index) {
    struct Bar final : QTabBar {
        using QTabBar::initStyleOption;
    };
    QStyleOptionTab option;
    (bar->*&Bar::initStyleOption)(&option, index);
    return option.text;
}

} // namespace

// FaifoTerm's window with real shells and a git that hangs for folders named "slow".
class TerminalLocationAppTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (git.isEmpty())
            QSKIP("Git is not installed.");
        // Keep the developer's own FaifoTerm preferences out of the test.
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermLocationAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalLocationAppTest"));
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
        qputenv("GIT_CONFIG_GLOBAL", QProcess::nullDevice().toUtf8());
        qputenv("GIT_CONFIG_NOSYSTEM", "1");

        base_ = QFileInfo(temporary_.path()).canonicalFilePath();
        root_ = base_ + QStringLiteral("/harbor");
        linked_ = base_ + QStringLiteral("/harbor-login");
        slow_ = base_ + QStringLiteral("/slow");
        for (const QString& folder : {root_, slow_, base_ + QStringLiteral("/bin")})
            QVERIFY(QDir().mkpath(folder));
        const auto run = [&](const QStringList& arguments) {
            return QProcess::execute(
                       git, QStringList{QStringLiteral("-C"), root_, QStringLiteral("-c"),
                                        QStringLiteral("user.name=Test"), QStringLiteral("-c"),
                                        QStringLiteral("user.email=t@example.invalid")} +
                                arguments) == 0;
        };
        QVERIFY(run({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(
            run({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"),
                 QStringLiteral("-m"), QStringLiteral("first")}));
        QVERIFY(run({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                     QStringLiteral("-b"), QStringLiteral("feature/login"), linked_}));

        // The windows share one reader, which takes the first git on PATH.
        QFile script(base_ + QStringLiteral("/bin/git"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\ncase \"$*\" in */slow*) exec sleep 60;; esac\nexec '" +
                     git.toUtf8() + "' \"$@\"\n");
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        qputenv("PATH", base_.toUtf8() + "/bin:" + qgetenv("PATH"));
    }

    void cleanup() {
        QSettings().clear();
        faifo::Appearance::instance().setZoom(1);
    }

    void namesTheCheckoutOnTheTabAndTheWindow() {
        TerminalWindow window(linked_);
        const auto* tabs = window.findChild<QTabWidget*>();
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
        QCOMPARE(window.windowTitle(),
                 QStringLiteral("harbor · feature/login (harbor-login) — FaifoTerm"));
        QVERIFY(tabs->tabToolTip(0).contains(linked_.toHtmlEscaped()));

        // Every letter has room: the style gets the title as it is.
        QCOMPARE(drawnText(tabs->tabBar(), 0), tabs->tabText(0));
    }

    void theUsersTitleWinsOverTheCheckout() {
        TerminalWindow window(root_);
        window.show();
        auto* tabs = window.findChild<QTabWidget*>();
        const QString inMain = QStringLiteral("harbor · main");
        QTRY_COMPARE(tabs->tabText(0), inMain);
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning());
        TerminalPaneArea* panes = window.currentPanes();

        // A program's title alone does not replace the checkout.
        feed(tab, "\x1b]0;editor\x07");
        QTRY_COMPARE(tab->title(), QStringLiteral("editor"));
        QCOMPARE(tabs->tabText(0), inMain);

        panes->setTitleSettings({.customTitle = QStringLiteral("API server")});
        QCOMPARE(tabs->tabText(0), QStringLiteral("API server"));
        QCOMPARE(drawnText(tabs->tabBar(), 0), QStringLiteral("API server"));
        QCOMPARE(window.windowTitle(), QStringLiteral("API server — FaifoTerm"));
        QVERIFY(tabs->tabToolTip(0).contains(root_.toHtmlEscaped()));
        panes->setTitleSettings({});
        QCOMPARE(tabs->tabText(0), inMain);
        QCOMPARE(window.windowTitle(), QStringLiteral("harbor · main — FaifoTerm"));

        // Also a title equal to the program's, which leaves the pane's title as it was.
        panes->setTitleSettings({.customTitle = QStringLiteral("editor")});
        QCOMPARE(tabs->tabText(0), QStringLiteral("editor"));
        panes->setTitleSettings({});
        QCOMPARE(tabs->tabText(0), inMain);
    }

    void theChosenPartsWinOverTheCheckout() {
        using enum TerminalTitlePart;
        TerminalWindow window(root_);
        window.show();
        const auto* tabs = window.findChild<QTabWidget*>();
        const QString inMain = QStringLiteral("harbor · main");
        QTRY_COMPARE(tabs->tabText(0), inMain);
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning());
        feed(tab, "\x1b]0;editor\x07");
        QTRY_COMPARE(tab->title(), QStringLiteral("editor"));

        TerminalPaneArea* panes = window.currentPanes();
        panes->setTitleSettings({.customTitle = {}, .parts = ProgramTitle | WorkingFolder});
        QCOMPARE(tabs->tabText(0), QStringLiteral("editor — harbor"));
        panes->setTitleSettings({.customTitle = {}, .parts = WorkingFolder});
        QCOMPARE(tabs->tabText(0), QStringLiteral("harbor"));
        panes->setTitleSettings({.customTitle = {}, .parts = ProgramTitle});
        QCOMPARE(tabs->tabText(0), inMain);
    }

    void anEndedShellKeepsSayingSo() {
        TerminalWindow window(root_);
        window.show();
        const auto* tabs = window.findChild<QTabWidget*>();
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("harbor · main"));
        QTRY_VERIFY(window.currentTab()->isRunning());
        run(window, QStringLiteral("exit 3"));
        const QString ended = QStringLiteral("Exited (3)");
        QTRY_COMPARE(tabs->tabText(0), ended);
        window.currentPanes()->setTitleSettings({.customTitle = QStringLiteral("API")});
        QCOMPARE(tabs->tabText(0), QStringLiteral("API — Exited (3)"));
        window.currentPanes()->setTitleSettings({});
        QCOMPARE(tabs->tabText(0), ended);
    }

    // The empty title field says what the tab is called without a title of the user's own.
    void theInspectorOffersTheCheckout() {
        TerminalWindow window(root_);
        window.show();
        const auto* tabs = window.findChild<QTabWidget*>();
        TerminalInspector inspector(&window);
        inspector.show();
        auto* field = inspector.findChild<faifo::TextField*>(QStringLiteral("inspectorTabTitle"));
        QVERIFY(field != nullptr);
        QTRY_COMPARE(field->placeholderText(), QStringLiteral("harbor · main"));
        for (const QString& title : {QStringLiteral("API server"), QString()}) {
            field->setText(title);
            emit field->textEdited(title);
        }
        QCOMPARE(tabs->tabText(0), QStringLiteral("harbor · main"));
        QCOMPARE(field->placeholderText(), QStringLiteral("harbor · main"));
    }

    void aFolderOutsideARepositoryKeepsItsName() {
        const QString notes = base_ + QStringLiteral("/Notes");
        QVERIFY(QDir().mkpath(notes));
        TerminalWindow window(notes);
        const auto* tabs = window.findChild<QTabWidget*>();
        QCOMPARE(tabs->tabText(0), QStringLiteral("Notes"));
        QTest::qWait(500);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Notes"));
        QVERIFY(tabs->tabIcon(0).isNull());
    }

    void opensATabInAnotherWorktree() {
        TerminalWindow window(root_);
        const auto* tabs = window.findChild<QTabWidget*>();
        for (const auto& name :
             {QStringLiteral("newWorktreeTabMenu"), QStringLiteral("tabWorktreeMenu")}) {
            tabs->tabBar()->setCurrentIndex(0);
            auto* menu = window.findChild<QMenu*>(name);
            QVERIFY(menu != nullptr);
            emit qobject_cast<QMenu*>(menu->parentWidget())->aboutToShow();
            QTRY_COMPARE(menu->actions().size(), 2);
            const int before = tabs->count();
            menu->actions().at(1)->trigger();
            QCOMPARE(tabs->count(), before + 1);
            QCOMPARE(window.currentTab()->workingDirectory(), linked_);
            QTRY_COMPARE(tabs->tabText(tabs->currentIndex()),
                         QStringLiteral("harbor · feature/login (harbor-login)"));
        }
    }

    void theTabMenuActsOnTheTabUnderThePointer() {
        TerminalWindow window(root_);
        window.show();
        window.addTab(linked_);
        auto* bar = window.findChild<QTabWidget*>()->tabBar();
        QCOMPARE(bar->currentIndex(), 1);
        emit bar->customContextMenuRequested(bar->tabRect(0).center());
        QCOMPARE(bar->currentIndex(), 0);
        auto* menu = window.findChild<QMenu*>(QStringLiteral("tabMenu"));
        QVERIFY(menu->isVisible());
        QAction* copy = actionNamed(menu, QStringLiteral("Copy Path"));
        QVERIFY(copy != nullptr && copy->isEnabled());
        copy->trigger();
        QCOMPARE(QApplication::clipboard()->text(), root_);
        QVERIFY(actionNamed(menu, revealActionText()) != nullptr);
        menu->close();
        actionNamed(menu, QStringLiteral("Close Tab"))->trigger();
        QCOMPARE(bar->count(), 1);
        QCOMPARE(window.currentTab()->workingDirectory(), linked_);
    }

    // The shell prints the marks itself, so the test needs no shell with integration.
    void followsTheShellAndItsCommands() {
        TerminalWindow window(root_);
        window.show();
        const auto* tabs = window.findChild<QTabWidget*>();
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("harbor · main"));
        QTRY_VERIFY(window.currentTab()->isRunning());

        const QString inLinked = QStringLiteral("harbor · feature/login (harbor-login)");
        run(window,
            QStringLiteral("cd '%1'; printf '\\033]7;file://%s\\007' \"$PWD\"").arg(linked_));
        QTRY_COMPARE(tabs->tabText(0), inLinked);
        QVERIFY(tabs->tabIcon(0).isNull());

        // Nothing watches the checkout: a change shows once a command ends.
        QFile change(linked_ + QStringLiteral("/notes.txt"));
        QVERIFY(change.open(QIODevice::WriteOnly));
        change.close();
        QTest::qWait(1000);
        QVERIFY(tabs->tabIcon(0).isNull());
        run(window, QStringLiteral("printf '\\033]133;C\\007\\033]133;D;0\\007'"));
        QTRY_VERIFY(!tabs->tabIcon(0).isNull());
        QCOMPARE(tabs->tabText(0), inLinked);
        QVERIFY(change.remove());

        // On another computer the folder is not one of ours, so there is nothing to copy or ask.
        run(window,
            QStringLiteral("printf '\\033]0;far away\\007\\033]7;file://far.invalid/srv\\007'"));
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("far away"));
        QVERIFY(tabs->tabIcon(0).isNull());
        auto* menu = window.findChild<QMenu*>(QStringLiteral("tabMenu"));
        emit menu->aboutToShow();
        QVERIFY(!actionNamed(menu, QStringLiteral("Copy Path"))->isEnabled());
        QVERIFY(!actionNamed(menu, revealActionText())->isEnabled());
    }

    void theTabFollowsItsFocusedPane() {
        TerminalWindow window(root_);
        window.resize(1000, 600);
        window.show();
        const auto* tabs = window.findChild<QTabWidget*>();
        const QString inMain = QStringLiteral("harbor · main");
        const QString inLinked = QStringLiteral("harbor · feature/login (harbor-login)");
        QTRY_COMPARE(tabs->tabText(0), inMain);
        TerminalPaneArea* panes = window.currentPanes();
        TerminalTab* left = window.currentTab();
        TerminalTab* right = panes->split(Qt::Horizontal);
        QVERIFY(right != nullptr);
        QTRY_VERIFY(right->isRunning());
        run(window,
            QStringLiteral("cd '%1'; printf '\\033]7;file://%s\\007' \"$PWD\"").arg(linked_));
        QTRY_COMPARE(tabs->tabText(0), inLinked);

        // What each pane showed is kept, so the tab changes with the focus at once.
        panes->focusPane(left);
        QCOMPARE(tabs->tabText(0), inMain);
        QCOMPARE(window.windowTitle(), QStringLiteral("harbor · main — FaifoTerm"));
        panes->focusPane(right);
        QCOMPARE(tabs->tabText(0), inLinked);

        // The tab's menu acts on the focused pane's folder.
        actionNamed(window.findChild<QMenu*>(QStringLiteral("tabMenu")),
                    QStringLiteral("Copy Path"))
            ->trigger();
        QCOMPARE(QApplication::clipboard()->text(), linked_);
        QVERIFY(panes->closePane(right));
        QCOMPARE(tabs->tabText(0), inMain);
    }

    void aLongLabelLeavesTheActionsInTheSmallestWindow() {
        SecureKeyboardEntry entry({[] { return true; }, [] { return true; }});
        entry.setOn(true);
        TerminalWindow window(linked_, {}, {}, &entry);
        window.resize(1000, 600);
        window.show();
        auto* tabs = window.findChild<QTabWidget*>();
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("harbor · feature/login (harbor-login)"));
        QVERIFY(window.currentPanes()->split(Qt::Horizontal) != nullptr);
        window.currentPanes()->setZoomed(true);
        window.resize(window.minimumSize());
        QCoreApplication::processEvents();

        // The strip scrolls instead of widening the window or running under the buttons.
        QCOMPARE(window.size(), window.minimumSize());
        const auto placed = [&window](const char* name) {
            const auto* widget = window.findChild<QWidget*>(QLatin1String(name));
            return widget != nullptr && widget->isVisible()
                       ? QRect(widget->mapTo(&window, QPoint()), widget->size())
                       : QRect();
        };
        const QRect actions = placed("terminalTabActions");
        const QRect zoomed = placed("showAllPanesButton");
        const QRect secure = placed("terminalSecureIndicator");
        const QRect strip(tabs->tabBar()->mapTo(&window, QPoint()), tabs->tabBar()->size());
        QVERIFY(actions.isValid() && zoomed.isValid() && secure.isValid());
        QVERIFY(window.rect().contains(actions));
        QVERIFY(actions.contains(zoomed) && actions.contains(secure));
        QVERIFY(!zoomed.intersects(secure));
        QVERIFY2(strip.right() < actions.left(),
                 qPrintable(QStringLiteral("strip to %1, actions from %2")
                                .arg(strip.right())
                                .arg(actions.left())));
        QVERIFY2(strip.width() >= 100, qPrintable(QString::number(strip.width())));
    }

    void typingWorksWhileGitHangs() {
        TerminalWindow window(slow_);
        window.show();
        TerminalView* view = window.currentTab()->view();
        QTRY_VERIFY(window.currentTab()->isRunning());
        QElapsedTimer sinceTyped;
        sinceTyped.start();
        QTest::keyClicks(view, QStringLiteral("echo typed-$((40+2))"));
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_VERIFY(view->visibleText().contains(QStringLiteral("typed-42")));
        QVERIFY2(sinceTyped.elapsed() < 5000, qPrintable(QString::number(sinceTyped.elapsed())));
        QCOMPARE(window.findChild<QTabWidget*>()->tabText(0), QStringLiteral("slow"));
    }

  private:
    static void feed(TerminalTab* tab, const QByteArray& output) {
        const_cast<TerminalSession&>(tab->session()).feedOutput(output);
    }

    static void run(const TerminalWindow& window, const QString& command) {
        TerminalView* view = window.currentTab()->view();
        QTest::keyClicks(view, command);
        QTest::keyClick(view, Qt::Key_Return);
    }

    QTemporaryDir temporary_;
    QString base_;
    QString root_;
    QString linked_;
    QString slow_;
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalLocationAppTest)
#include "TerminalLocationAppTest.moc"
