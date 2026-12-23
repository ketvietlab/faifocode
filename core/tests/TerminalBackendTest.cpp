// The contract of PtyBackend with a backend passed in from outside, such as one of another
// machine: a start that finishes later, a connection that comes and goes, close and detach.
#include "terminal/PtyBackend.h"
#include "terminal/PtyProcess.h"
#include "terminal/TerminalNotice.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"

#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QtTest>

#include <memory>
#include <utility>

using namespace faifocode;

namespace {

// What happened to a backend, kept after the terminal that owned it is gone.
struct Log final {
    QStringList calls;
    QByteArray written;
    QString command;
    QList<QSize> sizes; // Columns by rows
};

class RemoteBackend final : public PtyBackend {
  public:
    explicit RemoteBackend(std::shared_ptr<Log> log) : log_(std::move(log)) {}

    [[nodiscard]] bool isRunning() const noexcept override { return running_; }
    [[nodiscard]] QString machineName() const override { return QStringLiteral("devbox"); }
    bool start(const QString& directory, int, int, QString&) override {
        log_->calls.append("start " + directory);
        log_->command = launch_.command;
        return true;
    }
    void write(const QByteArray& bytes) override { log_->written += bytes; }
    void resize(int rows, int columns) override { log_->sizes.append(QSize(columns, rows)); }
    void stop() override {
        log_->calls.append("stop");
        running_ = false;
    }
    void detach() override {
        log_->calls.append("detach");
        running_ = false;
    }

    void finishStart() {
        running_ = true;
        emit started();
    }
    void end(const QString& reason) {
        running_ = false;
        emit failed(reason);
    }
    void exit(int code) {
        running_ = false;
        emit exited(code);
    }
    void lateExit(int code) { emit exited(code); }

  private:
    std::shared_ptr<Log> log_;
    bool running_{false};
};

struct Remote final {
    std::shared_ptr<Log> log{std::make_shared<Log>()};
    std::unique_ptr<RemoteBackend> owned{std::make_unique<RemoteBackend>(log)};
    RemoteBackend* backend{owned.get()};
};

} // namespace

class TerminalBackendTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
#if !defined(Q_OS_WIN)
        qputenv("SHELL", "/bin/sh");
