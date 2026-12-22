#include "terminal/PtyProcess.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"
#include <QAbstractButton>
#include <QTabBar>
#include <QTabWidget>

#include "FaifoTokens.h"

#include "FaifoProfile.h"
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVBoxLayout>
#include <utility>

#include <cmath>
#include <cstdio>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/resource.h>
#endif

namespace faifocode {
namespace {

class PaintCounter final : public QObject {
  public:
    int count{0};

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            ++count;
        }
        return QObject::eventFilter(watched, event);
    }
};

// A slow runner can deliver the first exposure paints long after show(), so a fixed wait does
// not say the view is idle. Wait for the first paint, then until 100 ms pass without another.
bool waitUntilPaintsSettle(const PaintCounter& paints) {
    if (!QTest::qWaitFor([&] { return paints.count > 0; }, 5000))
        return false;
    for (int round = 0; round < 50; ++round) {
        const int before = paints.count;
        QTest::qWait(100);
        if (paints.count == before)
            return true;
    }
    return false;
}

// Commands typed into the platform's test shell: POSIX sh/bash/zsh, or cmd.exe / PowerShell on
// Windows (SHELL selects one; main() defaults it to COMSPEC, FAIFOCODE_TEST_SHELL overrides).
// How long a freshly started shell may take to show typed text: PowerShell loads slowly.
constexpr int shellStartMs =
#if defined(Q_OS_WIN)
    15000;
#else
    5000;
#endif

// Terminal text with the wrapping of long lines undone: a narrow view wraps a long prompt and
// the command typed after it.
QString unwrapped(QString text) {
    text.remove(QLatin1Char('\n'));
    return text;
}

QByteArray enter() {
#if defined(Q_OS_WIN)
    return QByteArrayLiteral("\r");
#else
    return QByteArrayLiteral("\n");
#endif
}

#if defined(Q_OS_WIN)
bool usesPowerShell() {
    const QString shell = QFileInfo(qEnvironmentVariable("SHELL")).completeBaseName().toLower();
    return shell == QLatin1String("powershell") || shell == QLatin1String("pwsh");
}

// Defines the prefix that marker() prints. A marker is assembled from it at run time, so the
// typed command line never contains the marker itself and echo cannot satisfy a check for it.
QByteArray defineMarkerPrefix() {
    return usesPowerShell() ? QByteArray("$kp='__KP_'") : QByteArray("set KP=__KP_");
}

QByteArray marker(const char* name) {
    return (usesPowerShell() ? QByteArray("echo ${kp}") : QByteArray("echo %KP%")) + name + "__";
}
#endif

} // namespace

class PtyProcessTest final : public QObject {
    Q_OBJECT

  private slots:
    void runsInteractiveShellInRequestedDirectory();
    void typedTextWaitsForTheShellAndIsNotRun();
    void stoppedShellIsReaped_data();
    void stoppedShellIsReaped();
    void exitingRightAfterStopLeavesNoShell();
    void masterIsNotInherited();
    void rendersAnsiOutputThroughVterm();
    void drawsAnsiColoursFromKetTokens();
    void usesProfileFixedFont();
    void appliesTerminalTypography();
    void appliesTerminalFontFamily();
    void keepsTerminalFontFamilyUnderTheme();
    void echoesTypedTextBeforeEnter();
    void restoresFocusAfterAnActionMenuCloses();
    void tabStaysInTheTerminal();
    void embeddedTabsKeepIndependentSessions();
    void singleSessionHasNoTabChrome();
    void rendersInputMethodPreedit();
    void drawsTheCursorInItsShape();
    void blinksOnlyACursorThatCanBeSeen();
    void coalescesStreamingPaints();
    void controlCInterruptsForegroundCommand();
    void honorsSynchronizedOutputTransactions();
    void selectsAndCopiesTextWithMouse();
    void findsTextInTerminalBuffer();
    void boundsCoreScrollback();
    void shrinkKeepsCursorOnAWrappedLineThatNoLongerFits_data();
    void shrinkKeepsCursorOnAWrappedLineThatNoLongerFits();
    void emitsMouseProtocolFromCore();
};

void PtyProcessTest::runsInteractiveShellInRequestedDirectory() {
    PtyProcess process;
    QByteArray output;
    connect(&process, &PtyProcess::outputReceived, this,
            [&output](const QByteArray& bytes) { output.append(bytes); });
    QSignalSpy exitSpy(&process, &PtyProcess::exited);

    QVERIFY(process.start(QDir::tempPath(), 24, 80));
    QVERIFY(process.isRunning());
#if defined(Q_OS_WIN)
    process.send(defineMarkerPrefix() + enter());
    process.send(marker("PTY") + enter());
    process.send((usesPowerShell() ? QByteArray("(Get-Location).Path") : QByteArray("cd")) +
                 enter());
    process.send(QByteArray("exit") + enter());
    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 15000);
    QVERIFY2(output.contains("__KP_PTY__"), output.constData());
    // The shell reports the directory it started in, with native separators.
    QVERIFY2(
        output.toLower().contains(QDir::toNativeSeparators(QDir::tempPath()).toLower().toUtf8()),
        output.constData());
