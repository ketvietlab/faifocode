// SPDX-License-Identifier: MPL-2.0
#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "FaifoChoice.h"
#include "LoopbackDaemon.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "remote/LinuxMachineModel.h"
#include "remote/LinuxMachines.h"
#include "remote/LinuxSshMachines.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QAction>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

// The terminal of a Linux machine's window: a real shell of a real faifoengine behind a loopback
// sshd, in the real window. The daemon runs terminals on Linux only, so elsewhere the window has
// to say why there is none.
using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;

namespace {

void screenshot(QWidget* widget, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty() || widget == nullptr)
        return;
    auto& appearance = faifo::Appearance::instance();
    const auto before = appearance.mode();
    for (const auto mode : {faifo::Appearance::Mode::Dark, faifo::Appearance::Mode::Light}) {
        appearance.setMode(mode);
        QTest::qWait(300);
        const QString theme = mode == faifo::Appearance::Mode::Dark ? "-dark.png" : "-light.png";
        widget->grab().save(QDir(folder).filePath(name + theme));
    }
    appearance.setMode(before);
}

QAction* actionNamed(const QWidget& window, const QString& text) {
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == text)
            return action;
    return nullptr;
}

} // namespace

class MachineTerminalEndToEndTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(settings_.isValid() && home_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCode Tests"));
        QCoreApplication::setApplicationName(QStringLiteral("Machine Terminal"));
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void init() {
        fixture_ = std::make_unique<SshFixture>();
        if (!fixture_->start(true, false))
            QSKIP(qPrintable(fixture_->skip));
        fixture_->trust(fixture_->hostKey);
        QVERIFY(QDir().mkpath(fixture_->path("worktree")));
        worktree_ = QFileInfo(fixture_->path("worktree")).canonicalFilePath();
        QCOMPARE(QProcess::execute("git", {"-C", worktree_, "init", "-q", "-b", "work"}), 0);
        QCOMPARE(QProcess::execute("git", {"-C", worktree_, "-c", "user.name=Machine Test", "-c",
                                           "user.email=test@example.invalid", "commit", "-q",
                                           "--allow-empty", "-m", "Work"}),
                 0);
        daemon_ = std::make_unique<LoopbackDaemon>(*fixture_);
        daemon_->variables.insert("HOME", home_.path());
        QVERIFY(daemon_->start());
        SshMachineStore saved(fixture_->path("machines.json"));
        QVERIFY(saved.add({"fixture", {}, 0}));

        machines_ = std::make_unique<LinuxMachines>();
        connect(machines_.get(), &LinuxMachines::machinesChanged, this,
                [this](const QStringList& ids, const QStringList&) { listed_ = ids; });
        machines_->attachSshBackend(
            fixture_->path("machines.json"), [this](const SshTarget& target) {
                return std::make_unique<SshTunnelLink>(target, fixture_->options());
            });
        windows_ = std::make_unique<MachineWindows>(*machines_, [this](const WindowMachine& to) {
            auto* window = new MainWindow(theme_, to);
            window->setAttribute(Qt::WA_DeleteOnClose);
            window->useLinuxMachines(machines_.get());
            window->resize(1100, 760);
            return window;
        });
        mac_ = windows_->showThisMac();
        machines_->model()->requestConnect(machines_->model()->machines().first().id);
        openWindow();
    }

    void cleanup() {
        delete remote_.data();
        delete mac_.data();
        windows_.reset();
        machines_.reset();
        daemon_.reset();
        fixture_.reset();
        listed_.clear();
    }

    void aMachineWithoutTerminalsSaysSo() {
        if (remote_->windowMachine().daemon->hasFeature("pty/1"))
            QSKIP("This daemon runs terminals.");
        toggleTerminal();
        QVERIFY(remote_->statusBar()->currentMessage().contains("Update FaifoEngine"));
        // Above all, no shell of this computer instead.
        QVERIFY(remote_->findChildren<TerminalTab*>().isEmpty());
        QVERIFY(!actionNamed(*remote_, "Terminal")->isChecked());
    }

    void theShellOutlivesTheConnectionAndTheWindow() {
        if (!remote_->windowMachine().daemon->hasFeature("pty/1"))
            QSKIP("The daemon runs terminals on Linux only.");
        openShell();
        run("echo $((40+2)) in $PWD");
        QTRY_VERIFY_WITH_TIMEOUT(shows("42 in " + worktree_), patience);

        // The shell has the size of the window, before and after a change.
        const auto columns = [this] {
            static const QRegularExpression size("size-\\d+x(\\d+)-end");
            return size.match(tab()->view()->visibleText()).captured(1).toInt();
        };
        const QString ask = "clear; echo size-$(stty size | tr ' ' x)-end";
        run(ask);
        QTRY_VERIFY_WITH_TIMEOUT(columns() > 20, patience);
        const int before = columns();
        remote_->resize(1500, 900);
        QTRY_VERIFY_WITH_TIMEOUT((run(ask), QTest::qWait(300), columns() > before), patience);

        // Colours, a selection and a paste of two lines, which bash takes as one edit.
        run("clear; printf '\\033[31mred \\033[1;32mgreen\\033[0m plain\\n'");
        QTRY_VERIFY_WITH_TIMEOUT(shows("red green plain"), patience);
        screenshot(remote_, "machine-terminal");
        tab()->view()->selectAll();
        QVERIFY(tab()->view()->selectedText().contains("red green plain"));
        QGuiApplication::clipboard()->setText("echo pasted-$((1+1))");
        tab()->view()->pasteClipboard();
        run({});
        QTRY_VERIFY_WITH_TIMEOUT(shows("pasted-2"), patience);

        // More output than the daemon sends unacknowledged, or keeps.
        run("clear; seq 1 400000; echo all-$((1+2))");
        QTRY_VERIFY_WITH_TIMEOUT(shows("all-3"), 60'000);
        QVERIFY(shows("400000"));

        // The network goes away while a program runs, and comes back.
        run("clear; echo before-$((2+2)); sleep 2; echo late-$((3+4))");
        QTRY_VERIFY_WITH_TIMEOUT(shows("before-4"), patience);
        cutNetwork();
        auto* notice = tab()->findChild<QWidget*>("terminalNotice");
        QVERIFY(notice != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible(), patience);
        screenshot(remote_, "machine-terminal-reconnecting");
        // Typed at a terminal that cannot take it: it must not run later.
        run("echo wrong-$((5+5))");
        QTest::qWait(2'500);
        QVERIFY(shows("before-4") && !shows("late-7"));
        restoreNetwork();
        QTRY_VERIFY_WITH_TIMEOUT(shows("late-7"), 2 * patience);
        QTRY_VERIFY(!notice->isVisible());
        run("echo again-$((4+4))");
        QTRY_VERIFY_WITH_TIMEOUT(shows("again-8"), patience);
        QVERIFY(!shows("wrong-10"));

        // It goes away in the middle of more output than the machine keeps.
        run("clear; seq 1 2000000; echo end-$((2+3))");
        QTest::qWait(200);
        cutNetwork();
        QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible(), patience);
        QVERIFY(!shows("end-5"));
        restoreNetwork();
        QTRY_VERIFY_WITH_TIMEOUT(shows("end-5"), 60'000);
        QVERIFY(shows("2000000"));

        // The window closes, the shell does not: the next window offers it.
        run("clear; KEPT=still-here; echo kept-$((9+9))");
        QTRY_VERIFY_WITH_TIMEOUT(shows("kept-18"), patience);
        delete remote_.data();
        openWindow();
        if (QTest::currentTestFailed())
            return;
        toggleTerminal();
        QTRY_VERIFY_WITH_TIMEOUT(choice() != nullptr, patience);
        QCOMPARE(choice()->accessibleName(), worktree_);
        // All of it can be read without scrolling.
        QTRY_COMPARE(choice()->visibleRegion().boundingRect(), choice()->rect());
        QCOMPARE(choice()->height(), choice()->heightForWidth(choice()->width()));
        screenshot(remote_, "machine-terminals-left-running");
        openLeftShell();
        QTRY_VERIFY_WITH_TIMEOUT(shows("kept-18"), patience);
        run("echo $KEPT-$((6+7))");
        QTRY_VERIFY_WITH_TIMEOUT(shows("still-here-13"), patience);

        // Turning the terminal off closes its tab, and that ends the shell.
        toggleTerminal();
        QTRY_COMPARE_WITH_TIMEOUT(terminals(), 0, patience);
    }

    void aNewTerminalFromTheListOpensBesideTheOneShown() {
        if (!remote_->windowMachine().daemon->hasFeature("pty/1"))
            QSKIP("The daemon runs terminals on Linux only.");
        auto* agentView = remote_->findChild<QAction*>("agentWorkspaceAction");
        QVERIFY(agentView != nullptr);
        agentView->setChecked(false);
        openShell();
        if (QTest::currentTestFailed())
            return;
        const QPointer<TerminalTab> shown = tab();
        // Another window leaves a shell running.
        remote_->windowMachine().daemon->call(
            "pty.open", {{"path", worktree_}, {"rows", 24}, {"columns", 80}}, {}, -1,
            [daemon = remote_->windowMachine().daemon](const QJsonObject& result, const QString&) {
                daemon->call("pty.detach",
                             {{"terminal_id", result.value("terminal_id")},
                              {"attachment_id", result.value("attachment_id")}},
                             {}, -1, {});
            });
        QTRY_COMPARE_WITH_TIMEOUT(terminals(), 2, patience);
        remote_->findChild<QAction*>("machineTerminalsAction")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(choice() != nullptr, patience);
        remote_->findChild<QAbstractButton*>("machineTerminalNew")->click();
        QTRY_COMPARE_WITH_TIMEOUT(remote_->findChildren<TerminalTab*>().size(), 2, patience);
        QTRY_COMPARE_WITH_TIMEOUT(terminals(), 3, patience);
        QVERIFY(shown && shown->isRunning());
        for (const TerminalTab* one : remote_->findChildren<TerminalTab*>())
            QTRY_VERIFY_WITH_TIMEOUT(one->isRunning(), patience);
    }

    // Set FAIFOCODE_E2E_VIM to a vim that is not on the machine's PATH.
    void vimOutlivesTheConnectionAndTheWindow() {
        if (!remote_->windowMachine().daemon->hasFeature("pty/1"))
            QSKIP("The daemon runs terminals on Linux only.");
        const QString vim =
            qEnvironmentVariable("FAIFOCODE_E2E_VIM", QStandardPaths::findExecutable("vim"));
        if (vim.isEmpty())
            QSKIP("There is no vim.");
        QFile notes(worktree_ + "/notes.txt");
        QVERIFY(notes.open(QIODevice::WriteOnly));
        for (int line = 1; line <= 200; ++line)
            notes.write("note " + QByteArray::number(line) + '\n');
        notes.close();
        openShell();
        if (QTest::currentTestFailed())
            return;
        run(vim + " -u NONE -i NONE -n notes.txt");
        QTRY_VERIFY_WITH_TIMEOUT(shows("note 1") && !shows("ready>"), patience);
        type("G");
        QTRY_VERIFY_WITH_TIMEOUT(shows("note 200"), patience);
        type("oone\x1b");
        QTRY_VERIFY_WITH_TIMEOUT(shows("note 200") && shows("one"), patience);

        cutNetwork();
        auto* notice = tab()->findChild<QWidget*>("terminalNotice");
        QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible(), patience);
        restoreNetwork();
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), 2 * patience);
        type("otwo after the cut\x1b");
        QTRY_VERIFY_WITH_TIMEOUT(shows("two after the cut"), patience);

        // Another window has nothing of the screen: vim draws it again, in that window's size.
        delete remote_.data();
        openWindow();
        if (QTest::currentTestFailed())
            return;
        remote_->resize(1400, 860);
        toggleTerminal();
        openLeftShell();
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY_WITH_TIMEOUT(shows("note 200") && shows("two after the cut"), patience);
        screenshot(remote_, "machine-terminal-vim");
        type("othree in a new window\x1b");
        QTRY_VERIFY_WITH_TIMEOUT(shows("three in a new window"), patience);
        type(":w\r");
        const auto saved = [&notes] {
            QFile file(notes.fileName());
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QTRY_VERIFY_WITH_TIMEOUT(
            saved().endsWith("note 200\none\ntwo after the cut\nthree in a new window\n"),
            patience);
        // Leaving it brings back what was there before, without vim's text.
        type(":q\r");
        QTRY_VERIFY_WITH_TIMEOUT(shows("ready>") && !shows("note 200"), patience);
    }

  private:
    void openShell() {
        toggleTerminal();
        // The daemon starts the account's own shell. Whatever that is and says, go on in a bash
        // with a known prompt that writes no history.
        QTRY_VERIFY_WITH_TIMEOUT(tab() != nullptr && tab()->isRunning() &&
                                     !tab()->view()->visibleText().trimmed().isEmpty(),
                                 patience);
        run("exec env HISTFILE= PS1='rea''dy> ' bash --norc --noprofile");
        QTRY_VERIFY_WITH_TIMEOUT(shows("ready>"), patience);
    }
    void openLeftShell() {
        QTRY_VERIFY_WITH_TIMEOUT(choice() != nullptr, patience);
        remote_->findChild<QAbstractButton*>("machineTerminalOpen")->click();
        QTRY_VERIFY_WITH_TIMEOUT(tab() != nullptr && tab()->isRunning(), patience);
    }
    void openWindow() {
        QTRY_VERIFY_WITH_TIMEOUT(!listed_.isEmpty() && windows_->openMachine(listed_.first()),
                                 patience);
        remote_ = windows_->machineWindow(listed_.first());
        QVERIFY(remote_ != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(remote_->windowMachine().daemon->isReady(), patience);
        remote_->show();
        bool registered = false;
        remote_->windowMachine().daemon->call(
            "workspace.register", {{"path", worktree_}}, {}, -1,
            [&registered](const QJsonObject&, const QString& error) {
                registered = error.isEmpty();
            });
        QTRY_VERIFY_WITH_TIMEOUT(registered, patience);
        remote_->openFolder(worktree_);
        auto* agent = remote_->findChild<AgentWorkspaceView*>("agentWorkspaceView");
        QVERIFY(agent != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(agent->activePath(), worktree_, patience);
    }
    void toggleTerminal() {
        auto* action = actionNamed(*remote_, "Terminal");
        QVERIFY(action != nullptr && action->isEnabled());
        action->trigger();
    }
    [[nodiscard]] TerminalTab* tab() const { return remote_->findChild<TerminalTab*>(); }
    [[nodiscard]] bool shows(const QString& text) const {
        if (tab() == nullptr)
            return false;
        // Rows wrap where the window ends.
        return tab()->view()->visibleText().remove(u'\n').contains(text);
    }
    void run(const QString& command) const { type(command + '\r'); }
    void type(const QString& keys) const {
        for (const QChar key : keys)
            QTest::keyClick(tab()->view(), key.toLatin1());
    }
    [[nodiscard]] faifo::Choice* choice() const {
        return remote_->findChild<faifo::Choice*>("machineTerminalChoice");
    }
    // The tunnel dies, and the machine cannot be reached until restoreNetwork().
    void cutNetwork() {
        fixture_->sshd.kill();
        QVERIFY(fixture_->sshd.waitForFinished(5000));
        QProcess::execute("pkill", {"-KILL", "-f", fixture_->path("ssh_config")});
    }
    void restoreNetwork() {
        fixture_->sshd.start("/usr/sbin/sshd", {"-D", "-e", "-f", fixture_->path("sshd_config")});
        QVERIFY(fixture_->sshd.waitForStarted(5000));
    }
    [[nodiscard]] int terminals() {
        int count = -1;
        remote_->windowMachine().daemon->call(
            "pty.list", {}, {}, -1, [&count](const QJsonObject& result, const QString&) {
                count = int(result.value("terminals").toArray().size());
            });
        [[maybe_unused]] const bool answered =
            QTest::qWaitFor([&count] { return count >= 0; }, 5000);
        return count;
    }

    QTemporaryDir settings_;
    QTemporaryDir home_;
    ThemeManager theme_{*qApp};
    std::unique_ptr<SshFixture> fixture_;
    std::unique_ptr<LoopbackDaemon> daemon_;
    std::unique_ptr<LinuxMachines> machines_;
    std::unique_ptr<MachineWindows> windows_;
    QPointer<MainWindow> mac_;
    QPointer<MainWindow> remote_;
    QStringList listed_;
    QString worktree_;
};

QTEST_MAIN(MachineTerminalEndToEndTest)
#include "MachineTerminalEndToEndTest.moc"
