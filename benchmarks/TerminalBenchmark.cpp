// CPU, wall time and wakeups of the terminal's own work, offscreen. Each run measures one
// workload in a fresh process, so no workload inherits another's caches or timers. Only the public
// interfaces of TerminalSession, TerminalView and TerminalPanel are used, plus the object names
// of the find bar and the new-tab button. See run-terminal.sh.

#include "terminal/TerminalPanel.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/BundledFonts.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAbstractButton>
#include <QAbstractEventDispatcher>
#include <QApplication>
#include <QCommandLineParser>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>

#include <sys/resource.h>
#if defined(Q_OS_MACOS)
#include <libproc.h>
#include <unistd.h>
#endif

namespace {

using faifocode::TerminalPanel;
using faifocode::TerminalSession;
using faifocode::TerminalView;

constexpr QSize windowSize{1180, 900};
// What one read of the PTY hands over at most.
constexpr qsizetype chunkBytes = 16 * 1024;

[[noreturn]] void fail(const QString& message) {
    std::fprintf(stderr, "error: %s\n", qPrintable(message));
    std::exit(1);
}

struct Usage final {
    double userMs{0};
    double systemMs{0};
    // Times the process was woken from sleep. macOS: interrupt wakeups, the figure Activity
    // Monitor calls Idle Wake Ups. Elsewhere: voluntary context switches.
    qint64 wakeups{0};
    // Retired instructions, 0 where the system does not report them. They barely move with
    // clock speed or load, so they tell a real change from a noisy CPU time.
    double megaInstructions{0};
};

Usage currentUsage() {
    const auto ms = [](const timeval& time) {
        return static_cast<double>(time.tv_sec) * 1000.0 +
               static_cast<double>(time.tv_usec) / 1000.0;
    };
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    Usage result{ms(usage.ru_utime), ms(usage.ru_stime), usage.ru_nvcsw, 0};
#if defined(Q_OS_MACOS)
    rusage_info_v4 info{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&info)) == 0) {
        result.wakeups = static_cast<qint64>(info.ri_interrupt_wkups);
        result.megaInstructions = static_cast<double>(info.ri_instructions) / 1e6;
    }
#endif
    return result;
}

class PaintCounter final : public QObject {
  public:
    explicit PaintCounter(QWidget* watched) { watched->installEventFilter(this); }
    int count{0};

  protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint)
            ++count;
        return false;
    }
};