#else
    process.send(QByteArray("printf '__FAIFOCODE_PTY__%s\\n' \"$PWD\"; exit\n"));

    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 10000);
    QVERIFY2(output.contains("__FAIFOCODE_PTY__"), output.constData());
    QVERIFY2(output.contains(QDir::tempPath().toUtf8()), output.constData());
#endif
}

void PtyProcessTest::stoppedShellIsReaped_data() {
    QTest::addColumn<QByteArray>("setup");
    QTest::newRow("hangup") << QByteArray();
    QTest::newRow("ignores hangup") << QByteArray("trap '' HUP; ");
}

void PtyProcessTest::stoppedShellIsReaped() {
#if defined(Q_OS_UNIX)
    QFETCH(QByteArray, setup);
    PtyProcess process;
    QByteArray output;
    connect(&process, &PtyProcess::outputReceived, this,
            [&output](const QByteArray& bytes) { output.append(bytes); });
    QVERIFY(process.start(QDir::tempPath(), 24, 80));
    process.send(setup + "printf '__FAIFOCODE_PID_%s__\\n' \"$$\"\n");
    static const QRegularExpression pidLine(QStringLiteral("__FAIFOCODE_PID_([0-9]+)__"));
    QTRY_VERIFY_WITH_TIMEOUT(pidLine.match(QString::fromUtf8(output)).hasMatch(), 10000);
    const auto child =
        static_cast<pid_t>(pidLine.match(QString::fromUtf8(output)).captured(1).toLongLong());
    QVERIFY(child > 0);
    process.stop();
    // A zombie still answers kill(pid, 0); only a reaped child is gone.
    QTRY_VERIFY_WITH_TIMEOUT(::kill(child, 0) != 0 && errno == ESRCH, 5000);
#else
    QSKIP("POSIX only: waits for kill(pid, 0) to report a reaped child; Windows ends the shell "
          "tree through its Job Object (see PtyBackendTest).");
#endif
}

void PtyProcessTest::exitingRightAfterStopLeavesNoShell() {
#if defined(Q_OS_UNIX)
    // The probe (this executable, see main) starts a shell that ignores the hangup, stops it
    // and returns from main at once; the shell must be gone by the time the probe has exited.
    QProcess probe;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("FAIFOCODE_PTY_EXIT_PROBE"), QStringLiteral("1"));
    probe.setProcessEnvironment(environment);
    probe.start(QCoreApplication::applicationFilePath(), {});
    QVERIFY(probe.waitForFinished(15000));
    QCOMPARE(probe.exitCode(), 0);
    const auto child = static_cast<pid_t>(probe.readAllStandardOutput().trimmed().toLongLong());
    QVERIFY(child > 0);
    const bool alive = ::kill(child, 0) == 0;
    if (alive)
        ::kill(child, SIGKILL);
    QVERIFY(!alive);
#else
    QSKIP("POSIX only: probes SIGHUP handling and kill(pid, 0) after the host exits; Windows ends "
          "the shell tree through its Job Object.");
#endif
}

void PtyProcessTest::masterIsNotInherited() {
#if defined(Q_OS_UNIX)
    const auto masters = [] {
        QList<int> found;
        rlimit limit{};
        const int last = ::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur < 4096
                             ? static_cast<int>(limit.rlim_cur)
                             : 4096;
        for (int fd = 3; fd < last; ++fd) {
            if (::fcntl(fd, F_GETFD) >= 0 && ::ptsname(fd) != nullptr)
                found.append(fd);
        }
        return found;
    };
    const auto before = masters();
    PtyProcess process;
    QVERIFY(process.start(QDir::tempPath(), 24, 80));
    const auto after = masters();
    QList<int> opened;
    for (const int fd : after) {
        if (!before.contains(fd))
            opened.append(fd);
    }
    QCOMPARE(opened.size(), 1);
    QVERIFY(::fcntl(opened.first(), F_GETFD) & FD_CLOEXEC);
    process.stop();
#else
    QSKIP("POSIX only: inspects inherited PTY master file descriptors; ConPTY uses private pipe "
          "handles.");
#endif
}

void PtyProcessTest::typedTextWaitsForTheShellAndIsNotRun() {
    // Type in Terminal (#170): the command is typed before the shell starts and left at the
    // prompt for the user to run with Return.
    TerminalPanel panel;
    panel.resize(640, 240);
    panel.show();
    panel.start(QDir::tempPath());
    // A line break would run it, so it is dropped (#449 review).
    panel.typeText(QStringLiteral("echo __FAIFOCODE_TYPED__\r\n"));
    auto* view = panel.findChild<TerminalView*>();
    QVERIFY(view != nullptr);
    // On failure, show what the terminal held, so a runner's shell can be told apart.
    QTRY_VERIFY2_WITH_TIMEOUT(unwrapped(view->visibleText()).contains("echo __FAIFOCODE_TYPED__"),
                              qPrintable(view->visibleText()), shellStartMs);
    QTest::qWait(500);
    QCOMPARE(unwrapped(view->visibleText()).count(QStringLiteral("__FAIFOCODE_TYPED__")), 1);
    // Another command goes to a new tab, never into the program running in the open one.
    panel.typeTextInNewTab(QStringLiteral("echo __FAIFOCODE_SECOND__"));
    QCOMPARE(panel.findChildren<TerminalView*>().size(), 2);
    QVERIFY(!view->visibleText().contains(QStringLiteral("__FAIFOCODE_SECOND__")));
}

