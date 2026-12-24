// Badges and notifications of FaifoTerm for commands and bells in panes nobody is looking at.
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/AttentionBadge.h"
#include "terminal/notice/CommandNotice.h"
#include "terminal/notice/CommandNoticeForm.h"
#include "terminal/notice/DesktopNotifier.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <utility>

namespace faifocode {
namespace {

using Mode = CommandNoticeSettings::Mode;

class FakeNotifier final : public DesktopNotifier {
  public:
    struct Posted final {
        QString id;
        CommandNotice notice;
    };

    void post(const QString& id, const CommandNotice& notice) override {
        posted.append({id, notice});
    }
    void withdraw(const QString& id) override { withdrawn.append(id); }

    QList<Posted> posted;
    QStringList withdrawn;
};

void finish(TerminalTab* pane, const std::optional<int> exitCode, const int seconds = 60) {
    TerminalCommand command;
    command.command = QStringLiteral("make all");
    command.commandIsExact = true;
    command.exitCode = exitCode;
    command.finishedAt = QDateTime::currentDateTimeUtc();
    command.finishedAtIsExact = true;
    command.startedAt = command.finishedAt.addSecs(-seconds);
    emit pane->commandFinished(command);
}

void trigger(const QWidget& window, const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->text() == text) {
            action->trigger();
            return;
        }
    }
    QFAIL(qPrintable(QStringLiteral("No menu entry %1").arg(text)));
}

bool activate(TerminalWindow& window) {
    window.show();
    window.activateWindow();
    return QTest::qWaitForWindowActive(&window) &&
           QTest::qWaitFor([&window] { return window.currentTab()->isRunning(); });
}

QTabWidget* tabsOf(const TerminalWindow& window) { return window.findChild<QTabWidget*>(); }

Attention onTab(const TerminalWindow& window, const int index) {
    const auto* badge = dynamic_cast<AttentionBadge*>(
        tabsOf(window)->tabBar()->tabButton(index, QTabBar::LeftSide));
    return badge == nullptr ? Attention::None : badge->attention();
}

Attention onPane(const TerminalTab* pane) {
    const auto* badge = dynamic_cast<AttentionBadge*>(
        pane->findChild<QWidget*>(QStringLiteral("terminalPaneBadge")));
    return badge == nullptr ? Attention::None : badge->attention();
}

} // namespace

class TerminalAttentionTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(folder_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalAttentionTest"));
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void init() {
        notifier_ = std::make_unique<FakeNotifier>();
        DesktopNotifier::setShared(notifier_.get());
    }

    void cleanup() {
        QSettings().clear();
        CommandNoticeStore::shared().reload();
        notifier_.reset();
    }

    void aLongCommandInAnotherTabIsBadgedAndNotified() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));

        finish(first, 2, 72);
        QCOMPARE(onTab(window, 0), Attention::Failed);
        QCOMPARE(onTab(window, 1), Attention::None);
        QCOMPARE(notifier_->posted.size(), 1);
        const CommandNotice& notice = notifier_->posted.constFirst().notice;
        QCOMPARE(notice.title, QStringLiteral("Command failed"));
        QCOMPARE(notice.command, QStringLiteral("make all"));
        QCOMPARE(notice.result, QStringLiteral("Exit code 2 after 1 min 12 s"));

        // The latest result counts, and replaces the notification of the one before.
        finish(first, 0);
        QCOMPARE(onTab(window, 0), Attention::Succeeded);
        QCOMPARE(notifier_->posted.size(), 2);
        QCOMPARE(notifier_->posted.at(1).id, notifier_->posted.at(0).id);
        finish(first, std::nullopt);
        QCOMPARE(onTab(window, 0), Attention::Finished);

        tabsOf(window)->setCurrentIndex(0);
        QCOMPARE(onTab(window, 0), Attention::None);
        QCOMPARE(notifier_->withdrawn, QStringList{notifier_->posted.at(0).id});
        tabsOf(window)->setCurrentIndex(1);
        QCOMPARE(onTab(window, 0), Attention::None);
    }

    void nothingForTheFocusedTabOrAShortCommand() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));

        finish(window.currentTab(), 1);
        emit window.currentTab()->bellRequested();
        QCOMPARE(onTab(window, 1), Attention::None);
        finish(first, 1, 9);
        QCOMPARE(onTab(window, 0), Attention::None);
        QVERIFY(notifier_->posted.isEmpty());
        finish(first, 1, 10);
        QCOMPARE(onTab(window, 0), Attention::Failed);
        QCOMPARE(notifier_->posted.size(), 1);
    }

    void nothingForACommandWhoseTimeIsNotKnown() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));

        TerminalCommand command;
        command.exitCode = 1;
        command.finishedAt = QDateTime::currentDateTimeUtc();
        command.finishedAtIsExact = true;
        emit first->commandFinished(command);
        command.startedAt = std::exchange(command.finishedAt, {}).addSecs(-60);
        emit first->commandFinished(command);
        QCOMPARE(onTab(window, 0), Attention::None);
        QVERIFY(notifier_->posted.isEmpty());
    }

    void aWindowInTheBackgroundIsNotLookedAt() {
        TerminalWindow window(folder_.path());
        QVERIFY(activate(window));
        TerminalWindow other(folder_.path());
        QVERIFY(activate(other));
        QVERIFY(!window.isActiveWindow());

        finish(window.currentTab(), 0);
        QCOMPARE(onTab(window, 0), Attention::Succeeded);
        QCOMPARE(notifier_->posted.size(), 1);
        QVERIFY(activate(window));
        QCOMPARE(onTab(window, 0), Attention::None);
        QCOMPARE(notifier_->withdrawn.size(), 1);
    }

    void theBellBadgesWithoutANotification() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));

        first->findChild<TerminalSession*>()->feedOutput("\a");
        QCOMPARE(onTab(window, 0), Attention::Bell);
        finish(first, 1);
        emit first->bellRequested();
        QCOMPARE(onTab(window, 0), Attention::Failed); // The result says more.
        QCOMPARE(notifier_->posted.size(), 1);
        tabsOf(window)->setCurrentIndex(0);
        QCOMPARE(onTab(window, 0), Attention::None);
    }

    void aBellBadgesATabThatWasSeenAndLeft() {
        TerminalWindow window(folder_.path());
        TerminalTab* left = window.currentTab();
        QVERIFY(activate(window));
        trigger(window, QStringLiteral("Split Right"));
        window.addTab(folder_.path());

        // The bell rings, then the tab is looked at, but not this pane of it.
        emit left->bellRequested();
        QCOMPARE(onTab(window, 0), Attention::Bell);
        tabsOf(window)->setCurrentIndex(0);
        QCOMPARE(onPane(left), Attention::Bell);
        tabsOf(window)->setCurrentIndex(1);
        QCOMPARE(onTab(window, 0), Attention::None);
        emit left->bellRequested();
        QCOMPARE(onTab(window, 0), Attention::Bell);

        // The same with the result of a command, which stays what the pane shows.
        finish(left, 1);
        tabsOf(window)->setCurrentIndex(0);
        tabsOf(window)->setCurrentIndex(1);
        QCOMPARE(onTab(window, 0), Attention::None);
        emit left->bellRequested();
        QCOMPARE(onTab(window, 0), Attention::Failed);
        QCOMPARE(onPane(left), Attention::Failed);
        QCOMPARE(notifier_->posted.size(), 1);
    }

    void aBadgeIsBesideTheLabelAndTheDotOfItsTab() {
        const QString repository = folder_.filePath(QStringLiteral("harbor"));
        QVERIFY(QDir().mkpath(repository));
        QProcess git;
        git.setWorkingDirectory(repository);
        git.start(QStringLiteral("git"),
                  {QStringLiteral("init"), QStringLiteral("--quiet"), QStringLiteral("."),
                   QStringLiteral("--initial-branch=main")});
        QVERIFY(git.waitForFinished() && git.exitCode() == 0);
        QFile file(repository + QStringLiteral("/new.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        TerminalWindow window(repository);
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));
        const QTabBar* bar = tabsOf(window)->tabBar();
        const QString label = QStringLiteral("harbor · main");
        const QString changed = label + QStringLiteral(", uncommitted changes");
        QTRY_COMPARE(bar->accessibleTabName(0), changed);

        finish(first, 1);
        QCOMPARE(onTab(window, 0), Attention::Failed);
        QCOMPARE(bar->tabText(0), label);
        QVERIFY(!bar->tabIcon(0).isNull());
        QCOMPARE(bar->accessibleTabName(0), changed + QStringLiteral(". A command failed"));

        // A new label keeps what the badge says.
        QVERIFY(file.remove());
        finish(first, 1);
        QTRY_COMPARE(bar->accessibleTabName(0), label + QStringLiteral(". A command failed"));
        QVERIFY(bar->tabIcon(0).isNull());
        QCOMPARE(onTab(window, 0), Attention::Failed);

        tabsOf(window)->setCurrentIndex(0);
        QCOMPARE(bar->accessibleTabName(0), label);
    }

    void aPaneOfTheOpenTabIsMarkedInPlace() {
        TerminalWindow window(folder_.path());
        TerminalTab* left = window.currentTab();
        QVERIFY(activate(window));
        trigger(window, QStringLiteral("Split Right"));
        TerminalTab* right = window.currentTab();
        QVERIFY(right != left);

        // Both are on screen: the mark is enough.
        finish(left, 1);
        QCOMPARE(onPane(left), Attention::Failed);
        QCOMPARE(onPane(right), Attention::None);
        QCOMPARE(onTab(window, 0), Attention::None);
        QVERIFY(notifier_->posted.isEmpty());
        const auto* mark = left->findChild<QWidget*>(QStringLiteral("terminalPaneBadge"));
        QVERIFY(mark->isVisible());
        window.resize(window.width() + 200, window.height() + 60);
        QTRY_VERIFY(left->rect().contains(mark->geometry()));
        QVERIFY(left->width() - mark->geometry().right() < 60);

        // Seen with its tab, so the tab says nothing new after leaving it.
        window.addTab(folder_.path());
        QCOMPARE(onTab(window, 0), Attention::None);
        finish(left, 0);
        QCOMPARE(onTab(window, 0), Attention::Succeeded);
        tabsOf(window)->setCurrentIndex(0);
        QCOMPARE(onTab(window, 0), Attention::None);
        QCOMPARE(onPane(left), Attention::Succeeded);
        window.currentPanes()->focusPane(left);
        QCOMPARE(onPane(left), Attention::None);
    }

    void aPaneBehindAZoomedOneIsMarkedBesideTheButton() {
        TerminalWindow window(folder_.path());
        TerminalTab* left = window.currentTab();
        QVERIFY(activate(window));
        trigger(window, QStringLiteral("Split Right"));
        const auto* badge = dynamic_cast<AttentionBadge*>(
            window.findChild<QWidget*>(QStringLiteral("hiddenPanesBadge")));
        QVERIFY(badge != nullptr);
        window.currentPanes()->setZoomed(true);
        QVERIFY(!badge->isVisible());

        finish(left, 1);
        QVERIFY(badge->isVisible());
        QCOMPARE(badge->attention(), Attention::Failed);
        QCOMPARE(onTab(window, 0), Attention::None);
        QVERIFY(notifier_->posted.isEmpty());
        window.currentPanes()->setZoomed(false);
        QVERIFY(!badge->isVisible());
        QCOMPARE(onPane(left), Attention::Failed);
    }

    void aClickGoesToTheWindowTheTabAndThePane() {
        TerminalWindow window(folder_.path());
        QVERIFY(activate(window));
        TerminalTab* left = window.currentTab();
        trigger(window, QStringLiteral("Split Right"));
        window.addTab(folder_.path());
        TerminalWindow other(folder_.path());
        QVERIFY(activate(other));

        finish(left, 0);
        QCOMPARE(notifier_->posted.size(), 1);
        emit notifier_->activated(QStringLiteral("from-an-earlier-run"));
        QCOMPARE(tabsOf(window)->currentIndex(), 1);
        emit notifier_->activated(notifier_->posted.constFirst().id);
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QCOMPARE(tabsOf(window)->currentIndex(), 0);
        QCOMPARE(window.currentTab(), left);
        QCOMPARE(tabsOf(other)->currentIndex(), 0);
        QTRY_COMPARE(onTab(window, 0), Attention::None);
    }

    void settingsTurnBadgesAndNotificationsOff() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));
        CommandNoticeForm form;
        auto* mode = form.findChild<faifo::Select*>(QStringLiteral("commandNoticeMode"));
        auto* seconds = form.findChild<faifo::Select*>(QStringLiteral("commandNoticeSeconds"));

        mode->setCurrentIndex(mode->findData(static_cast<int>(Mode::Badge)));
        seconds->setCurrentIndex(seconds->findData(60));
        QCOMPARE(CommandNoticeSettings::load(QSettings()),
                 (CommandNoticeSettings{Mode::Badge, 60}));
        finish(first, 1, 59);
        QCOMPARE(onTab(window, 0), Attention::None);
        finish(first, 1, 60);
        QCOMPARE(onTab(window, 0), Attention::Failed);
        QVERIFY(notifier_->posted.isEmpty());

        // Turning it off also removes what is shown.
        mode->setCurrentIndex(mode->findData(static_cast<int>(Mode::Off)));
        QVERIFY(!seconds->isEnabled());
        QCOMPARE(onTab(window, 0), Attention::None);
        finish(first, 1, 600);
        emit first->bellRequested();
        QCOMPARE(onTab(window, 0), Attention::None);
        QVERIFY(notifier_->posted.isEmpty());

        form.resetToDefaults();
        QCOMPARE(CommandNoticeStore::shared().settings(), CommandNoticeSettings{});
        QCOMPARE(mode->currentData().toInt(), static_cast<int>(Mode::Notify));
    }

    void aPaneThatNobodyVisitsStopsNotifying() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));

        for (int index = 0; index < 50; ++index)
            finish(first, 0);
        QCOMPARE(notifier_->posted.size(), 3);
        finish(first, 1);
        QCOMPARE(notifier_->posted.size(), 3);
        QCOMPARE(onTab(window, 0), Attention::Failed); // The badge still follows.

        tabsOf(window)->setCurrentIndex(0);
        tabsOf(window)->setCurrentIndex(1);
        finish(first, 0);
        QCOMPARE(notifier_->posted.size(), 4);
    }

    void marksInTheOutputCountByTheTimeTheyArrived() {
        CommandNoticeStore::shared().setSettings({Mode::Notify, 1});
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));
        auto* session = first->findChild<TerminalSession*>();

        // A file full of marks takes no time.
        QByteArray forged;
        for (int index = 0; index < 500; ++index)
            forged += "\x1b]133;C;cmdline_url=forged\a"
                      "\x1b]133;D;1\a";
        session->feedOutput(forged);
        QVERIFY(notifier_->posted.isEmpty());
        QCOMPARE(onTab(window, 0), Attention::None);

        session->feedOutput("\x1b]133;C;cmdline_url=sleep%201\a");
        QTest::qWait(1100);
        session->feedOutput("the output\r\n\x1b]133;D;0\a");
        QCOMPARE(notifier_->posted.size(), 1);
        QCOMPARE(notifier_->posted.constFirst().notice.command, QStringLiteral("sleep 1"));
        QCOMPARE(onTab(window, 0), Attention::Succeeded);
    }

    void closingATabWithdrawsItsNotification() {
        TerminalWindow window(folder_.path());
        TerminalTab* first = window.currentTab();
        window.addTab(folder_.path());
        QVERIFY(activate(window));
        finish(first, 0);
        emit tabsOf(window)->tabCloseRequested(0);
        QCOMPARE(tabsOf(window)->count(), 1);
        QCOMPARE(notifier_->withdrawn.size(), 1);
        QCOMPARE(notifier_->posted.size(), 1);
    }

    void aWindowGoesAwayWithBadgesAndARunningCommand() {
        CommandNoticeStore::shared().setSettings({Mode::Notify, 1});
        auto window = std::make_unique<TerminalWindow>(folder_.path());
        TerminalTab* first = window->currentTab();
        QVERIFY(activate(*window));
        trigger(*window, QStringLiteral("Split Right"));
        TerminalTab* second = window->currentTab();
        window->addTab(folder_.path());
        finish(first, 1);
        QCOMPARE(onTab(*window, 0), Attention::Failed);
        QCOMPARE(notifier_->posted.size(), 1);

        // Long enough to notify, and ended only by the window that goes away.
        second->findChild<TerminalSession*>()->feedOutput("\x1b]133;C;cmdline_url=sleep%20100\a");
        QTest::qWait(1100);
        window.reset();
        QCOMPARE(notifier_->posted.size(), 1);
        QCOMPARE(notifier_->withdrawn, QStringList{notifier_->posted.constFirst().id});
    }

  private:
    QTemporaryDir folder_;
    std::unique_ptr<FakeNotifier> notifier_;
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalAttentionTest)

#include "TerminalAttentionTest.moc"
