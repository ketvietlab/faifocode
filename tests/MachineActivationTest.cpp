// Coming back to the application while a machine's window has files open (ADR 0144): the window
// asks the machine about each of them, and anything may close while it waits.
#include "app/MainWindow.h"
#include "daemon/FakeSshLink.h"
#include "editor/EditorWidget.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"

#include <QCryptographicHash>
#include <QFile>
#include <QGuiApplication>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>
#include <QtTest>

#include <functional>
#include <memory>

using namespace faifocode;

namespace {

bool isActive() { return QGuiApplication::applicationState() == Qt::ApplicationActive; }

// The application loses its focused window: a new one goes away before its focus arrives. The
// window under test has to have the focus first, or it would take it afterwards.
bool leaveApplication() {
    if (!QTest::qWaitFor([] { return isActive() && QGuiApplication::focusWindow() != nullptr; }))
        return false;
    auto passing = std::make_unique<QWidget>();
    passing->show();
    passing.reset();
    return QTest::qWaitFor([] { return !isActive(); });
}

EditorWidget* editorOf(const QWidget& window, const QString& path) {
    for (auto* editor : window.findChildren<EditorWidget*>())
        if (editor->document().filePath() == path)
            return editor;
    return nullptr;
}

// A window of a machine whose daemon is a stand-in. Every file there has the same content.
struct OpenMachine {
    static constexpr auto notes = "/home/dev/app/notes.md";
    static constexpr auto plan = "/home/dev/app/plan.md";

    QTemporaryDir directory;
    QString name{QStringLiteral("faifocode-activation-%1").arg(QCoreApplication::applicationPid())};
    remote::ssh::testing::FakeDaemon daemon{name};
    std::unique_ptr<remote::ssh::SshMachineStore> store;
    std::unique_ptr<remote::ssh::SshMachineBackend> backend;
    ThemeManager theme{*qApp};
    std::unique_ptr<MainWindow> window;

    void write(const QByteArray& content) {
        const auto digest = QString::fromLatin1(
            QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
        daemon.answers["fs.stat"] = {
            {"ok", true}, {"exists", true}, {"size", content.size()}, {"sha256", digest}};
        daemon.answers["fs.read"] = {{"ok", true},
                                     {"content_base64", QString::fromLatin1(content.toBase64())},
                                     {"sha256", digest}};
    }
    // Opens both files, then leaves the application.
    bool start() {
        daemon.features.append(QStringLiteral("fs/1"));
        write("before\n");
        const remote::ssh::SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<remote::ssh::SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        backend = std::make_unique<remote::ssh::SshMachineBackend>(
            target, store.get(), std::make_unique<remote::ssh::testing::FakeLink>(name));
        backend->connectToHost();
        if (!QTest::qWaitFor([this] {
                return backend->connectionState() ==
                       remote::MachineBackend::ConnectionState::Connected;
            }))
            return false;
        window = std::make_unique<MainWindow>(
            theme, WindowMachine{"fp-activation", "devbox", backend->daemonClient()});
        window->show();
        emit window->findChild<ActivityBar*>()->modeRequested(ActivityBar::Mode::Explorer);
        window->openFile(notes);
        window->openFile(plan);
        return editorOf(*window, notes) != nullptr && editorOf(*window, plan) != nullptr &&
               leaveApplication();
    }
    [[nodiscard]] qsizetype asked(const QString& type) const { return daemon.requests.count(type); }
};

// Runs `step` once, from the event loop in which the window waits for the held answer.
class WhileWaiting final : public QObject {
  public:
    WhileWaiting(remote::ssh::testing::FakeDaemon& daemon, std::function<void()> step) {
        timer_.setInterval(0);
        connect(&timer_, &QTimer::timeout, this, [this, &daemon, step = std::move(step)] {
            if (daemon.held.isEmpty())
                return;
            timer_.stop();
            step();
            done = true;
        });
        timer_.start();
    }
    bool done{false};