void PtyProcessTest::rendersAnsiOutputThroughVterm() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    QSignalSpy exitSpy(&session, &TerminalSession::exited);

    terminal.start(QDir::tempPath());
#if defined(Q_OS_WIN)
    // The shell, not the typed text, produces the escape sequences (typed ESC would be input).
    session.sendBytes(
        (usesPowerShell()
             ? QByteArray("Write-Host \"$([char]27)[31m__FAIFOCODE_VTERM__$([char]27)[0m\"; exit")
             : QByteArray("prompt $E[31m__FAIFOCODE_VTERM__$E[0m$G")) +
        enter());
    if (!usesPowerShell())
        session.sendBytes(QByteArray("exit") + enter());
#else
    session.sendBytes(QByteArray("printf '\\033[31m__FAIFOCODE_VTERM__\\033[0m\\n'; exit\n"));
#endif

    QTRY_VERIFY_WITH_TIMEOUT(terminal.visibleText().contains("__FAIFOCODE_VTERM__"), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 10000);
}

void PtyProcessTest::drawsAnsiColoursFromKetTokens() {
    // The 16 ANSI colours are Két DS tokens. Each reads at 4.5:1 on the terminal background
    // except the background's own slot, and a theme switch recolours output already on screen.
    ThemeManager theme(*qApp);
    TerminalSession session;
    TerminalView terminal(session);
    QByteArray output;
    for (int index = 0; index < 16; ++index) {
        output += QByteArray("\x1b[") + QByteArray::number(index < 8 ? 30 + index : 82 + index) +
                  QByteArray("mX");
    }
    output += QByteArray("\x1b[0m");

    const auto luminance = [](const QColor& colour) {
        const auto linear = [](const qreal value) {
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(colour.redF()) + 0.7152 * linear(colour.greenF()) +
               0.0722 * linear(colour.blueF());
    };
    for (const auto mode : {ThemeManager::Mode::Dark, ThemeManager::Mode::Light}) {
        theme.setMode(mode);
        terminal.applyTheme(theme.palette());
        if (mode == ThemeManager::Mode::Dark) {
            session.feedOutput(output);
        }
        QCOMPARE(session.lineText(0), QStringLiteral("XXXXXXXXXXXXXXXX"));
        const faifo::Theme kit = theme.palette().dark ? faifo::Theme::Dark : faifo::Theme::Light;
        const qreal background = luminance(QColor(theme.palette().panelSubtle));
        for (int index = 0; index < 16; ++index) {
            VTermColor colour = session.cellAt(0, index).fg;
            QVERIFY(VTERM_COLOR_IS_INDEXED(&colour));
            session.convertColorToRgb(colour);
            const QColor drawn(colour.rgb.red, colour.rgb.green, colour.rgb.blue);
            const QString name = QStringLiteral("terminal-ansi-%1").arg(index);
            QCOMPARE(drawn, faifo::Tokens::color(name, kit));
            if (index == (theme.palette().dark ? 0 : 15)) {
                continue;
            }
            const qreal ink = luminance(drawn);
            const qreal ratio = (qMax(ink, background) + 0.05) / (qMin(ink, background) + 0.05);
            QVERIFY2(ratio >= 4.5,
                     qPrintable(QStringLiteral("%1 is %2:1").arg(name).arg(ratio, 0, 'f', 2)));
        }
    }
}

void PtyProcessTest::usesProfileFixedFont() {
    ThemeManager theme(*qApp);
    TerminalSession session;
    TerminalView terminal(session);
    terminal.ensurePolished();
    QCOMPARE(QFontInfo(terminal.font()).family(),
             QFontInfo(QFont(faifo::Profile::current().monoFamily())).family());
}

void PtyProcessTest::appliesTerminalTypography() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.setTypography(17, 29);
    QCOMPARE(terminal.font().pixelSize(), 17);
}

void PtyProcessTest::appliesTerminalFontFamily() {
    const QString fixedFamily =
        QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont)).family();
    QString family;
    for (const QString& candidate : QFontDatabase::families()) {
        if (QFontDatabase::isFixedPitch(candidate) && candidate != fixedFamily &&
            QFontInfo(QFont(candidate)).family() == candidate) {
            family = candidate;
            break;
        }
    }
    if (family.isEmpty())
        QSKIP("No second fixed-pitch family is installed");

    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(800, 600);
    terminal.setTypography(16, 20, family);
    QCOMPARE(QFontInfo(terminal.font()).family(), family);
    QCOMPARE(terminal.font().pixelSize(), 16);
    const int rows = session.rows();
    const int columns = session.columns();

    // A taller line and a larger size take effect on the grid and the PTY at once.
    terminal.setTypography(24, 40, family);
    QVERIFY(session.rows() < rows);
    QVERIFY(session.columns() < columns);

    // A family this system does not have falls back to the platform's fixed-pitch font.
    terminal.setTypography(16, 20, QStringLiteral("No Such Terminal Font 7f3a"));
    QCOMPARE(QFontInfo(terminal.font()).family(), fixedFamily);
    QCOMPARE(session.rows(), rows);
}