void runEventLoopFor(const int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

void waitUntil(const std::function<bool()>& ready, const char* what) {
    const QDeadlineTimer deadline(20'000);
    // Sleeps between events: processEvents() with a time limit would spin and count as CPU time.
    QTimer poll;
    poll.start(10);
    while (!ready()) {
        if (deadline.hasExpired())
            fail(QStringLiteral("timed out waiting for %1").arg(QLatin1String(what)));
        QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
}

void showAndFocus(QWidget& window, TerminalView& view) {
    window.resize(windowSize);
    window.show();
    window.activateWindow();
    view.setFocus();
    // Only a focused terminal draws its blinking cursor.
    waitUntil([&view] { return view.hasFocus() && view.isActiveWindow(); }, "keyboard focus");
}

// A view on a session without a shell: the workload feeds the bytes itself.
struct Fixture final {
    TerminalSession session;
    TerminalView view{session};

    Fixture() {
        showAndFocus(view, view);
        runEventLoopFor(100);
    }

    void feed(const QByteArray& bytes) {
        for (qsizetype offset = 0; offset < bytes.size(); offset += chunkBytes) {
            session.feedOutput(bytes.mid(offset, chunkBytes));
            QCoreApplication::processEvents();
        }
    }
};

QByteArray logLine(const int index) {
    static constexpr const char* paths[] = {"src/editor/Document.cpp", "src/ui/Theme.cpp",
                                            "tests/WorkspaceTest.cpp", "docs/architecture.md"};
    return QByteArrayLiteral("[") + QByteArray::number(index).rightJustified(7, '0') +
           "] compiling " + paths[index % 4] + ':' + QByteArray::number(index * 37 % 1900) +
           (index % 25 == 0 ? " warning: unused variable 'needle'" : " finished without problems") +
           "\r\n";
}

QByteArray colourLine(const int index) {
    QByteArray line;
    for (int word = 0; word < 12; ++word) {
        const int value = index * 7 + word * 31;
        switch (word % 4) {
        case 0:
            line += "\x1b[1;" + QByteArray::number(30 + value % 8) + 'm';
            break;
        case 1:
            line += "\x1b[38;5;" + QByteArray::number(value % 256) + 'm';
            break;
        case 2:
            line += "\x1b[4;48;5;" + QByteArray::number(value % 256) + 'm';
            break;
        default:
            line += "\x1b[38;2;" + QByteArray::number(value % 256) + ';' +
                    QByteArray::number(value * 3 % 256) + ';' +
                    QByteArray::number(value * 5 % 256) + 'm';
            break;
        }
        line += "word" + QByteArray::number(value % 1000) + "\x1b[0m ";
    }
    return line + "\r\n";
}

QByteArray unicodeLine(const int index) {
    static const QByteArray phrases[] = {
        QByteArrayLiteral("Tiếng Việt có dấu: những chiếc thuyền ngược dòng"),
        // The same kind of text with combining marks (NFD), as macOS file names have it.
        QByteArrayLiteral("Tie\u0302\u0301ng Vie\u0323\u0302t to\u0302\u0309 ho\u031b\u0323p"),
        QByteArrayLiteral("終端機的寬字元測試 ターミナル 한국어 단말기"),
        QByteArrayLiteral("trạng thái ✓ hoàn tất 🚀 đã đẩy lên 🌏 → tiếp tục"),
    };
    return QByteArray::number(index) + ' ' + phrases[index % 4] + ' ' + phrases[(index + 1) % 4] +
           "\r\n";
}

QByteArray lines(const int count, const std::function<QByteArray(int)>& line) {
    QByteArray bytes;
    for (int index = 0; index < count; ++index)
        bytes += line(index);
    return bytes;
}

// Appends until the history stops growing, so the workload starts at the limit whatever it is.
void fillScrollback(Fixture& fixture) {
    const QByteArray block = lines(1000, logLine);
    int before = -1;
    for (int round = 0; fixture.session.historyLineCount() > before; ++round) {
        if (round > 200)
            fail(QStringLiteral("the scrollback has no limit this benchmark can reach"));
        before = fixture.session.historyLineCount();
        fixture.feed(block);
    }
    runEventLoopFor(100);
}

struct Workload final {
    // What the workload did, printed with the result so two runs can be checked for equal work.
    int rows{0};
    int columns{0};
    int history{0};
    int operations{0};
};

Workload describe(const TerminalSession& session, const int operations) {
    return {session.rows(), session.columns(), session.historyLineCount(), operations};
}

class Benchmark final {
  public:
    Benchmark(QString name, QString capture)
        : name_(std::move(name)), capture_(std::move(capture)) {}

    void run(const int idleSeconds) {
        idleSeconds_ = idleSeconds;
        if (name_ == QLatin1String("throughput-plain"))
            throughput(lines(150'000, logLine));
        else if (name_ == QLatin1String("throughput-ansi"))
            throughput(lines(40'000, colourLine));
        else if (name_ == QLatin1String("throughput-unicode"))
            throughput(lines(80'000, unicodeLine));
        else if (name_ == QLatin1String("scrollback-append"))
            scrollbackAppend();
        else if (name_ == QLatin1String("scrollback-scroll"))
            scrollbackScroll();
        else if (name_ == QLatin1String("resize-burst"))
            resizeBurst();
        else if (name_ == QLatin1String("find-full"))
            find();
        else if (name_ == QLatin1String("idle-1"))
            idle(1);
        else if (name_ == QLatin1String("idle-10"))
            idle(10);
        else
            fail(QStringLiteral("unknown workload %1").arg(name_));
    }

  private:
    void measure(TerminalView& view, const std::function<Workload()>& work) {
        PaintCounter paints(view.viewport());
        int loopWakeups = 0;
        const auto connection =
            QObject::connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake,
                             &view, [&loopWakeups] { ++loopWakeups; });
        QElapsedTimer wall;
        const Usage before = currentUsage();
        wall.start();
        const Workload done = work();
        const double wallMs = static_cast<double>(wall.nsecsElapsed()) / 1e6;
        const Usage after = currentUsage();
        QObject::disconnect(connection);

        const double userMs = after.userMs - before.userMs;
        const double systemMs = after.systemMs - before.systemMs;
        std::printf("RESULT workload=%s cpu_ms=%.1f user_ms=%.1f system_ms=%.1f wall_ms=%.1f "
                    "wakeups=%lld loop_wakeups=%d minstr=%.1f paints=%d operations=%d rows=%d "
                    "columns=%d history=%d\n",
                    qPrintable(name_), userMs + systemMs, userMs, systemMs, wallMs,
                    static_cast<long long>(after.wakeups - before.wakeups), loopWakeups,
                    after.megaInstructions - before.megaInstructions, paints.count, done.operations,
                    done.rows, done.columns, done.history);
        std::fflush(stdout);
        if (!capture_.isEmpty() && !view.window()->grab().save(capture_))
            fail(QStringLiteral("cannot write %1").arg(capture_));
    }

    void throughput(const QByteArray& bytes) {
        Fixture fixture;
        measure(fixture.view, [&] {
            fixture.feed(bytes);
            return describe(fixture.session, static_cast<int>(bytes.size()));
        });
    }

    // One line per write, as a followed log arrives.
    void scrollbackAppend() {
        Fixture fixture;
        fillScrollback(fixture);
        constexpr int count = 60'000;
        measure(fixture.view, [&] {
            for (int index = 0; index < count; ++index) {
                fixture.session.feedOutput(logLine(index));
                QCoreApplication::processEvents();
            }
            return describe(fixture.session, count);
        });
    }

    // Up and down through the whole history, painting every step.
    void scrollbackScroll() {
        Fixture fixture;
        fillScrollback(fixture);
        QScrollBar* bar = fixture.view.verticalScrollBar();
        constexpr int linesPerStep = 15;
        measure(fixture.view, [&] {
            int steps = 0;
            const auto moveTo = [&](const int value) {
                bar->setValue(value);
                fixture.view.viewport()->repaint();
                ++steps;
            };
            for (int value = bar->maximum(); value >= 0; value -= linesPerStep)
                moveTo(value);
            for (int value = 0; value <= bar->maximum(); value += linesPerStep)
                moveTo(value);
            return describe(fixture.session, steps);
        });
    }

    // A window edge dragged in and out, painting every size.
    void resizeBurst() {
        Fixture fixture;
        fillScrollback(fixture);
        constexpr int count = 600;
        measure(fixture.view, [&] {
            for (int step = 1; step <= count; ++step) {
                const int phase = step % 60;
                const int distance = phase < 30 ? phase : 60 - phase;
                fixture.view.resize(windowSize - QSize(distance * 16, distance * 12));
                QCoreApplication::processEvents();
                fixture.view.viewport()->repaint();
            }
            return describe(fixture.session, count);
        });
    }

    void find() {
        Fixture fixture;
        fillScrollback(fixture);
        fixture.view.openSearch();
        auto* edit = fixture.view.findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"));
        auto* status = fixture.view.findChild<QLabel*>(QStringLiteral("terminalSearchStatus"));
        if (edit == nullptr || status == nullptr)
            fail(QStringLiteral("the find bar's widgets were not found"));
        // Many matches, some, and none.
        const QStringList queries{QStringLiteral("compiling"), QStringLiteral("NEEDLE"),
                                  QStringLiteral("not in the output")};
        constexpr int rounds = 5;
        constexpr int stepsPerQuery = 20;
        measure(fixture.view, [&] {
            int operations = 0;
            for (int round = 0; round < rounds; ++round) {
                for (const QString& query : queries) {
                    // The label is cleared here so any text in it is this query's answer, also if
                    // a later version searches in steps or off the UI thread.
                    status->clear();
                    edit->setText(query);
                    waitUntil([status] { return !status->text().isEmpty(); }, "a search result");
                    const bool found = status->text().contains(QLatin1Char('/'));
                    if (found != (query != queries.last()))
                        fail(QStringLiteral("unexpected result for \"%1\": %2")
                                 .arg(query, status->text()));
                    ++operations;
                    for (int step = 0; found && step < stepsPerQuery; ++step) {
                        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier,
                                        QStringLiteral("\r"));
                        QCoreApplication::sendEvent(edit, &press);
                        fixture.view.viewport()->repaint();
                        ++operations;
                    }
                }
            }
            return describe(fixture.session, operations);
        });
    }

    // Shells at their prompts in one window. Uses the real panel, so its tabs and per-shell
    // timers are included; the shells' own CPU time is not.
    void idle(const int sessions) {
        TerminalPanel panel;
        panel.resize(windowSize);
        panel.show();
        panel.start(QDir::homePath());
        auto* newTab = panel.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"));
        if (newTab == nullptr)
            fail(QStringLiteral("the panel's new-tab button was not found"));
        for (int index = 1; index < sessions; ++index)
            newTab->click();
        const QList<TerminalView*> views = panel.findChildren<TerminalView*>();
        if (views.size() != sessions)
            fail(QStringLiteral("expected %1 terminals, got %2").arg(sessions).arg(views.size()));
        for (const TerminalView* view : views)
            waitUntil([view] { return !view->visibleText().trimmed().isEmpty(); }, "a prompt");
        TerminalView* current = nullptr;
        for (TerminalView* view : views) {
            if (view->isVisible())
                current = view;
        }
        if (current == nullptr)
            fail(QStringLiteral("no terminal is visible"));
        showAndFocus(panel, *current);
        runEventLoopFor(3000);
        measure(*current, [&] {
            runEventLoopFor(idleSeconds_ * 1000);
            return Workload{0, 0, 0, sessions};
        });
        if (!current->hasFocus() || !panel.isSessionRunning())
            fail(QStringLiteral("the terminal lost its focus or its shell during the measurement"));
    }

    QString name_;
    QString capture_;
    int idleSeconds_{60};
};

// The user's shell and start-up files must not decide the idle numbers.
void useNeutralShell(const QString& home) {
    for (const char* shell : {"/bin/zsh", "/bin/bash", "/bin/sh"}) {
        if (QFileInfo(QLatin1String(shell)).isExecutable()) {
            qputenv("SHELL", shell);
            break;
        }
    }
    // Without a start-up file zsh asks its new-user questions instead of showing a prompt.
    QFile startup(home + QStringLiteral("/.zshrc"));
    if (!startup.open(QIODevice::WriteOnly) || startup.write("PS1='%% '\n") < 0)
        fail(QStringLiteral("cannot write the shell's start-up file"));
    qputenv("HOME", home.toLocal8Bit());
    for (const char* name : {"ZDOTDIR", "ENV", "BASH_ENV", "PROMPT_COMMAND"})
        qunsetenv(name);
}

} // namespace

int main(int argc, char* argv[]) {
    QTemporaryDir home(QDir::tempPath() + QStringLiteral("/ft-bench-XXXXXX"));
    if (!home.isValid())
        fail(QStringLiteral("cannot create a temporary home directory"));
    useNeutralShell(home.path());
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("FaifoTermBenchmark"));
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermBenchmark"));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({QStringLiteral("list"), QStringLiteral("List the workloads.")});
    parser.addOption(
        {QStringLiteral("workload"), QStringLiteral("Workload to run."), QStringLiteral("name")});
    parser.addOption({QStringLiteral("idle-seconds"), QStringLiteral("Length of an idle run."),
                      QStringLiteral("seconds"), QStringLiteral("60")});
    parser.addOption({QStringLiteral("capture"),
                      QStringLiteral("Save the window after the measurement."),
                      QStringLiteral("file")});
    parser.process(app);
    if (parser.isSet(QStringLiteral("list"))) {
        std::puts("throughput-plain\nthroughput-ansi\nthroughput-unicode\nscrollback-append\n"
                  "scrollback-scroll\nresize-burst\nfind-full\nidle-1\nidle-10");
        return 0;
    }

    // The same font, metrics and style as the standalone terminal.
    faifocode::registerBundledFonts();
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifo::Style::install(app);

    bool validSeconds = false;
    const int idleSeconds = parser.value(QStringLiteral("idle-seconds")).toInt(&validSeconds);
    if (!validSeconds || idleSeconds < 1)
        fail(QStringLiteral("--idle-seconds needs a positive number"));
    Benchmark(parser.value(QStringLiteral("workload")), parser.value(QStringLiteral("capture")))
        .run(idleSeconds);
    return 0;
}