  private:
    QTimer timer_;
};

} // namespace

class MachineActivationTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("conversation-worktrees.sqlite").toUtf8());
        // Never the engine this computer may be running.
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    // A notice takes the focus as the application becomes active, and goes away while the machine
    // is asked. Qt must be done with it by then.
    void theFocusedWindowMayCloseWhileTheMachineIsAsked() {
        OpenMachine machine;
        QVERIFY(machine.start());
        machine.daemon.heldOperation = "fs.stat";

        QPointer<QWidget> notice = new QWidget;
        notice->winId();
        bool told = false;
        connect(notice->windowHandle(), &QWindow::activeChanged, this, [&told] { told = true; });
        bool toldBeforeClosing = false;
        WhileWaiting waiting(machine.daemon, [&] {
            toldBeforeClosing = told;
            delete notice.data();
            machine.daemon.release();
        });
        notice->show();
        QTRY_VERIFY(waiting.done);
        QVERIFY(toldBeforeClosing);
        QVERIFY(notice.isNull());
        QTRY_COMPARE(machine.asked("fs.stat"), 2);
    }

    void aTabMayCloseWhileTheMachineAnswers_data() {
        QTest::addColumn<QString>("held");
        QTest::newRow("asked whether it changed") << "fs.stat";
        QTest::newRow("reading it again") << "fs.read";
    }

    void aTabMayCloseWhileTheMachineAnswers() {
        QFETCH(QString, held);
        OpenMachine machine;
        QVERIFY(machine.start());
        machine.write("after\n");
        machine.daemon.heldOperation = held;
        WhileWaiting waiting(machine.daemon, [&machine] {
            delete editorOf(*machine.window, OpenMachine::notes);
            machine.daemon.release();
        });
        machine.window->activateWindow();
        QTRY_VERIFY(waiting.done);
        QCOMPARE(editorOf(*machine.window, OpenMachine::notes), nullptr);
        // The other tab still gets its turn.
        QTRY_COMPARE(editorOf(*machine.window, OpenMachine::plan)->text(), QByteArray("after\n"));
    }

    void theWindowMayCloseWhileTheMachineAnswers_data() {
        aTabMayCloseWhileTheMachineAnswers_data();
    }

    void theWindowMayCloseWhileTheMachineAnswers() {
        QFETCH(QString, held);
        OpenMachine machine;
        QVERIFY(machine.start());
        machine.write("after\n");
        machine.daemon.heldOperation = held;
        WhileWaiting waiting(machine.daemon, [&machine] { machine.window.reset(); });
        machine.window->activateWindow();
        QTRY_VERIFY(waiting.done);
        // Nothing waits for the machine any more, and a late answer finds nobody.
        const auto asked = machine.daemon.requests.count(held);
        machine.daemon.release();
        QTest::qWait(50);
        QCOMPARE(machine.daemon.requests.count(held), asked);
    }

    // Coming back again while the machine is still being asked waits for its turn.
    void activationsDoNotOverlap() {
        OpenMachine machine;
        QVERIFY(machine.start());
        machine.daemon.heldOperation = "fs.stat";
        qsizetype askedMeanwhile = 0;
        bool cameBack = true;
        WhileWaiting waiting(machine.daemon, [&] {
            for (int time = 0; time < 2; ++time) {
                cameBack = cameBack && leaveApplication();
                machine.window->activateWindow();
                cameBack = cameBack && QTest::qWaitFor([] { return isActive(); });
                QTest::qWait(50);
            }
            askedMeanwhile = machine.asked("fs.stat");
            // Changed after this file was asked about: only the next turn sees it.
            machine.daemon.release();
            machine.write("after\n");
        });
        machine.window->activateWindow();
        QTRY_VERIFY(waiting.done);
        QVERIFY(cameBack);
        QCOMPARE(askedMeanwhile, 1);
        // Both files once for the first time, and once more for the two that came meanwhile.
        QTRY_COMPARE(editorOf(*machine.window, OpenMachine::notes)->text(), QByteArray("after\n"));
        QTRY_COMPARE(machine.asked("fs.stat"), 4);
        QTest::qWait(50);
        QCOMPARE(machine.asked("fs.stat"), 4);
    }

    void aMachinesFileIsReadAgain() {
        OpenMachine machine;
        QVERIFY(machine.start());
        machine.write("after\n");
        QTest::qWait(50);
        QCOMPARE(editorOf(*machine.window, OpenMachine::notes)->text(), QByteArray("before\n"));
        machine.window->activateWindow();
        QTRY_COMPARE(editorOf(*machine.window, OpenMachine::notes)->text(), QByteArray("after\n"));
        QTRY_COMPARE(editorOf(*machine.window, OpenMachine::plan)->text(), QByteArray("after\n"));
    }

    void aFileOfThisComputerIsReadAgain() {
        QTemporaryDir folder;
        const QString path = QFileInfo(folder.path()).canonicalFilePath() + "/notes.md";
        const auto write = [&path](const QByteArray& content) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   file.write(content) == content.size();
        };
        QVERIFY(write("before\n"));
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.show();
        emit window.findChild<ActivityBar*>()->modeRequested(ActivityBar::Mode::Explorer);
        window.openFile(path);
        QVERIFY(editorOf(window, path) != nullptr);
        QVERIFY(leaveApplication());
        QVERIFY(write("after\n"));
        QTest::qWait(50);
        QCOMPARE(editorOf(window, path)->text(), QByteArray("before\n"));
        window.activateWindow();
        QTRY_COMPARE(editorOf(window, path)->text(), QByteArray("after\n"));
    }

  private:
    QTemporaryDir settings_;
};

QTEST_MAIN(MachineActivationTest)
#include "MachineActivationTest.moc"