#endif
    }

    void aLocalShellStartsBeforeStartReturns() {
        PtyProcess process;
        QSignalSpy started(&process, &PtyProcess::started);
        QSignalSpy opening(&process, &PtyProcess::opening);
        QVERIFY(process.machineName().isEmpty());
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        QVERIFY(process.isRunning());
        QVERIFY(!process.isOpening());
        QCOMPARE(started.size(), 1);
        QVERIFY(opening.isEmpty());
        // A second start keeps the shell and announces nothing.
        QVERIFY(process.start(QDir::tempPath(), 24, 80));
        QCOMPARE(started.size(), 1);
    }

    void aStartFinishesLaterOnce() {
        Remote remote;
        PtyProcess process(nullptr, std::move(remote.owned));
        bool runningWhenTold = false;
        int starts = 0;
        connect(&process, &PtyProcess::started, this, [&] {
            ++starts;
            runningWhenTold = process.isRunning();
        });
        QSignalSpy opening(&process, &PtyProcess::opening);
        QVERIFY(process.start("/srv/repo", 24, 80));
        QCOMPARE(opening.size(), 1);
        QVERIFY(process.isOpening());
        QVERIFY(!process.isRunning());
        QCOMPARE(starts, 0);
        // Not asked twice while the first request is on its way.
        QVERIFY(process.start("/srv/repo", 24, 80));
        QCOMPARE(remote.log->calls, QStringList{"start /srv/repo"});

        remote.backend->finishStart();
        QCOMPARE(starts, 1);
        QVERIFY(runningWhenTold);
        QVERIFY(!process.isOpening());
    }

    void inputWhileOpeningIsDropped() {
        Remote remote;
        PtyProcess process(nullptr, std::move(remote.owned));
        QVERIFY(process.start("/srv/repo", 24, 80));
        process.send("rm -r build\r");
        remote.backend->finishStart();
        QVERIFY(remote.log->written.isEmpty());
        process.send("ls\r");
        QCOMPARE(remote.log->written, QByteArray("ls\r"));
    }

    void aLateFailureEndsTheStart() {
        Remote remote;
        PtyProcess process(nullptr, std::move(remote.owned));
        QSignalSpy failed(&process, &PtyProcess::failed);
        QSignalSpy started(&process, &PtyProcess::started);
        QVERIFY(process.start("/srv/repo", 24, 80));
        remote.backend->end("No room.");
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().toString(), QString("No room."));
        QVERIFY(!process.isOpening());
        QVERIFY(started.isEmpty());
        // It can be tried again.
        QVERIFY(process.start("/srv/repo", 24, 80));
        QCOMPARE(remote.log->calls.size(), 2);
    }

    void theExitOfThePreviousSessionDoesNotCount() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QSignalSpy exited(&session, &TerminalSession::exited);
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QVERIFY(session.restart());
        QVERIFY(session.isOpening());
        remote.backend->lateExit(1);
        QVERIFY(exited.isEmpty());
        remote.backend->finishStart();
        remote.backend->exit(3);
        QCOMPARE(exited.size(), 1);
        QCOMPARE(exited.first().first().toInt(), 3);
    }

    // A backend acknowledges output after `emit`: by then the parser must have read it.
    void outputIsParsedWhenEmitReturns() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        const QByteArray sent("hello from devbox");
        const char* parsed = nullptr;
        connect(&session, &TerminalSession::outputReceived, this,
                [&parsed](const QByteArray& bytes) { parsed = bytes.constData(); });
        emit remote.backend->outputReceived(sent);
        QCOMPARE(session.lineText(0), QString::fromLatin1(sent));
        // The same buffer all the way: nothing on the way copies the output.
        QCOMPARE(static_cast<const void*>(parsed), static_cast<const void*>(sent.constData()));
    }

    void oldOutputIsNotAnswered() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        // A slot may ask for the paste mode while the parser reads.
        connect(&session, &TerminalSession::titleChanged, this,
                [&session] { QVERIFY(!session.bracketedPasteEnabled()); });
        const QByteArray query("\x1b]2;title\x1b\\\x1b[6n");
        emit remote.backend->replayReceived(query, {false, 24, 80});
        QVERIFY(remote.log->written.isEmpty());
        // What the user types between two pieces is not an answer.
        session.sendBytes("ls");
        session.sendCodepoint('\r', VTERM_MOD_NONE);
        QCOMPARE(remote.log->written, QByteArray("ls\r"));
        emit remote.backend->replayEnded();
        emit remote.backend->outputReceived(query);
        QCOMPARE(remote.log->written, QByteArray("ls\r\x1b[1;1R"));
    }

    // The daemon sends what it still has from its beginning, to a terminal that may have shown
    // something else or stopped inside a sequence.
    void aReplayFromTheStartReplacesTheScreenQuietly() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QByteArray lines;
        for (int line = 0; line < 60; ++line)
            lines += "before\r\n";
        emit remote.backend->outputReceived(lines);
        session.marks().add({session.lineAt(50), TerminalMarkKind::Bookmark, {}, "here"});
        emit remote.backend->outputReceived("\x1b[?1049hfull screen\x1b]2;cut");
        QVERIFY(session.alternateScreen());

        QSignalSpy bell(&session, &TerminalSession::bellRequested);
        QSignalSpy screen(&session, &TerminalSession::alternateScreenChanged);
        QList<TerminalCommand> finished;
        connect(&session, &TerminalSession::commandFinished, this,
                [&finished](const TerminalCommand& command) { finished.append(command); });
        emit remote.backend->replayReceived("\x1b]7;file:///srv/repo/src\x1b\\", {true, 24, 80});
        emit remote.backend->replayReceived("\x1b]133;A\a$ \x1b]133;B\amake\r\n\x1b]133;C\a"
                                            "done\a\r\n\x1b]133;D;2\a"
                                            "\x1b]133;A\a$ \x1b]133;B\atop\r\n\x1b]133;C\a",
                                            {false, 24, 80});
        emit remote.backend->replayEnded();
        QVERIFY(!session.alternateScreen());
        QCOMPARE(screen.size(), 1);
        QCOMPARE(session.historyLineCount(), 0);
        QVERIFY(session.marks().all().isEmpty()); // Its line is gone.
        QCOMPARE(session.lineText(0), QString("$ make"));
        QCOMPARE(session.currentDirectory(), QString("/srv/repo/src"));
        QVERIFY(bell.isEmpty());
        QVERIFY(finished.isEmpty());
        const QVector<TerminalCommand> commands = session.commands();
        QCOMPARE(commands.size(), 2);
        QCOMPARE(commands.first().exitCode, std::optional<int>(2));
        QVERIFY(!commands.first().isRunning());
        QVERIFY(!commands.first().startedAt.isValid());

        // It ends while this window watches, which cannot say how long it ran.
        QVERIFY(commands.last().isRunning());
        emit remote.backend->outputReceived("\a\x1b]133;D;0\a");
        QCOMPARE(bell.size(), 1);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.first().command, QString("top"));
        QVERIFY(!finished.first().startedAt.isValid());
        QVERIFY(!finished.first().isRunning());
    }

    void missedOutputStillTellsWhatEnded() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QSignalSpy bell(&session, &TerminalSession::bellRequested);
        QList<TerminalCommand> finished;
        connect(&session, &TerminalSession::commandFinished, this,
                [&finished](const TerminalCommand& command) { finished.append(command); });
        emit remote.backend->outputReceived("$ make\r\n\x1b]133;C\a");
        emit remote.backend->connectionLost();
        emit remote.backend->connectionRestored();
        emit remote.backend->replayReceived("built\a\r\n\x1b]133;D;0\a", {false, 24, 80});
        emit remote.backend->replayEnded();
        QCOMPARE(session.lineText(0), QString("$ make"));
        QCOMPARE(session.lineText(1), QString("built"));
        QCOMPARE(bell.size(), 1);
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().startedAt.isValid());
    }

    void oldOutputIsReadInItsOwnGrid() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        session.resizeTerminal(30, 100);
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        remote.log->sizes.clear();
        QSignalSpy content(&session, &TerminalSession::contentChanged);
        QSignalSpy size(&session, &TerminalSession::sizeChanged);
        // The last column of the grid it was written for.
        emit remote.backend->replayReceived("\x1b[1;40Hx\x1b[2;1Hnext", {false, 10, 40});
        QCOMPARE(session.columns(), 40);
        QCOMPARE(session.lineText(0).size(), 40);
        QVERIFY(remote.log->sizes.isEmpty());
        // The window is resized meanwhile: the program hears of it at once.
        session.resizeTerminal(32, 120);
        QCOMPARE(remote.log->sizes, QList<QSize>{QSize(120, 32)});
        QCOMPARE(session.columns(), 40);
        QVERIFY(content.isEmpty());
        emit remote.backend->replayEnded();
        QCOMPARE(session.columns(), 120);
        QCOMPARE(session.rows(), 32);
        QCOMPARE(remote.log->sizes.size(), 1);
        QCOMPARE(content.size(), 1);
        QCOMPARE(size.size(), 1);
        QCOMPARE(size.first(), (QVariantList{32, 120}));

        // A connection that ends inside a replay leaves the view's grid as well.
        emit remote.backend->replayReceived("old", {false, 10, 40});
        remote.backend->end("It was closed.");
        QCOMPARE(session.columns(), 120);
    }

    void aDirectoryOfAnotherHostIsUnknown() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        QCOMPARE(session.machineName(), QString("devbox"));
        remote.backend->finishStart();
        emit remote.backend->outputReceived("\x1b]7;file:///srv/repo/a%20b\a");
        QCOMPARE(session.currentDirectory(), QString("/srv/repo/a b"));
        // Even this computer's name: the shell is not here.
        emit remote.backend->outputReceived("\x1b]7;file://" +
                                            QSysInfo::machineHostName().toUtf8() + "/srv/repo\a");
        QCOMPARE(session.currentDirectory(), QString());
    }

    void closingATabStopsAndDestroyingItDetaches() {
        QList<std::shared_ptr<Log>> logs;
        auto panel = std::make_unique<TerminalPanel>(nullptr, [&logs] {
            Remote remote;
            logs.append(remote.log);
            return std::unique_ptr<PtyBackend>(std::move(remote.owned));
        });
        panel->start("/srv/repo");
        QTRY_COMPARE(logs.value(0)->calls.size(), 1);
        panel->typeTextInNewTab("ls");
        QCOMPARE(logs.size(), 2);
        QTRY_COMPARE(logs.at(1)->calls.size(), 1);

        auto* tabs = panel->findChild<QTabWidget*>("terminalPanelTabs");
        QCOMPARE(tabs->count(), 2);
        emit tabs->tabCloseRequested(1);
        QCOMPARE(logs.at(1)->calls.value(1), QStringLiteral("stop"));
        panel.reset();
        QCOMPARE(logs.at(0)->calls.value(1), QStringLiteral("detach"));
        QVERIFY(!logs.at(0)->calls.contains("stop"));
    }

    void anExistingTerminalReplacesAnUnusedTab() {
        TerminalPanel panel(nullptr, [] {
            Remote remote;
            return std::unique_ptr<PtyBackend>(std::move(remote.owned));
        });
        auto* tabs = panel.findChild<QTabWidget*>("terminalPanelTabs");
        Remote first;
        panel.open("/srv/one", std::move(first.owned));
        QCOMPARE(tabs->count(), 1);
        QTRY_COMPARE(first.log->calls, QStringList{"start /srv/one"});
        Remote second;
        panel.open("/srv/two", std::move(second.owned));
        QCOMPARE(tabs->count(), 2);
        QTRY_COMPARE(second.log->calls, QStringList{"start /srv/two"});
        QCOMPARE(tabs->tabText(0), QString("one"));
        QCOMPARE(tabs->tabText(1), QString("two"));
    }

    void aFileOfThisComputerIsNotRunThere() {
        Remote remote;
        TerminalTab tab("/srv/repo", "/opt/script.sh", nullptr, std::move(remote.owned));
        tab.start();
        QTRY_COMPARE(remote.log->calls.size(), 1);
        remote.backend->finishStart();
        QTest::qWait(300);
        QVERIFY(remote.log->written.isEmpty());
    }

    void theTabSaysWhyItTakesNoInput() {
        Remote remote;
        TerminalTab tab("/srv/repo", {}, nullptr, std::move(remote.owned));
        tab.resize(640, 400);
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));
        auto* notice = tab.findChild<TerminalNotice*>("terminalNotice");
        QVERIFY(notice != nullptr);
        auto* banner = notice->findChild<faifo::Banner*>();
        const QRect view = tab.view()->geometry();
        tab.start();
        QTRY_VERIFY(notice->isVisible());
        QCOMPARE(banner->title(), QString("Opening a terminal on devbox"));
        remote.backend->finishStart();
        QVERIFY(!notice->isVisible());

        QSignalSpy exited(&tab, &TerminalTab::exited);
        emit remote.backend->connectionLost();
        QVERIFY(tab.isRunning());
        QTRY_VERIFY(notice->isVisible());
        QCOMPARE(banner->title(), QString("Reconnecting to devbox"));
        // It lies over the terminal, whose grid stays as it was.
        QCOMPARE(tab.view()->geometry(), view);
        QCOMPARE(tab.title(), QString("repo"));
        QCOMPARE(notice->y(), 0);
        emit remote.backend->connectionRestored();
        QVERIFY(!notice->isVisible());

        // The rows at the cursor can still be read, wherever it is.
        emit remote.backend->outputReceived("latest");
        emit remote.backend->connectionLost();
        QTRY_VERIFY(notice->isVisible());
        QCOMPARE(notice->geometry().bottom(), tab.rect().bottom());
        QVERIFY(notice->y() > tab.height() / 2);
        emit remote.backend->connectionRestored();
        emit remote.backend->outputReceived("\x1b[999;1Hlatest");
        emit remote.backend->connectionLost();
        QTRY_VERIFY(notice->isVisible());
        QCOMPARE(notice->y(), 0);
        QVERIFY(notice->height() < tab.height() / 2);
        emit remote.backend->connectionRestored();

        // A connection that is back at once shows nothing.
        emit remote.backend->connectionLost();
        emit remote.backend->connectionRestored();
        QTest::qWait(800);
        QVERIFY(!notice->isVisible());

        remote.backend->end("FaifoEngine restarted.");
        QVERIFY(notice->isVisible());
        QCOMPARE(banner->message(), QString("FaifoEngine restarted."));
        QCOMPARE(tab.title(), QString("Ended"));
        QVERIFY(exited.isEmpty());

        auto* restart = tab.findChild<QAbstractButton*>("terminalNoticeRestart");
        QVERIFY(restart != nullptr && restart->isVisible());
        restart->click();
        QCOMPARE(remote.log->calls, (QStringList{"start /srv/repo", "stop", "start /srv/repo"}));
        QVERIFY(!notice->isVisible());
    }

    void aTerminalOfThisComputerHasNoNotice() {
        TerminalTab tab(QDir::tempPath());
        QVERIFY(tab.findChild<TerminalNotice*>() == nullptr);
    }
};

QTEST_MAIN(TerminalBackendTest)
#include "TerminalBackendTest.moc"
