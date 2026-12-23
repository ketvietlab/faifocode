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
    void resize(int, int) override {}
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
        emit remote.backend->connectionRestored();
        QVERIFY(!notice->isVisible());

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
