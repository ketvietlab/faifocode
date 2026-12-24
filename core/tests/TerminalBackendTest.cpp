// The contract of PtyBackend with a backend passed in from outside, such as one of another
// machine: a start that finishes later, a connection that comes and goes, close and detach.
#include "terminal/PtyBackend.h"
#include "terminal/PtyProcess.h"
#include "terminal/TerminalCommandMenu.h"
#include "terminal/TerminalNotice.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/AttentionBadge.h"
#include "terminal/notice/CommandNotice.h"
#include "terminal/notice/DesktopNotifier.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"

#include <QHelpEvent>
#include <QMenu>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QToolTip>
#include <QtTest>

#include <limits>
#include <memory>
#include <utility>

using namespace faifocode;

namespace {

// What happened to a backend, kept after the terminal that owned it is gone.
struct Log final {
    QStringList calls;
    QByteArray written;
    qsizetype room{std::numeric_limits<qsizetype>::max()}; // For input, all of a write or none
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
    void write(const QByteArray& bytes) override {
        if (bytes.size() > log_->room)
            return;
        log_->room -= bytes.size();
        log_->written += bytes;
    }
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

class CountingNotifier final : public DesktopNotifier {
  public:
    void post(const QString&, const CommandNotice&) override { ++posted; }
    void withdraw(const QString&) override {}

    int posted{0};
};

Attention badgeOf(const QTabWidget* tabs, const int index) {
    const auto* badge =
        dynamic_cast<AttentionBadge*>(tabs->tabBar()->tabButton(index, QTabBar::LeftSide));
    return badge == nullptr ? Attention::None : badge->attention();
}

// A command as a shell with integration prints it, up to its output.
QByteArray startOf(const QByteArray& command) {
    return "\x1b]133;A\a$ \x1b]133;B\a" + command + "\r\n\x1b]133;C;cmdline_url=" + command + "\a";
}
const QByteArray endAndPrompt("\x1b]133;D;0\a\x1b]133;A\a$ \x1b]133;B\a");

} // namespace

class TerminalBackendTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalBackendTest"));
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

    // Without its end marker, the shell would take every later key as pasted text.
    void aPasteIsTakenWholeOrNotAtAll_data() {
        QTest::addColumn<int>("room");
        QTest::addColumn<QByteArray>("written");
        const QByteArray paste("\x1b[200~rm a\nrm b\x1b[201~");
        QTest::newRow("fits") << int(paste.size()) << paste;
        QTest::newRow("no room for the end") << int(paste.size()) - 1 << QByteArray{};
        QTest::newRow("room for the text only") << 9 << QByteArray{};
    }
    void aPasteIsTakenWholeOrNotAtAll() {
        QFETCH(int, room);
        QFETCH(QByteArray, written);
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        emit remote.backend->outputReceived("\x1b[?2004h");
        remote.log->room = room;
        session.sendPaste("rm a\nrm b");
        QCOMPARE(remote.log->written, written);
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
        // The bookmark's line is gone. Only the commands of the old output are marked.
        const auto markOf = [&session](const int index) {
            return TerminalMark{session.lineAt(session.commands().at(index).promptRow),
                                TerminalMarkKind::Mark,
                                TerminalMarkOrigin::Command,
                                {}};
        };
        QCOMPARE(session.commands().size(), 2);
        QCOMPARE(session.marks().all(), (QList<TerminalMark>{markOf(0), markOf(1)}));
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

    // The numbers come from a connection. The parser would allocate whatever it was told.
    void theGridOfOldOutputHasLimits() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        session.resizeTerminal(30, 100);
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        const auto gridFor = [&](const int rows, const int columns) {
            emit remote.backend->replayReceived("x", {false, rows, columns});
            return QSize(session.columns(), session.rows());
        };
        // Just above the limits first: without them, the next sizes would take all memory.
        QCOMPARE(gridFor(1001, 2001), QSize(2000, 1000));
        constexpr int huge = std::numeric_limits<int>::max();
        QCOMPARE(gridFor(huge, 40), QSize(40, 1000));
        QCOMPARE(gridFor(10, huge), QSize(2000, 10));
        QCOMPARE(gridFor(1, 1), QSize(2, 2));
        // No size at all keeps the one before.
        for (const int none : {0, -1, std::numeric_limits<int>::min()}) {
            QCOMPARE(gridFor(none, none), QSize(2, 2));
            QCOMPARE(gridFor(none, 40), QSize(2, 2));
            QCOMPARE(gridFor(10, none), QSize(2, 2));
        }
        emit remote.backend->replayEnded();
        QCOMPARE(QSize(session.columns(), session.rows()), QSize(100, 30));

        // The view's own size comes back even when it is above them.
        session.resizeTerminal(20, 2100);
        QCOMPARE(gridFor(10, 40), QSize(40, 10));
        emit remote.backend->replayEnded();
        QCOMPARE(QSize(session.columns(), session.rows()), QSize(2100, 20));
    }

