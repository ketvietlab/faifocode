// SPDX-License-Identifier: MPL-2.0
// FaifoTerm mock. Options make review evidence repeatable:
//   --dark|--light --zoom=1.25      theme and interface zoom
//   --cwd=<dir>                     the first tab's folder (default: home)
//   --demo                          run sample output in the first tab and open a second tab
//   --find=<text>                   open Find in terminal with <text>
//   --profile=<id>                  the second tab's profile (standard, review, dev-server)
//   --menu=<name>                   open newWindowMenu, newTabMenu, newWorktreeTabMenu,
//                                   tabProfileMenu or tabWorktreeMenu (the tab's own menu)
//   --worktrees                     label five tabs with made-up repositories and folders
//   --tab=<n>                       select tab <n>, from 0
//   --tooltip                       show the selected tab's tooltip
//   --settings=<id>                 open Settings on a profile and capture that window
//   --scroll                        scroll Settings to its end
//   --screenshot=<file>             save the window and exit
#include "FaifoAppearance.h"
#include "FaifoStyle.h"
#include "MockLocations.h"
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
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>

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
    if (parent->objectName() == QStringLiteral("tabMenu")) {
        const auto* tabs = window->findChild<QTabWidget*>()->tabBar();
        parent->popup(tabs->mapToGlobal(tabs->tabRect(tabs->currentIndex()).center()));
    } else {
        const QRect title = bar->actionGeometry(parent->menuAction());
        parent->popup(bar->mapToGlobal(title.bottomLeft()));
    }
    parent->setActiveAction(menu->menuAction());
    const QRect row = parent->actionGeometry(menu->menuAction());
    menu->popup(parent->mapToGlobal(row.topRight()));
}

// The window with the menus and the tooltip open above it.
QPixmap capture(QWidget* window) {
    QPixmap image = window->grab();
    QPainter painter(&image);
    for (QWidget* popup : QApplication::topLevelWidgets())
        if (popup->isVisible() &&
            (qobject_cast<QMenu*>(popup) != nullptr || popup->windowType() == Qt::ToolTip))
            painter.drawPixmap(popup->pos() - window->pos(), popup->grab());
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
    const QCommandLineOption worktrees(QStringLiteral("worktrees"),
                                       QStringLiteral("Open tabs in made-up worktrees."));
    const QCommandLineOption tab(QStringLiteral("tab"), QStringLiteral("Select tab <n>, from 0."),
                                 QStringLiteral("n"));
    const QCommandLineOption tooltip(QStringLiteral("tooltip"),
                                     QStringLiteral("Show the selected tab's tooltip."));
    parser.addOptions({dark, light, zoom, cwd, demo, find, profile, menu, settings, scroll,
                       worktrees, tab, tooltip, screenshot});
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
    if (parser.isSet(worktrees)) {
        window->resize(1180, 420);
        for (const MockLocation& location : mock_locations::tabs()) {
            window->addTab(first);
            window->showLocation(location);
        }
    } else if (parser.isSet(demo)) {
        window->addTab(QDir::homePath());
        window->addTab(first, extractDemoScript(), parser.value(profile));
    } else {
        window->addTab(first, {}, parser.value(profile));
    }
    window->show();
    auto* tabs = window->findChild<QTabWidget*>();
    if (parser.isSet(tab))
        tabs->setCurrentIndex(parser.value(tab).toInt());
    if (parser.isSet(worktrees))
        QTimer::singleShot(1000, window, [window] { window->currentTab()->view()->setFocus(); });
    if (parser.isSet(tooltip)) {
        QTimer::singleShot(3500, tabs, [tabs] {
            const int index = tabs->currentIndex();
            const QPoint corner = tabs->tabBar()->tabRect(index).bottomLeft();
            QToolTip::showText(tabs->tabBar()->mapToGlobal(corner), tabs->tabToolTip(index), tabs);
        });
    }
    if (parser.isSet(settings))
        ProfilesWindow::showWindow(parser.value(settings));
    if (parser.isSet(menu)) {
        // The in-window menu bar, so a capture shows the menus where they open.
        window->menuBar()->setNativeMenuBar(false);
        QTimer::singleShot(3000, window,
                           [window, name = parser.value(menu)] { openMenu(window, name); });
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
            QApplication::exit(capture(shown).save(file) ? 0 : 1);
        });
    }
    return QApplication::exec();
}