void PtyProcessTest::keepsTerminalFontFamilyUnderTheme() {
    // The application style sheet names the platform's fixed-pitch family for this view; the
    // requested family must survive polish and a theme change.
    const QString fixedFamily =
        QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont)).family();
    QString family;
    for (const QString& candidate : QFontDatabase::families()) {
        if (QFontDatabase::isFixedPitch(candidate) && candidate != fixedFamily &&
            QFontInfo(QFont(candidate)).family() == candidate) {
            family = candidate;
            break;
        }
    }
    if (family.isEmpty())
        QSKIP("No second fixed-pitch family is installed");

    ThemeManager theme(*qApp);
    theme.setMode(ThemeManager::Mode::Light);
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(800, 600);
    terminal.setTypography(16, 20, family);
    terminal.show();
    terminal.ensurePolished();
    QCoreApplication::processEvents();
    QCOMPARE(QFontInfo(terminal.font()).family(), family);
    QCOMPARE(terminal.font().pixelSize(), 16);
    const int columns = session.columns();

    theme.setMode(ThemeManager::Mode::Dark);
    QCoreApplication::processEvents();
    QCOMPARE(QFontInfo(terminal.font()).family(), family);
    QCOMPARE(terminal.font().pixelSize(), 16);
    QCOMPARE(session.columns(), columns);
}

void PtyProcessTest::echoesTypedTextBeforeEnter() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    QSignalSpy exitSpy(&session, &TerminalSession::exited);
    QSignalSpy outputSpy(&session, &TerminalSession::outputReceived);
    PaintCounter paints;
    terminal.viewport()->installEventFilter(&paints);

    terminal.start(QDir::tempPath());
    QTRY_VERIFY_WITH_TIMEOUT(!outputSpy.isEmpty(), 10000);
    paints.count = 0;
    QTest::keyClicks(&terminal, QStringLiteral("faifocode_live_echo"));

    // A slow runner's shell can still be starting after its first output; echo is what is checked.
    QTRY_VERIFY2_WITH_TIMEOUT(unwrapped(terminal.visibleText()).contains("faifocode_live_echo"),
                              qPrintable(terminal.visibleText()), shellStartMs);
    QTRY_VERIFY_WITH_TIMEOUT(paints.count > 0, 200);
    session.sendBytes(QByteArray(1, '\x03'));
    QTest::qWait(100);
    session.sendBytes(QByteArray("exit") + enter());
    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 10000);
}

