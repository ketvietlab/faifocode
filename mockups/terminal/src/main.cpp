// SPDX-License-Identifier: MPL-2.0
// FaifoTerm mock. Options make review evidence repeatable:
//   --dark|--light --zoom=1.25      theme and interface zoom
//   --cwd=<dir>                     the first tab's folder (default: home)
//   --demo                          run sample output in the first tab and open a second tab
//   --find=<text>                   open Find in terminal with <text>
//   --panes=<2|3>                   split the demo tab
//   --zoomed                        zoom the focused pane
//   --screenshot=<file>             save the window and exit
#include "FaifoAppearance.h"
#include "FaifoStyle.h"
#include "TerminalMockWindow.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFontDatabase>
#include <QIcon>
#include <QLineEdit>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>

namespace {

// A demo script lives in resources; the shell needs it on disk.
QString extractDemoScript(const QString& name = QStringLiteral("demo")) {
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QString path = QDir(directory).filePath(QStringLiteral("faifoterm-mock-%1.sh").arg(name));
    QFile::remove(path);
    if (!QFile::copy(QStringLiteral(":/demo/%1.sh").arg(name), path))
        return {};
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FaifoTerm Mock"));
    QApplication::setApplicationVersion(QStringLiteral(PROJECT_VERSION));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/faifoterm.svg")));

    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption dark(QStringLiteral("dark"), QStringLiteral("Start in dark mode."));
    const QCommandLineOption light(QStringLiteral("light"), QStringLiteral("Start in light mode."));
    const QCommandLineOption zoom(QStringLiteral("zoom"), QStringLiteral("Interface zoom."),
                                  QStringLiteral("factor"), QStringLiteral("1"));
    const QCommandLineOption cwd(QStringLiteral("cwd"), QStringLiteral("The first tab's folder."),
                                 QStringLiteral("dir"));
    const QCommandLineOption demo(QStringLiteral("demo"),
                                  QStringLiteral("Run sample output and open a second tab."));
    const QCommandLineOption find(QStringLiteral("find"),
                                  QStringLiteral("Open Find in terminal with <text>."),
                                  QStringLiteral("text"));
    const QCommandLineOption screenshot(QStringLiteral("screenshot"),
                                        QStringLiteral("Save the window to <file> and exit."),
                                        QStringLiteral("file"));
    const QCommandLineOption panes(QStringLiteral("panes"),
                                   QStringLiteral("Split the demo tab into 2 or 3 panes."),
                                   QStringLiteral("count"), QStringLiteral("1"));
    const QCommandLineOption zoomed(QStringLiteral("zoomed"),
                                    QStringLiteral("Zoom the focused pane."));
    parser.addOptions({dark, light, zoom, cwd, demo, find, panes, zoomed, screenshot});
    parser.process(application);

    // Register Porto Faifo Sans and Mono before the kit reads its font families.
    QDirIterator fonts(QStringLiteral(":/fonts"), {QStringLiteral("*.ttf")}, QDir::Files);
    while (fonts.hasNext())
        if (QFontDatabase::addApplicationFont(fonts.next()) < 0)
            std::fprintf(stderr, "Could not load %s\n", qPrintable(fonts.filePath()));

    if (parser.isSet(dark))
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
    else if (parser.isSet(light))
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    faifo::Appearance::instance().setZoom(parser.value(zoom).toDouble());
    faifo::Style::install(application);

    const auto openWindow = [](const QString& directory) {
        auto* window = new TerminalMockWindow(directory);
        QObject::connect(window, &TerminalMockWindow::newWindowRequested, window,
                         [](const QString& next) {
                             auto* another = new TerminalMockWindow(next);
                             another->addTab(next);
                             another->show();
                         });
        return window;
    };
    TerminalMockWindow* window = openWindow(parser.value(cwd));
    const QString first = parser.value(cwd).isEmpty() ? QDir::homePath() : parser.value(cwd);
    if (parser.isSet(demo)) {
        window->addTab(QDir::homePath());
        window->addTab(first, extractDemoScript());
    } else {
        window->addTab(first);
    }
    window->show();
    // After the window is laid out: a split needs the size of the pane it halves.
    QTimer::singleShot(
        500, window, [window, count = parser.value(panes).toInt(), zoom = parser.isSet(zoomed)] {
            if (count > 1)
                window->splitPane(Qt::Horizontal, extractDemoScript(QStringLiteral("server")));
            if (count > 2)
                window->splitPane(Qt::Vertical, extractDemoScript(QStringLiteral("log")));
            window->currentPanes()->setZoomed(zoom);
        });

    if (const QString text = parser.value(find); !text.isEmpty()) {
        QTimer::singleShot(3000, window, [window, text] {
            if (faifocode::TerminalTab* tab = window->currentTab()) {
                tab->view()->openSearch();
                if (auto* edit =
                        tab->view()->findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit")))
                    edit->setText(text);
            }
        });
    }
    if (const QString file = parser.value(screenshot); !file.isEmpty()) {
        QTimer::singleShot(4000, window, [window, file] {
            QApplication::exit(window->grab().save(file) ? 0 : 1);
        });
    }
    return QApplication::exec();
}