    void aLostTerminalClosesItsCommandWithoutSayingItFinished() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        emit remote.backend->outputReceived("$ make\r\n\x1b]133;C\abuilding\r\n");
        QVERIFY(session.commands().constLast().isRunning());
        QSignalSpy changed(&session, &TerminalSession::commandsChanged);
        QSignalSpy finished(&session, &TerminalSession::commandFinished);
        remote.backend->end("FaifoEngine restarted.");
        const TerminalCommand command = session.commands().constLast();
        QVERIFY(!command.isRunning());
        QVERIFY(!command.exitCode);
        QVERIFY(command.startedAt.isValid());
        QVERIFY(!command.finishedAtIsExact);
        QCOMPARE(changed.size(), 1);
        QVERIFY(finished.isEmpty());
    }

    // It may have ended hours before the connection came back and somebody read so.
    void aCommandThatEndedUnseenHasNoExactTime() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QList<TerminalCommand> finished;
        connect(&session, &TerminalSession::commandFinished, this,
                [&finished](const TerminalCommand& command) { finished.append(command); });
        const auto run = [&](const QByteArray& end, const bool missed) {
            finished.clear();
            emit remote.backend->outputReceived("$ make\r\n\x1b]133;C\a");
            if (missed) {
                emit remote.backend->replayReceived(end, {false, 24, 80});
                emit remote.backend->replayEnded();
            } else {
                emit remote.backend->outputReceived(end);
            }
        };
        run("\x1b]133;D;0\a", false);
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().finishedAtIsExact);

        // With the mark of its end, or only the next prompt.
        for (const QByteArray& end : {QByteArray("\x1b]133;D;0\a"), QByteArray("\x1b]133;A\a")}) {
            run(end, true);
            QCOMPARE(finished.size(), 1);
            QVERIFY(!finished.first().isRunning());
            QVERIFY(finished.first().startedAt.isValid());
            QVERIFY(!finished.first().finishedAtIsExact);
            QVERIFY(!session.commands().constLast().finishedAtIsExact);
        }

        // The shell itself ended meanwhile.
        run("bye\r\n", true);
        QVERIFY(finished.isEmpty());
        remote.backend->exit(0);
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().finishedAtIsExact);
    }

    // The time it was read is not the time it ended, so its block shows no time at all.
    void aBlockWithoutAnExactTimeShowsNoDuration() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        TerminalView view(session);
        view.resize(500, 260);
        view.show();
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        const auto toolTip = [&view] {
            QToolTip::hideText();
            if (!QTest::qWaitFor([] { return QToolTip::text().isEmpty(); }))
                return QStringLiteral("(still shown)");
            const QPoint at(4, 12);
            QHelpEvent help(QEvent::ToolTip, at, view.viewport()->mapToGlobal(at));
            QApplication::sendEvent(view.viewport(), &help);
            return QToolTip::text();
        };
        // The end of the first row, where the duration is.
        const auto label = [&view] {
            const QImage image = view.viewport()->grab().toImage();
            const qreal scale = image.devicePixelRatio();
            return image.copy(QRect(QPointF(300 * scale, 8 * scale).toPoint(),
                                    QSizeF(190 * scale, 14 * scale).toSize()));
        };
        const QByteArray hidden("\x1b[?25l");
        emit remote.backend->outputReceived(hidden);
        const QImage nothing = label();

        // Read as it happened: the time is there.
        emit remote.backend->outputReceived(startOf("make") + "built\r\n" + endAndPrompt);
        QVERIFY(session.commands().constFirst().hasDuration());
        QVERIFY(toolTip().contains(QStringLiteral("Succeeded · ")));
        QVERIFY(label() != nothing);

        // It ended while the connection was lost.
        session.reset();
        emit remote.backend->outputReceived(hidden + startOf("make"));
        QVERIFY(label() != nothing); // "Running"
        emit remote.backend->connectionLost();
        QTest::qWait(5);
        emit remote.backend->connectionRestored();
        emit remote.backend->replayReceived("built\r\n" + endAndPrompt, {false, 24, 80});
        emit remote.backend->replayEnded();
        TerminalCommand command = session.commands().constFirst();
        QVERIFY(command.startedAt.isValid() && !command.finishedAtIsExact);
        QVERIFY(!command.hasDuration());
        QCOMPARE(command.milliseconds(), 0);
        QVERIFY(toolTip().contains(QStringLiteral("Succeeded</p>")));
        QCOMPARE(label(), nothing);

        // It started unseen, and its end was seen.
        emit remote.backend->replayReceived(hidden + startOf("make"), {true, 24, 80});
        emit remote.backend->replayEnded();
        emit remote.backend->outputReceived("built\r\n" + endAndPrompt);
        command = session.commands().constFirst();
        QVERIFY(!command.startedAt.isValid() && command.finishedAtIsExact);
        QVERIFY(!command.hasDuration());
        QVERIFY(toolTip().contains(QStringLiteral("Succeeded</p>")));
        QCOMPARE(label(), nothing);
    }

    // Old output makes blocks, and blocks do nothing by themselves.
    void oldOutputActsOnNothing() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        TerminalView view(session);
        int hostRuns = 0;
        view.setCommandActions({{"Explain", [&hostRuns](const auto&) { ++hostRuns; }}});
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QSignalSpy finished(&session, &TerminalSession::commandFinished);
        QSignalSpy input(&session, &TerminalSession::inputGenerated);
        const QByteArray old = "\x1b[?2004h" + startOf("make") + "built\r\n" + endAndPrompt;
        for (int time = 0; time < 2; ++time) {
            emit remote.backend->replayReceived(old, {true, 24, 80});
            emit remote.backend->replayEnded();
            QCOMPARE(session.commands().size(), 1);
        }
        QCOMPARE(session.commandBlock(session.commands().constFirst().id)->output,
                 QString("built"));
        QVERIFY(finished.isEmpty());
        QVERIFY(input.isEmpty());
        QVERIFY(remote.log->written.isEmpty());
        QCOMPARE(hostRuns, 0);
    }

    void rerunNeedsATerminalThatTakesInput() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        TerminalView view(session);
        const auto item = [&] {
            QMenu menu;
            addTerminalCommandActions(&menu, view, session.commands().constFirst());
            const auto* rerun = menu.findChild<QAction*>("terminalRerunCommand");
            return rerun->text() + (rerun->isEnabled() ? "" : " -");
        };
        // Chosen anyway, as from a menu that was open when the state changed.
        const auto placed = [&] {
            remote.log->written.clear();
            view.rerunCommand(session.commands().constFirst().id);
            return std::exchange(remote.log->written, {});
        };
        const QString off("Re-run Command -");
        const QString disconnected("Re-run Command (Not Connected) -");
        const QByteArray old = startOf("make") + "built\r\n" + endAndPrompt;

        QVERIFY(session.start("/srv/repo"));
        session.feedOutput(old);
        QVERIFY(session.isOpening());
        QCOMPARE(item(), off);
        QCOMPARE(placed(), QByteArray());

        remote.backend->finishStart();
        QCOMPARE(item(), QString("Re-run Command"));
        QCOMPARE(placed(), QByteArray("make")); // At the prompt, without Return

        emit remote.backend->connectionLost();
        QCOMPARE(item(), disconnected);
        QCOMPARE(placed(), QByteArray());

        emit remote.backend->connectionRestored();
        emit remote.backend->replayReceived(old, {true, 24, 80});
        QCOMPARE(item(), disconnected);
        QCOMPARE(placed(), QByteArray());

        emit remote.backend->replayEnded();
        QCOMPARE(item(), QString("Re-run Command"));
        QCOMPARE(placed(), QByteArray("make"));

        remote.backend->exit(0);
        QCOMPARE(item(), off);
        QCOMPARE(placed(), QByteArray());
    }

    void inputIsTakenOnlyWhileConnectedAndUpToDate() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(!session.takesInput());
        QVERIFY(session.start("/srv/repo"));
        QVERIFY(session.isOpening());
        QVERIFY(!session.takesInput());
        // Already true for whoever is told.
        QList<bool> whenTold;
        const auto note = [&] { whenTold.append(session.takesInput()); };
        connect(&session, &TerminalSession::started, this, note);
        connect(&session, &TerminalSession::connectionLost, this, note);
        connect(&session, &TerminalSession::connectionRestored, this, note);
        remote.backend->finishStart();
        QVERIFY(session.takesInput());
        emit remote.backend->connectionLost();
        QVERIFY(session.isRunning());
        QVERIFY(!session.takesInput());
        emit remote.backend->connectionRestored();
        QCOMPARE(whenTold, (QList<bool>{true, false, true}));
        emit remote.backend->replayReceived("old", {false, 24, 80});
        QVERIFY(!session.takesInput());
        emit remote.backend->replayEnded();
        QVERIFY(session.takesInput());
        remote.backend->exit(0);
        QVERIFY(!session.takesInput());

        // Lost for good while disconnected; the next shell is connected again.
        QVERIFY(session.restart());
        remote.backend->finishStart();
        emit remote.backend->connectionLost();
        remote.backend->end("It was closed.");
        QVERIFY(!session.takesInput());
        QVERIFY(session.restart());
        QVERIFY(!session.takesInput());
        remote.backend->finishStart();
        QVERIFY(session.takesInput());
    }

    void aShellOfThisComputerTakesInputWhileItRuns() {
        TerminalSession session;
        QVERIFY(!session.takesInput());
        QVERIFY(session.start(QDir::tempPath()));
        QVERIFY(session.takesInput());
        session.stop();
        QCOMPARE(session.takesInput(), session.isRunning());
    }

    void missedOutputRingsOnce() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        QSignalSpy bell(&session, &TerminalSession::bellRequested);
        emit remote.backend->replayReceived("one\a\a\r\n", {false, 24, 80});
        emit remote.backend->replayReceived("two\a\r\n", {false, 24, 80});
        QVERIFY(bell.isEmpty());
        emit remote.backend->replayEnded();
        QCOMPARE(bell.size(), 1);
        emit remote.backend->replayReceived("three\r\n", {false, 24, 80});
        emit remote.backend->replayEnded();
        QCOMPARE(bell.size(), 1);
    }

    // It is not known how long a missed command ran, so it is not reported as a long one.
    void missedOutputMakesOneBellBadgeAtMost() {
        CountingNotifier notifier;
        DesktopNotifier::setShared(&notifier);
        CommandNoticeStore::shared().setSettings({CommandNoticeSettings::Mode::Notify, 1});
        const auto restore = qScopeGuard([] {
            DesktopNotifier::setShared(nullptr);
            QSettings().clear();
            CommandNoticeStore::shared().reload();
        });
        TerminalPanel panel(nullptr, [] {
            Remote remote;
            return std::unique_ptr<PtyBackend>(std::move(remote.owned));
        });
        panel.enableCommandNotices();
        Remote missed;
        Remote seen;
        panel.open("/srv/one", std::move(missed.owned));
        panel.open("/srv/two", std::move(seen.owned));
        QTRY_COMPARE(seen.log->calls.size(), 1);
        QTRY_COMPARE(missed.log->calls.size(), 1);
        const auto* tabs = panel.findChild<QTabWidget*>("terminalPanelTabs");
        for (RemoteBackend* backend : {missed.backend, seen.backend}) {
            backend->finishStart();
            emit backend->outputReceived(startOf("make"));
        }
        QTest::qWait(1100);

        emit seen.backend->outputReceived(endAndPrompt);
        QCOMPARE(badgeOf(tabs, 1), Attention::Succeeded);
        QCOMPARE(notifier.posted, 1);
        emit missed.backend->replayReceived(endAndPrompt, {false, 24, 80});
        emit missed.backend->replayEnded();
        QCOMPARE(badgeOf(tabs, 0), Attention::None);

        emit missed.backend->replayReceived("old\a\r\n", {true, 24, 80});
        emit missed.backend->replayEnded();
        QCOMPARE(badgeOf(tabs, 0), Attention::None);
        emit missed.backend->replayReceived("new\a\a\r\n", {false, 24, 80});
        emit missed.backend->replayEnded();
        QCOMPARE(badgeOf(tabs, 0), Attention::Bell);
        QCOMPARE(notifier.posted, 1);
    }

    void startingOverNeverShowsAnEmptyScreen() {
        Remote remote;
        TerminalSession session(nullptr, std::move(remote.owned));
        QVERIFY(session.start("/srv/repo"));
        remote.backend->finishStart();
        emit remote.backend->outputReceived("before");
        QStringList shown;
        connect(&session, &TerminalSession::contentChanged, this,
                [&] { shown.append(session.lineText(0)); });
        emit remote.backend->replayReceived("\x1b[0m", {true, 24, 80});
        emit remote.backend->replayReceived("after", {false, 24, 80});
        QCOMPARE(shown, QStringList());
        emit remote.backend->replayEnded();
        QCOMPARE(shown, QStringList{"after"});
        // The user's own reset still shows at once.
        session.reset();
        QCOMPARE(shown.size(), 2);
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

    void aCommandAndASelectionNameTheMachine() {
        const QByteArray ran = "\x1b]133;A\x07$ \x1b]133;B\x07ls\r\n\x1b]133;C\x07one\r\n"
                               "\x1b]133;D;0\x07\x1b]133;A\x07$ \x1b]133;B\x07";
        const auto machines = [&ran](TerminalSession& session) {
            TerminalView view(session);
            session.feedOutput(ran);
            const quint64 id = session.commands().constLast().id;
            const auto block = session.commandBlock(id);
            view.selectCommandOutput(id);
            const auto selection = view.selection();
            return block && selection ? QStringList{block->machine, selection->machine}
                                      : QStringList();
        };
        Remote remote;
        TerminalSession there(nullptr, std::move(remote.owned));
        QCOMPARE(machines(there), (QStringList{"devbox", "devbox"}));
        TerminalSession here;
        QCOMPARE(machines(here), (QStringList{"", ""}));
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
