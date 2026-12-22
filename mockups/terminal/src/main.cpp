// SPDX-License-Identifier: MPL-2.0
// FaifoTerm mock. Options make review evidence repeatable:
//   --dark|--light --zoom=1.25      theme and interface zoom
//   --cwd=<dir>                     the first tab's folder (default: home)
//   --demo                          run sample output in the first tab and open a second tab
//   --find=<text>                   open Find in terminal with <text>
//   --profile=<id>                  the second tab's profile (standard, review, dev-server)
//   --menu=<name>                   open newWindowMenu, newTabMenu or tabProfileMenu
//   --settings=<id>                 open Settings on a profile and capture that window
//   --scroll                        scroll Settings to its end
//   --inspector                     open the Inspector and capture it beside the window
//   --signal=<name>                 ask before Interrupt, Terminate or Kill in the Inspector
//   --tab-title=<text>              name the tab in the Inspector
//   --screenshot=<file>             save the window and exit
#include "FaifoAppearance.h"
#include "FaifoStyle.h"
#include "InspectorWindow.h"
#include "MockProfiles.h"
#include "ProfilesWindow.h"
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
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>

namespace {

// The demo script lives in resources; the shell needs it on disk.
QString extractDemoScript() {
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QString path = QDir(directory).filePath(QStringLiteral("faifoterm-mock-demo.sh"));
    QFile::remove(path);
    if (!QFile::copy(QStringLiteral(":/demo/demo.sh"), path))
        return {};
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

// Opens the menu that holds `name` and then `name` itself, as the pointer would.
void openMenu(const QWidget* window, const QString& name) {
    auto* menu = window->findChild<QMenu*>(name);
    auto* parent = menu == nullptr ? nullptr : qobject_cast<QMenu*>(menu->parentWidget());
    auto* bar = window->findChild<QMenuBar*>();
    if (parent == nullptr || bar == nullptr)
        return;
    const QRect title = bar->actionGeometry(parent->menuAction());
    parent->popup(bar->mapToGlobal(title.bottomLeft()));
    parent->setActiveAction(menu->menuAction());
    const QRect row = parent->actionGeometry(menu->menuAction());
    menu->popup(parent->mapToGlobal(row.topRight()));
}

// The window with the menus open above it.
QPixmap capture(QWidget* window) {
    QPixmap image = window->grab();
    QPainter painter(&image);
    for (QWidget* popup : QApplication::topLevelWidgets())
        if (qobject_cast<QMenu*>(popup) != nullptr && popup->isVisible())
            painter.drawPixmap(popup->pos() - window->pos(), popup->grab());
    return image;
}

// The window and the panel next to it, on the page colour.
QPixmap beside(const QPixmap& window, const QPixmap& panel) {
    const qreal ratio = window.devicePixelRatio();
    constexpr int gap = 16;
    const QSize left = window.deviceIndependentSize().toSize();
    const QSize right = panel.deviceIndependentSize().toSize();
    QPixmap image(QSize(left.width() + right.width() + 3 * gap,
                        qMax(left.height(), right.height()) + 2 * gap) *
                  ratio);
    image.setDevicePixelRatio(ratio);
    image.fill(Qt::gray);
    QPainter painter(&image);
    painter.drawPixmap(gap, gap, window);
    painter.drawPixmap(left.width() + 2 * gap, gap, panel);
    return image;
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
    const QCommandLineOption profile(QStringLiteral("profile"),
                                     QStringLiteral("Open the demo tab with profile <id>."),
                                     QStringLiteral("id"));
    const QCommandLineOption menu(QStringLiteral("menu"), QStringLiteral("Open a profile menu."),
                                  QStringLiteral("name"));
    const QCommandLineOption settings(QStringLiteral("settings"),
                                      QStringLiteral("Open Settings on profile <id>."),
                                      QStringLiteral("id"));
    const QCommandLineOption scroll(QStringLiteral("scroll"),
                                    QStringLiteral("Scroll Settings to its end."));
    const QCommandLineOption inspector(QStringLiteral("inspector"),
                                       QStringLiteral("Open the Inspector."));
    const QCommandLineOption signalName(QStringLiteral("signal"),
                                        QStringLiteral("Ask before <signal> in the Inspector."),
                                        QStringLiteral("name"));
    const QCommandLineOption tabTitle(QStringLiteral("tab-title"), QStringLiteral("Name the tab."),
                                      QStringLiteral("text"));
    parser.addOptions({dark, light, zoom, cwd, demo, find, profile, menu, settings, scroll,
                       inspector, signalName, tabTitle, screenshot});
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
                         [](const QString& next, const QString& id) {
                             auto* another = new TerminalMockWindow(next);
                             another->addTab(next, {}, id);
                             another->show();
                         });
        return window;
    };
    TerminalMockWindow* window = openWindow(parser.value(cwd));
    const QString first = parser.value(cwd).isEmpty() ? QDir::homePath() : parser.value(cwd);
    if (parser.isSet(demo)) {
        window->addTab(QDir::homePath());
        window->addTab(first, extractDemoScript(), parser.value(profile));
    } else {
        window->addTab(first, {}, parser.value(profile));
    }
    window->show();
    if (parser.isSet(settings))
        ProfilesWindow::showWindow(parser.value(settings));
    if (parser.isSet(menu)) {
        // The in-window menu bar, so a capture shows the menus where they open.
        window->menuBar()->setNativeMenuBar(false);
        QTimer::singleShot(3000, window,
                           [window, name = parser.value(menu)] { openMenu(window, name); });
    }

    if (parser.isSet(inspector) || parser.isSet(signalName)) {
        QTimer::singleShot(
            2000, window,
            [window, action = parser.value(signalName), title = parser.value(tabTitle)] {
                if (!title.isEmpty())
                    window->setTabTitle(title);
                auto* panel = window->showInspector();
                panel->selectForeground();
                panel->confirmSignal(action);
            });
    }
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
        QTimer::singleShot(4000, window, [window, file, toEnd = parser.isSet(scroll)] {
            QWidget* shown = window;
            for (QWidget* top : QApplication::topLevelWidgets())
                if (qobject_cast<ProfilesWindow*>(top) != nullptr)
                    shown = top;
            if (auto* area = shown->findChild<QScrollArea*>(); area != nullptr && toEnd)
                area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
            QPixmap image = capture(shown);
            if (auto* panel = window->findChild<InspectorWindow*>())
                image = beside(image, panel->grab());
            QApplication::exit(image.save(file) ? 0 : 1);
        });
    }
    return QApplication::exec();
}