void PtyProcessTest::restoresFocusAfterAnActionMenuCloses() {
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* editor = new QLineEdit(&window);
    auto* panel = new TerminalPanel(&window);
    layout->addWidget(editor);
    layout->addWidget(panel);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    panel->focusTerminal();
    editor->setFocus(Qt::OtherFocusReason); // Mimics QMenu restoring its old focus.

    auto* terminal = panel->findChild<TerminalView*>();
    QVERIFY(terminal != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(qApp->focusWidget(), terminal, 1000);
}

void PtyProcessTest::tabStaysInTheTerminal() {
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* panel = new TerminalPanel(&window);
    auto* after = new QLineEdit(&window);
    layout->addWidget(panel);
    layout->addWidget(after);
    window.resize(640, 320);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto* terminal = panel->findChild<TerminalView*>();
    QVERIFY(terminal != nullptr);
    panel->focusTerminal();
    QTRY_COMPARE_WITH_TIMEOUT(qApp->focusWidget(), terminal, 1000);

    // Before the shell runs as well as while it runs: Tab and Shift+Tab never leave.
    QTest::keyClick(terminal, Qt::Key_Tab);
    QCOMPARE(qApp->focusWidget(), terminal);
    QTest::keyClick(terminal, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(qApp->focusWidget(), terminal);

    TerminalSession session;
    auto* running = new TerminalView(session, &window);
    layout->addWidget(running);
    QSignalSpy outputSpy(&session, &TerminalSession::outputReceived);
    running->start(QDir::tempPath());
    QTRY_VERIFY_WITH_TIMEOUT(!outputSpy.isEmpty(), 10000);
    running->setFocus(Qt::OtherFocusReason);
    QTRY_COMPARE_WITH_TIMEOUT(qApp->focusWidget(), running, 1000);
    QTest::keyClick(running, Qt::Key_Tab);
    QCOMPARE(qApp->focusWidget(), running);
    QTest::keyClick(running, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(qApp->focusWidget(), running);
    // Tab may have opened the shell's completion list; stop it rather than type exit.
    session.stop();
    QTRY_VERIFY_WITH_TIMEOUT(!session.isRunning(), 10000);
    delete running; // It refers to `session`, which goes before `window`.
}

void PtyProcessTest::rendersInputMethodPreedit() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    terminal.setFocus();
    QTest::qWait(20);
    const QImage before = terminal.viewport()->grab().toImage();

    QInputMethodEvent preedit(QStringLiteral("đang gõ"), {});
    QApplication::sendEvent(&terminal, &preedit);
    const QImage after = terminal.viewport()->grab().toImage();

    QVERIFY(before != after);
}

void PtyProcessTest::drawsTheCursorInItsShape() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    terminal.activateWindow();
    terminal.setFocus();
    QVERIFY(QTest::qWaitForWindowActive(&terminal));
    QTRY_VERIFY(terminal.hasFocus());

    // The pixels a cursor covers, read against the same screen with the cursor hidden.
    const auto cursorPixels = [&terminal, &session] {
        session.feedOutput(QByteArray("\x1b[?25l"));
        const QImage without = terminal.viewport()->grab().toImage();
        session.feedOutput(QByteArray("\x1b[?25h"));
        const QImage with = terminal.viewport()->grab().toImage();
        QRect covered;
        for (int y = 0; y < with.height(); ++y)
            for (int x = 0; x < with.width(); ++x)
                if (with.pixel(x, y) != without.pixel(x, y))
                    covered |= QRect(x, y, 1, 1);
        return covered;
    };

    const QRect untouched = cursorPixels();
    // One cell, at the cursor. Only QWidget declares the query public.
    const QRect cell =
        static_cast<const QWidget&>(terminal).inputMethodQuery(Qt::ImCursorRectangle).toRect();
    QCOMPARE(untouched, cell);
    terminal.setCursorStyle(TerminalCursorShape::Bar, true);
    QCOMPARE(cursorPixels(), QRect(cell.topLeft(), QSize(2, cell.height())));
    terminal.setCursorStyle(TerminalCursorShape::Underline, true);
    QCOMPARE(cursorPixels(), QRect(cell.left(), cell.bottom() - 1, cell.width(), 2));
    terminal.setCursorStyle(TerminalCursorShape::Block, true);
    QCOMPARE(cursorPixels(), cell);
}

void PtyProcessTest::blinksOnlyACursorThatCanBeSeen() {
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* other = new QLineEdit(&window);
    TerminalSession session;
    auto* terminal = new TerminalView(session, &window);
    layout->addWidget(other);
    layout->addWidget(terminal);
    window.resize(640, 320);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    PaintCounter paints;
    terminal->viewport()->installEventFilter(&paints);

    // Repaints of an idle terminal over two blinks, once the change before them has drawn.
    const auto idlePaints = [&paints] {
        if (!waitUntilPaintsSettle(paints))
            return -1;
        paints.count = 0;
        QTest::qWait(1200);
        return paints.count;
    };

    terminal->setFocus();
    QTRY_VERIFY(terminal->hasFocus());
    paints.count = 0;
    QTRY_VERIFY_WITH_TIMEOUT(paints.count >= 3, 5000);

    // Another widget takes the focus: the cursor goes with one repaint, then nothing draws.
    paints.count = 0;
    other->setFocus();
    QTRY_VERIFY(paints.count > 0);
    QCOMPARE(idlePaints(), 0);

    // It comes back shown, and blinks again.
    const QImage unfocused = terminal->viewport()->grab().toImage();
    terminal->setFocus();
    QVERIFY(terminal->viewport()->grab().toImage() != unfocused);
    paints.count = 0;
    QTRY_VERIFY_WITH_TIMEOUT(paints.count >= 3, 5000);

    terminal->setCursorStyle(TerminalCursorShape::Block, false);
    QCOMPARE(idlePaints(), 0);
    QVERIFY(terminal->viewport()->grab().toImage() != unfocused); // Steady, not hidden.
    terminal->setCursorStyle(TerminalCursorShape::Block, true);

    // A program that hides the cursor stops the blinking until it shows the cursor again.
    session.feedOutput(QByteArray("\x1b[?25l"));
    QCOMPARE(idlePaints(), 0);
    session.feedOutput(QByteArray("\x1b[?25h"));
    paints.count = 0;
    QTRY_VERIFY_WITH_TIMEOUT(paints.count >= 3, 5000);
    delete terminal; // It refers to `session`, which goes before `window`.
}

void PtyProcessTest::coalescesStreamingPaints() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    PaintCounter paints;
    terminal.viewport()->installEventFilter(&paints);
    QVERIFY(waitUntilPaintsSettle(paints));
    paints.count = 0;

    for (int chunk = 0; chunk < 120; ++chunk) {
        session.feedOutput(QByteArray("x"));
    }
    // The output paints, late on a slow runner; once it settles, the chunks shared few paints.
    QVERIFY(waitUntilPaintsSettle(paints));
    QVERIFY2(paints.count <= 8,
             qPrintable(QStringLiteral("120 output chunks caused %1 paints").arg(paints.count)));
}

