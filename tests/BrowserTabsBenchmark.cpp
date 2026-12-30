// SPDX-License-Identifier: MPL-2.0
// Measures the whole path of browser_tab.view/1 (specs/002-agent-browser-tab-watch, AS-015): from a
// change in the page to the frame painted in Qt, and the CPU of the daemon, the desktop and the
// browser. It is not part of the test suite; docs/testing.md says how to run it.
//
// The page writes the time of each change into black and white bars, and the desktop reads them
// from the frame it has painted. Both read this computer's clock. The desktop's CPU is that of this
// process, which holds the real window and also waits as the worker's MCP client.
#include "BrowserPath.h"

#include "BrowserTabClient.h"
#include "browser/BrowserPageView.h"
#include "browser/BrowserTabs.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QSysInfo>
#include <QTabWidget>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstdio>

#if !defined(Q_OS_WIN)
#include <stdlib.h>
#include <unistd.h>
#endif

using faifocode::browser::BrowserPageView;
using faifocode::browser::BrowserTabs;
using namespace browser_path;

namespace {

constexpr int bits = 20;
constexpr int barWidth = 48;
constexpr qint64 period = 1 << bits;

// %1 is the page's name, which says what it does.
const char16_t* const benchmarkPage = uR"HTML(<!doctype html><title>bench %1</title>
<style>
body{margin:0;font:14px/22px sans-serif;background:#fff;color:#111}
#bars{position:fixed;left:0;top:0;width:960px;height:48px;display:flex;z-index:2}
#bars i{width:48px;height:48px;background:#000}
#text{padding:60px 40px}
.box{position:fixed;width:120px;height:120px;border-radius:12px}
</style>
<div id=bars></div><div id=text></div>
<script>
const mode = location.pathname.split('/').pop();
const bars = [];
for (let bit = 0; bit < 20; ++bit) bars.push(document.querySelector('#bars').appendChild(document.createElement('i')));
function stamp() {
  const time = Date.now() % 1048576;
  bars.forEach((bar, bit) => bar.style.background = (time >> bit) & 1 ? '#fff' : '#000');
}
const words = 'The agent reads the page, presses a button and waits for what comes next. ';
document.querySelector('#text').innerHTML = Array.from({length: 400}, (_, row) =>
  '<div>' + row + ' ' + words.repeat(2) + '</div>').join('');
stamp();
// Two changes a second.
if (mode === 'changes') setInterval(stamp, 500);
if (mode === 'scrolling') (function step() {
  scrollTo(0, (Date.now() / 3) % 6000);
  stamp();
  requestAnimationFrame(step);
})();
if (mode === 'animating') {
  const boxes = ['#e11d48', '#2563eb', '#16a34a', '#d97706', '#7c3aed', '#0891b2'].map((colour) => {
    const box = document.body.appendChild(document.createElement('div'));
    box.className = 'box';
    box.style.background = colour;
    return box;
  });
  (function step() {
    const now = Date.now() / 1000;
    boxes.forEach((box, index) => {
      box.style.left = 560 + 480 * Math.sin(now * (1 + index / 7) + index) + 'px';
      box.style.top = 380 + 260 * Math.cos(now * (1 + index / 5) + index) + 'px';
    });
    stamp();
    requestAnimationFrame(step);
  })();
}
</script>)HTML";

struct Process {
    qint64 pid{0};
    qint64 parent{0};
    double seconds{0};
    QString command;
};

QList<Process> processes() {
    QList<Process> found;
    QProcess list;
#if defined(Q_OS_WIN)
    list.start(QStringLiteral("powershell"),
               {"-NoProfile", "-Command",
                "Get-CimInstance Win32_Process | ForEach-Object { '{0} {1} {2} {3}' -f "
                "$_.ProcessId, $_.ParentProcessId, "
                "(($_.KernelModeTime + $_.UserModeTime) / 10000000), $_.CommandLine }"});
#else
    list.start(QStringLiteral("ps"), {"-A", "-ww", "-o", "pid=,ppid=,time=,args="});
#endif
    if (!list.waitForFinished(60'000))
        return found;
    const auto lines = QString::fromLocal8Bit(list.readAllStandardOutput()).split('\n');
    for (const auto& line : lines) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() < 3)
            continue;
        Process process;
        process.pid = fields[0].toLongLong();
        process.parent = fields[1].toLongLong();
#if defined(Q_OS_WIN)
        process.seconds = QString(fields[2]).replace(',', '.').toDouble();
#else
        // [[days-]hours:]minutes:seconds
        for (const auto& part : QString(fields[2]).replace('-', ':').split(':'))
            process.seconds = process.seconds * 60 + part.toDouble();
#endif
        process.command = fields.mid(3).join(' ');
#if defined(Q_OS_LINUX)
        // ps gives whole seconds here; the kernel gives ticks.
        QFile stat(QStringLiteral("/proc/%1/stat").arg(process.pid));
        if (stat.open(QIODevice::ReadOnly)) {
            const QByteArray text = stat.readAll();
            const auto after = text.mid(text.lastIndexOf(')') + 2).split(' ');
            if (after.size() > 12)
                process.seconds =
                    (after[11].toDouble() + after[12].toDouble()) / sysconf(_SC_CLK_TCK);
        }
#endif
        found.append(process);
    }
    return found;
}

// CPU seconds so far of the daemon, the desktop, the worker and its browser.
struct Usage {
    double daemon{0};
    double desktop{0};
    double worker{0};
    double browser{0};
};

Usage usage(const qint64 daemonPid) {
    const auto all = processes();
    Usage sum;
    for (const auto& process : all) {
        if (process.pid == daemonPid)
            sum.daemon = process.seconds;
        else if (process.pid == QCoreApplication::applicationPid())
            sum.desktop = process.seconds;
    }
    // Only what this daemon started counts, as other workers may run on the same computer. The
    // provider that starts the worker names its script in its own arguments too, so the worker is
    // the last process that does, and the browser is everything under it.
    const auto names = [](const Process& process) {
        return process.command.contains(QStringLiteral("mcp.mjs"));
    };
    QList<std::pair<qint64, bool>> tree{{daemonPid, false}}; // pid, and whether a worker is above
    for (qsizetype index = 0; index < tree.size(); ++index) {
        const auto [parent, underWorker] = tree[index];
        for (const auto& process : all) {
            const bool seen = std::any_of(tree.cbegin(), tree.cend(), [&](const auto& node) {
                return node.first == process.pid;
            });
            if (process.parent != parent || seen)
                continue;
            const bool worker = !underWorker && names(process) &&
                                std::none_of(all.cbegin(), all.cend(), [&](const auto& child) {
                                    return child.parent == process.pid && names(child);
                                });
            if (underWorker)
                sum.browser += process.seconds;
            else if (worker)
                sum.worker += process.seconds;
            tree.append({process.pid, underWorker || worker});
        }
    }
    return sum;
}

double percentile(QList<double> values, const double fraction) {
    if (values.isEmpty())
        return -1;
    std::sort(values.begin(), values.end());
    const auto index = qsizetype(std::ceil(fraction * values.size())) - 1;
    return values[qBound(qsizetype(0), index, values.size() - 1)];
}

// The time a picture of the page carries, or -1.
qint64 stampOf(const QImage& picture, const int pageWidth) {
    if (picture.isNull() || pageWidth <= 0)
        return -1;
    const double scale = double(picture.width()) / pageWidth;
    qint64 time = 0;
    for (int bit = 0; bit < bits; ++bit) {
        const QPoint at(int((bit + 0.5) * barWidth * scale), int(24 * scale));
        if (!picture.rect().contains(at))
            return -1;
        if (qGray(picture.pixel(at)) > 127)
            time |= qint64(1) << bit;
    }
    return time;
}

QString load() {
#if defined(Q_OS_WIN)
    return QStringLiteral("not reported");
#else
    double averages[3]{};
    if (getloadavg(averages, 3) != 3)
        return QStringLiteral("not reported");
    return QStringLiteral("%1 %2 %3")
        .arg(averages[0], 0, 'f', 1)
        .arg(averages[1], 0, 'f', 1)
        .arg(averages[2], 0, 'f', 1);
#endif
}

} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    const int seconds = qEnvironmentVariableIntValue("FAIFOCODE_BENCHMARK_SECONDS") > 0
                            ? qEnvironmentVariableIntValue("FAIFOCODE_BENCHMARK_SECONDS")
                            : 30;
    if (const QString missing = Path::unavailable(); !missing.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(missing));
        return 1;
    }
    Path path;
    path.pages.setPage(QString::fromUtf16(benchmarkPage));
    if (!path.open(QSize(1600, 1000))) {
        std::fprintf(stderr, "The daemon or the window did not start.\n");
        return 1;
    }
    auto agent = path.startTurn();
    if (!agent)
        return 1;
    const QString session = agent->tool("browser_create_session", {}).value("sessionId").toString();
    // A run that lacks a picture or a time has measured nothing, and must not look as if it had.
    const auto fail = [&](const QString& why) {
        std::fprintf(stderr, "%s\n", qPrintable(why));
        path.endTurn(agent);
        path.close();
        return 1;
    };

    std::printf("system: %s, %s, %d logical CPUs; Qt %s on %s\n",
                qPrintable(QSysInfo::prettyProductName()),
                qPrintable(QSysInfo::currentCpuArchitecture()), QThread::idealThreadCount(),
                qVersion(), qPrintable(QGuiApplication::platformName()));
    std::printf("load before: %s; %d s for each scenario; CPU in percent of one core\n",
                qPrintable(load()), seconds);
    std::printf("%-10s %7s %7s %7s %8s %9s %9s %8s %8s %8s %8s\n", "scenario", "fps", "p50 ms",
                "p95 ms", "samples", "KiB p50", "KiB max", "daemon", "desktop", "worker",
                "browser");

    bool connected = false;
    BrowserTabs* tabs = nullptr;
    int pageWidth = 0;
    QHash<qint64, qint64> stamps;
    QList<double> latencies;
    QList<double> sizes;
    qint64 lastStamp = -1;
    int painted = 0;
    for (auto* daemon : path.window->findChildren<faifocode::remote::DaemonClient*>() +
                            qApp->findChildren<faifocode::remote::DaemonClient*>())
        QObject::connect(daemon, &faifocode::remote::DaemonClient::noticeReceived, &application,
                         [&sizes](const QString& type, const QJsonObject& payload) {
                             if (type == QStringLiteral("browser_tab.frame"))
                                 sizes.append(payload.value("data").toString().size() * 3.0 / 4 /
                                              1024);
                         });

    // The same window with the turn running and no page open: what the CPU is without a tab.
    {
        QTest::qWait(3000);
        const Usage before = usage(path.daemonPid());
        QElapsedTimer timer;
        timer.start();
        QTest::qWait(seconds * 1000);
        const double elapsed = timer.elapsed() / 1000.0;
        const Usage after = usage(path.daemonPid());
        std::printf("%-10s %7s %7s %7s %8s %9s %9s %7.1f%% %7.1f%% %7.1f%% %7.1f%%\n", "no tab",
                    "-", "-", "-", "-", "-", "-", (after.daemon - before.daemon) / elapsed * 100,
                    (after.desktop - before.desktop) / elapsed * 100,
                    (after.worker - before.worker) / elapsed * 100,
                    (after.browser - before.browser) / elapsed * 100);
        std::fflush(stdout);
    }

    for (const char* scenario : {"rest", "changes", "scrolling", "animating"}) {
        const QString name = QLatin1String(scenario);
        const QString page = agent->open(session, path.url(name));
        BrowserPageView* view = nullptr;
        // Tabs come once asked for; the later pages take the place of the one that stayed.
        if (name == QStringLiteral("rest") && !path.showBrowser())
            return fail(QStringLiteral("No Show Browser for the %1 page.").arg(name));
        const bool shown = QTest::qWaitFor(
            [&] {
                for (auto* candidate : path.window->findChildren<BrowserPageView*>())
                    if (candidate->pageId() == page)
                        view = candidate;
                return view != nullptr;
            },
            patience);
        if (!shown)
            return fail(QStringLiteral("No tab for the %1 page.").arg(name));
        for (QWidget* widget = view->parentWidget(); widget; widget = widget->parentWidget())
            if (auto* pane = qobject_cast<QTabWidget*>(widget)) {
                pane->setCurrentWidget(view);
                break;
            }
        if (!connected) {
            tabs = path.window->findChild<BrowserTabs*>();
            QObject::connect(
                &tabs->client(), &faifocode::remote::BrowserTabClient::frameReceived, &application,
                [&](const QString&, const QString&, const qint64 frame, const QImage& picture) {
                    stamps.insert(frame, stampOf(picture, pageWidth));
                });
            connected = true;
        }
        pageWidth = view->page().viewport.width();
        const auto painting = QObject::connect(
            view, &BrowserPageView::framePainted, &application, [&](const qint64 frame) {
                const qint64 stamp = stamps.take(frame);
                ++painted;
                if (stamp < 0 || stamp == lastStamp)
                    return;
                // The first one seen may show a change from before the measurement began.
                const bool first = lastStamp < 0;
                lastStamp = stamp;
                if (first)
                    return;
                const qint64 now = QDateTime::currentMSecsSinceEpoch() % period;
                latencies.append(double((now - stamp + period) % period));
            });
        if (!QTest::qWaitFor([&] { return view->hasPicture(); }, patience))
            return fail(QStringLiteral("No picture of the %1 page.").arg(name));
        QTest::qWait(3000);
        stamps.clear();
        latencies.clear();
        sizes.clear();
        painted = 0;
        lastStamp = -1;
        const Usage before = usage(path.daemonPid());
        QElapsedTimer timer;
        timer.start();
        QTest::qWait(seconds * 1000);
        const double elapsed = timer.elapsed() / 1000.0;
        const int frames = painted;
        const Usage after = usage(path.daemonPid());
        const auto percent = [elapsed](const double from, const double to) {
            return (to - from) / elapsed * 100;
        };
        // A page at rest changes nothing, so it has no latency.
        const bool still = name == QStringLiteral("rest");
        if (!still && latencies.isEmpty())
            return fail(
                QStringLiteral("No time was read from the pictures of the %1 page.").arg(name));
        std::printf("%-10s %7.1f %7.0f %7.0f %8d %9.0f %9.0f %7.1f%% %7.1f%% %7.1f%% %7.1f%%\n",
                    scenario, frames / elapsed, still ? -1 : percentile(latencies, 0.5),
                    still ? -1 : percentile(latencies, 0.95), int(latencies.size()),
                    percentile(sizes, 0.5), percentile(sizes, 1.0),
                    percent(before.daemon, after.daemon), percent(before.desktop, after.desktop),
                    percent(before.worker, after.worker), percent(before.browser, after.browser));
        std::fflush(stdout);
        QObject::disconnect(painting);
        agent->tool("browser_close_page", {{"sessionId", session}, {"pageId", page}});
    }
    std::printf("load after: %s\n", qPrintable(load()));

    path.endTurn(agent);
    path.close();
    return 0;
}