void PtyProcessTest::controlCInterruptsForegroundCommand() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    QByteArray output;
    connect(&session, &TerminalSession::outputReceived, this,
            [&output](const QByteArray& bytes) { output.append(bytes); });
    QSignalSpy exitSpy(&session, &TerminalSession::exited);

    terminal.start(QDir::tempPath());
#if defined(Q_OS_WIN)
    // Markers are built at run time (see marker()), so only the shell's output contains them.
    session.sendBytes(defineMarkerPrefix() + enter());
    session.sendBytes(marker("READY") + enter());
    QTRY_VERIFY_WITH_TIMEOUT(output.contains("__KP_READY__"), 15000);
    output.clear();
    session.sendBytes(marker("SLEEP_STARTED") +
                      // Ctrl+C ends ping with a failure status, which `&&` turns into a skip.
                      (usesPowerShell() ? QByteArray("; Start-Sleep 30; ")
                                        : QByteArray("& ping -n 30 127.0.0.1 >nul && ")) +
                      marker("SLEEP_COMPLETED") + enter());
    QTRY_VERIFY_WITH_TIMEOUT(output.contains("__KP_SLEEP_STARTED__"), 10000);
    output.clear();
#else
    session.sendBytes(QByteArray("stty -echo; printf '__FAIFOCODE_READY__\\n'\n"));
    QTRY_VERIFY_WITH_TIMEOUT(output.count("__FAIFOCODE_READY__") >= 2, 5000);
    output.clear();
    session.sendBytes(
        QByteArray("printf '__SLEEP_STARTED__\\n'; sleep 30 && printf '__SLEEP_COMPLETED__\\n'\n"));
    QTRY_VERIFY_WITH_TIMEOUT(output.contains("__SLEEP_STARTED__"), 5000);
    output.clear();
#endif
#if defined(Q_OS_WIN)
    QTest::qWait(1500); // Let the command take over the console before interrupting it.
#endif
#if defined(Q_OS_MACOS)
    QTest::keyClick(&terminal, Qt::Key_C, Qt::MetaModifier);
#else
    QTest::keyClick(&terminal, Qt::Key_C, Qt::ControlModifier);
#endif
#if defined(Q_OS_WIN)
    QTest::qWait(1000); // PowerShell drops input typed while it is still redrawing its prompt.
    session.sendBytes(marker("AFTER_INTERRUPT") + enter());
    QTRY_VERIFY2_WITH_TIMEOUT(output.contains("__KP_AFTER_INTERRUPT__"), output.constData(), 15000);
    session.sendBytes(QByteArray("exit") + enter());
    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 15000);
    QVERIFY2(!output.contains("__KP_SLEEP_COMPLETED__"), output.constData());
#else
    session.sendBytes(QByteArray("printf '__AFTER_INTERRUPT__\\n'\n"));
    QTRY_VERIFY_WITH_TIMEOUT(output.contains("__AFTER_INTERRUPT__"), 7000);
    session.sendBytes(QByteArray("exit\n"));

    QTRY_VERIFY_WITH_TIMEOUT(!exitSpy.isEmpty(), 7000);
    QVERIFY2(!output.contains("__SLEEP_COMPLETED__"), output.constData());
#endif
}

void PtyProcessTest::honorsSynchronizedOutputTransactions() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    PaintCounter paints;
    terminal.viewport()->installEventFilter(&paints);
    QVERIFY(waitUntilPaintsSettle(paints));
    paints.count = 0;

    session.feedOutput(QByteArray("\x1b[?2026hplaceholder"));
    QTest::qWait(30);
    QCOMPARE(paints.count, 0);

    session.feedOutput(QByteArray("\r\x1b[2Ktyped\x1b[?2026l"));
    QTRY_VERIFY_WITH_TIMEOUT(paints.count > 0, 5000);
    QVERIFY(terminal.visibleText().contains(QStringLiteral("typed")));
    QVERIFY(!terminal.visibleText().contains(QStringLiteral("placeholder")));
}

void PtyProcessTest::selectsAndCopiesTextWithMouse() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    session.feedOutput(QByteArray("alpha beta\r\nsecond line"));
    QTest::qWait(20);

    const QFontMetrics metrics(terminal.font());
    const int cellWidth = qMax(1, metrics.horizontalAdvance(QLatin1Char('M')));
    const int cellHeight = qMax(metrics.height(), 20);
    const QPoint firstCell(10 + cellWidth / 2, 8 + cellHeight / 2);
    const QPoint fifthCell(10 + 4 * cellWidth + cellWidth / 2, 8 + cellHeight / 2);
    QTest::mousePress(terminal.viewport(), Qt::LeftButton, Qt::NoModifier, firstCell);
    QTest::mouseMove(terminal.viewport(), fifthCell);
    QTest::mouseRelease(terminal.viewport(), Qt::LeftButton, Qt::NoModifier, fifthCell);

    QCOMPARE(terminal.selectedText(), QStringLiteral("alpha"));
    terminal.copySelection();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("alpha"));
}

void PtyProcessTest::findsTextInTerminalBuffer() {
    TerminalSession session;
    TerminalView terminal(session);
    terminal.resize(640, 240);
    terminal.show();
    session.feedOutput(QByteArray("first needle\r\nsecond needle"));

    terminal.openSearch();
    auto* searchEdit = terminal.findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"));
    QVERIFY(searchEdit != nullptr);
    searchEdit->setText(QStringLiteral("needle"));

    auto* status = terminal.findChild<QLabel*>(QStringLiteral("terminalSearchStatus"));
    QVERIFY(status != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("1 / 2"), 500);
}

void PtyProcessTest::boundsCoreScrollback() {
    TerminalSession session;
    session.resizeTerminal(2, 20);
    QByteArray output;
    output.reserve(5100 * 3);
    for (int line = 0; line < 5100; ++line) {
        output.append("x\r\n");
    }
    session.feedOutput(output);

    QCOMPARE(session.historyLineCount(), 5000);

    // A lower limit drops the oldest lines at once and holds for later output.
    QSignalSpy trimmed(&session, &TerminalSession::historyTrimmed);
    session.setScrollbackLimit(100);
    QCOMPARE(session.historyLineCount(), 100);
    QCOMPARE(trimmed.takeFirst().at(0).toInt(), 4900);
    session.feedOutput("y\r\ny\r\ny\r\n");
    QCOMPARE(session.historyLineCount(), 100);
    session.setScrollbackLimit(0);
    session.feedOutput("z\r\nz\r\nz\r\n");
    QCOMPARE(session.historyLineCount(), 0);
}

void PtyProcessTest::shrinkKeepsCursorOnAWrappedLineThatNoLongerFits_data() {
    QTest::addColumn<int>("rows");
    QTest::addColumn<int>("columns");
    QTest::addColumn<QByteArray>("line");
    QTest::addColumn<int>("nextRows");
    QTest::addColumn<int>("nextColumns");
    // A prompt drawn into a two-row view that is then narrowed, as a tab created hidden is.
    QTest::newRow("narrower") << 2 << 10 << QByteArray("ABCDEFGHIJKLMNO") << 2 << 7;
    // A long command line in a panel dragged down to its minimum height.
    QTest::newRow("shorter") << 3 << 10 << QByteArray("ABCDEFGHIJKLMNOPQRSTUVWXY") << 2 << 10;
}

void PtyProcessTest::shrinkKeepsCursorOnAWrappedLineThatNoLongerFits() {
    QFETCH(int, rows);
    QFETCH(int, columns);
    QFETCH(QByteArray, line);
    QFETCH(int, nextRows);
    QFETCH(int, nextColumns);
    TerminalSession session;
    session.resizeTerminal(rows, columns);
    // The line wraps, and the cursor ends on its last row.
    session.feedOutput(line);
    QCOMPARE(session.cursorPosition().row, rows - 1);

    // Reflowed, the line no longer fits on screen. libvterm used to abort the process here.
    session.resizeTerminal(nextRows, nextColumns);

    const VTermPos cursor = session.cursorPosition();
    QVERIFY(cursor.row >= 0 && cursor.row < nextRows);
    QVERIFY(cursor.col >= 0 && cursor.col < nextColumns);
    session.feedOutput(QByteArray("\r\nnext"));
    session.resizeTerminal(rows, columns);
    QCOMPARE(session.rows(), rows);
}

void PtyProcessTest::emitsMouseProtocolFromCore() {
    TerminalSession session;
    session.feedOutput(QByteArray("\x1b[?1000h\x1b[?1006h"));
    QVERIFY(session.mouseTrackingEnabled());
    QSignalSpy inputSpy(&session, &TerminalSession::inputGenerated);

    session.sendMouseMove(2, 3, VTERM_MOD_NONE);
    session.sendMouseButton(1, true, VTERM_MOD_NONE);
    session.sendMouseButton(1, false, VTERM_MOD_NONE);

    QVERIFY(!inputSpy.isEmpty());
    QByteArray generated;
    for (const QList<QVariant>& arguments : inputSpy) {
        generated.append(arguments.at(0).toByteArray());
    }
    QVERIFY(generated.contains("\x1b[<0;4;3M"));
    QVERIFY(generated.contains("\x1b[<0;4;3m"));

    session.feedOutput(QByteArray("\x1b[?1000l"));
    QVERIFY(!session.mouseTrackingEnabled());
}

void PtyProcessTest::embeddedTabsKeepIndependentSessions() {
    TerminalPanel panel;
    panel.resize(800, 400);
    panel.show();
    panel.start(QDir::tempPath());
    auto* tabs = panel.findChild<QTabWidget*>(QStringLiteral("terminalPanelTabs"));
    QVERIFY(tabs);
    auto* first = qobject_cast<TerminalTab*>(tabs->currentWidget());
    QVERIFY(first);
    QTRY_VERIFY_WITH_TIMEOUT(first->isRunning(), 5000);
    auto* create = panel.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"));
    QVERIFY(create);
    create->click();
    QCOMPARE(tabs->count(), 2);
    auto* second = qobject_cast<TerminalTab*>(tabs->currentWidget());
    QVERIFY(second && first != second);
    QTRY_VERIFY_WITH_TIMEOUT(second->isRunning(), 5000);
    QVERIFY(first->isRunning());
    tabs->setCurrentIndex(0);
    QCOMPARE(qobject_cast<TerminalTab*>(tabs->currentWidget()), first);
    const QPointer<TerminalTab> closed = second;
    tabs->tabCloseRequested(1);
    QVERIFY(closed.isNull());
    QCOMPARE(tabs->count(), 1);
    QVERIFY(first->isRunning());
}

void PtyProcessTest::singleSessionHasNoTabChrome() {
    // The Agent Workspace gives each terminal its own content tab; a second tab bar inside it
    // looked like two rows of tabs.
    TerminalPanel panel;
    panel.setSingleSession(true);
    panel.resize(800, 400);
    panel.show();
    auto* tabs = panel.findChild<QTabWidget*>(QStringLiteral("terminalPanelTabs"));
    QVERIFY(tabs);
    QVERIFY(!tabs->tabBar()->isVisible());
    auto* create = panel.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"));
    QVERIFY(create);
    QVERIFY(!create->isVisible());
    panel.typeTextInNewTab(QStringLiteral("echo"));
    QCOMPARE(tabs->count(), 1);
    panel.setSingleSession(false);
    QVERIFY(tabs->tabBar()->isVisible());
    QVERIFY(create->isVisible());
}

} // namespace faifocode

namespace {

#if defined(Q_OS_UNIX)
// Prints the pid of a shell that ignores SIGHUP, stops it and exits without waiting.
int runExitProbe(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    faifocode::PtyProcess process;
    QByteArray output;
    QObject::connect(&process, &faifocode::PtyProcess::outputReceived,
                     [&output](const QByteArray& bytes) { output.append(bytes); });
    if (!process.start(QDir::tempPath(), 24, 80))
        return 1;
    process.send("trap '' HUP; printf '__FAIFOCODE_PID_%s__\\n' \"$$\"\n");
    static const QRegularExpression pidLine(QStringLiteral("__FAIFOCODE_PID_([0-9]+)__"));
    QDeadlineTimer deadline(10000);
    while (!pidLine.match(QString::fromUtf8(output)).hasMatch() && !deadline.hasExpired())
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const auto match = pidLine.match(QString::fromUtf8(output));
    if (!match.hasMatch())
        return 1;
    std::printf("%s\n", qPrintable(match.captured(1)));
    std::fflush(stdout);
    process.stop();
    return 0;
}
#endif

} // namespace

int main(int argc, char** argv) {
#if defined(Q_OS_UNIX)
    if (qEnvironmentVariableIsSet("FAIFOCODE_PTY_EXIT_PROBE"))
        return runExitProbe(argc, argv);
#endif
#if defined(Q_OS_UNIX)
    // The shells start as login shells. A runner's own startup files can print, pause or read
    // the keyboard (zsh's new-user menu does), so the shell gets a home of its own ones. They
    // only set a short prompt: the default one holds the host name, and a runner's is long
    // enough that a typed command wraps at 80 columns and no longer reads as one line.
    QTemporaryDir home;
    if (!home.isValid())
        return 1;
    const QByteArray bashPrompt = "PS1='$ '\n";
    const QByteArray zshPrompt = "PROMPT='$ '\nRPROMPT=''\n";
    const std::pair<const char*, QByteArray> startupFiles[] = {{".zshenv", {}},
                                                               {".zprofile", {}},
                                                               {".zshrc", zshPrompt},
                                                               {".zlogin", {}},
                                                               {".bash_profile", bashPrompt},
                                                               {".bashrc", bashPrompt},
                                                               {".profile", bashPrompt}};
    for (const auto& [name, contents] : startupFiles) {
        QFile file(home.filePath(QString::fromLatin1(name)));
        if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size())
            return 1;
    }
    qputenv("HOME", home.path().toLocal8Bit());
    // macOS bash prints a "default shell is now zsh" notice first.
    qputenv("BASH_SILENCE_DEPRECATION_WARNING", "1");
    for (const char* variable : {"ZDOTDIR", "BASH_ENV", "ENV"})
        qunsetenv(variable);
#endif
#if defined(Q_OS_WIN)
    // cmd.exe unless FAIFOCODE_TEST_SHELL names another shell, e.g. powershell.exe.
    qputenv("SHELL", qEnvironmentVariableIsSet("FAIFOCODE_TEST_SHELL")
                         ? qgetenv("FAIFOCODE_TEST_SHELL")
                         : qgetenv("COMSPEC"));
#endif
    QApplication application(argc, argv);
    // As QTEST_MAIN sets it, so font metrics match the other GUI tests.
    application.setAttribute(Qt::AA_Use96Dpi, true);
    QTEST_SET_MAIN_SOURCE_PATH
    faifocode::PtyProcessTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "PtyProcessTest.moc"
