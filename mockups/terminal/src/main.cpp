// SPDX-License-Identifier: MPL-2.0
// FaifoTerm mock. Options make review evidence repeatable:
//   --dark|--light --zoom=1.25      theme and interface zoom
//   --cwd=<dir>                     the first tab's folder (default: home)
//   --demo                          run sample output in the first tab and open a second tab
//   --find=<text>                   open Find in terminal with <text>
//   --secure                        show Secure Keyboard Entry as on (look only)
//   --app-menu                      draw the application menu into the screenshot
//   --panes=<2|3>                   split the demo tab
//   --zoomed                        zoom the focused pane
//   --narrow                        shrink the window to its smallest size
//   --marks                         mark the demo's commands and bookmark two of them
//   --profile=<id>                  the second tab's profile (standard, review, dev-server)
//   --commands=<case>               run sample commands as blocks: overview, long, menu, tooltip,
//                                   inexact or select
//   --menu=<name>                   open that menu, such as terminalBookmarksMenu, newTabMenu,
//                                   newWorktreeTabMenu or tabWorktreeMenu (the tab's own menu)
//   --worktrees                     label five tabs with made-up repositories and folders
//   --tab=<n>                       select tab <n>, from 0
//   --tooltip                       show the selected tab's tooltip
//   --settings=<id>                 open Settings on a profile and capture that window
//   --scroll                        scroll Settings to its end
//   --inspector                     open the Inspector and capture it beside the window
//   --signal=<name>                 ask before Interrupt, Terminate or Kill in the Inspector
//   --tab-title=<text>              name the tab in the Inspector
//   --no-terminal                   the Inspector of a session without a terminal here
//   --links=<text>                  print sample links and hold Cmd over <text>
//   --link-menu                     right-click that link
//   --save-group=<name>             ask for a group name; a taken one asks to replace it
//   --groups=<view>                 the window groups: list, rename, delete or empty
//   --lost-folder=<path>            say in the pane that its saved folder is gone
//   --resumed                       the demo tab as Resume opens it, above a new prompt
//   --resume-notice=<reason>        why the windows did not come back: crashed or damaged
//   --paste-question=<case>         ask before a paste: lines, control, long or command
//   --attention                     badges for a failed command, a successful one and the bell
//   --command-notifications         open Shell > Command Notifications
//   --screenshot=<file>             save the window and exit
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoStyle.h"
#include "GroupMenu.h"
#include "GroupsWindow.h"
#include "InspectorWindow.h"
#include "MockGroups.h"
#include "MockLocations.h"
#include "MockProfiles.h"
#include "ProfilesWindow.h"
#include "ResumeNotice.h"
#include "SaveGroupDialog.h"
#include "TerminalMockWindow.h"
#include "terminal/PasteQuestion.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/CommandNoticeForm.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QIcon>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>

#include <algorithm>
#include <cstdio>
#include <iterator>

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

// The script prints its commands instead of taking them from Return, so they are marked here: a
// mark, a bookmark without a name and one with a name.
void markDemo(const faifocode::TerminalTab& tab) {
    using faifocode::TerminalMarkKind;
    auto* session = tab.findChild<faifocode::TerminalSession*>();
    if (session == nullptr)
        return;
    for (int row = 0; row < session->contentLineCount(); ++row) {
        const QString text = session->lineText(row);
        const qint64 line = session->lineAt(row);
        if (text.startsWith(QStringLiteral("$ git")))
            session->marks().add({.line = line});
        else if (text == QStringLiteral("$ ls"))
            session->marks().add({.line = line, .kind = TerminalMarkKind::Bookmark});
        else if (text.startsWith(QStringLiteral("$ ctest")))
            session->marks().add({.line = line,
                                  .kind = TerminalMarkKind::Bookmark,
                                  .name = QStringLiteral("Green run")});
    }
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

// Sample pastes for the question the shipped terminal asks (core/src/terminal/PasteQuestion).
void askSamplePaste(TerminalMockWindow* window, const QString& sample) {
    QString text = QStringLiteral("cd ~/projects/faifoterm\ngit pull --rebase\n"
                                  "cmake --build build \\\n    --target faifoterm\n");
    bool bracketedPaste = false;
    if (sample == QLatin1String("control")) {
        text = QStringLiteral("echo hello\x1b[201~; echo injected");
        bracketedPaste = true;
    } else if (sample == QLatin1String("long")) {
        text.clear();
        for (int line = 1; line <= 240; ++line)
            text += QStringLiteral("INSERT INTO samples VALUES (%1);\n").arg(line);
        bracketedPaste = true;
    }
    auto source = faifocode::PasteSource::Clipboard;
    if (sample == QLatin1String("command")) {
        text = QStringLiteral("for test in session view app; do\n"
                              "    ctest --test-dir build -R terminal_$test\ndone");
        source = faifocode::PasteSource::Command;
    }
    const auto review = faifocode::paste_guard::review(text, bracketedPaste,
                                                       faifocode::PasteGuardSettings{}.lineLimit);
    faifocode::askBeforePaste(window, text, review, [](faifocode::PasteChoice) {}, source);
}

// Shows a case of demo/commands.sh the way the pointer would.
void showCommands(const faifocode::TerminalTab& tab, const QString& name) {
    faifocode::TerminalView* view = tab.view();
    auto* session = tab.findChild<faifocode::TerminalSession*>();
    if (session == nullptr)
        return;
    if (name == QLatin1String("long")) {
        view->verticalScrollBar()->setValue(session->historyLineCount() / 2);
        return;
    }
    for (const faifocode::TerminalCommand& command : session->commands()) {
        if (command.exitCode.value_or(0) == 0)
            continue;
        if (name == QLatin1String("select"))
            view->selectCommandOutput(command.id);
        // Its row in the window; nothing has scrolled in these cases.
        const int height = (view->viewport()->height() - 16) / session->rows();
        const QPoint at(5, 8 + command.promptRow * height + height / 2);
        const QPoint global = view->viewport()->mapToGlobal(at);
        if (name == QLatin1String("tooltip")) {
            QHelpEvent help(QEvent::ToolTip, at, global);
            QApplication::sendEvent(view->viewport(), &help);
        } else if (name == QLatin1String("menu") || name == QLatin1String("inexact")) {
            QContextMenuEvent press(QContextMenuEvent::Mouse, at, global);
            QApplication::sendEvent(view->viewport(), &press);
        }
        return;
    }
}

// The save dialog with `name` typed and, when that group exists, its question.
void askToSaveGroup(TerminalMockWindow* window, const QString& name) {
    faifo::Dialog* dialog = askForGroupName(window, 3, 5);
    dialog->findChild<QLineEdit*>(QStringLiteral("groupName"))->setText(name);
    if (!MockGroups::instance().idForName(name).isEmpty())
        dialog->findChild<faifo::Button*>(QStringLiteral("saveGroup"))->click();
}

void showGroups(const QString& view) {
    if (view == QLatin1String("empty"))
        MockGroups::instance().clear();
    GroupsWindow* groups = GroupsWindow::showWindow();
    if (view == QLatin1String("rename"))
        groups->startRename(QStringLiteral("servers"));
    else if (view == QLatin1String("delete"))
        groups->confirmRemoval(QStringLiteral("servers"));
}

// Moves the pointer over `text` in the terminal with Cmd held, as the user would.
void pointAtLink(const TerminalMockWindow* window, const QString& text, const bool menu) {
    faifocode::TerminalView* view = window->currentTab()->view();
    const QStringList lines = view->visibleText().split(QLatin1Char('\n'));
    const QWidget* input = view;
    const QRect cursor = input->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    const auto found = std::find_if(lines.cbegin(), lines.cend(),
                                    [&text](const QString& line) { return line.contains(text); });
    if (found == lines.cend())
        return;
    // The sample ends with the cursor at the start of the line after the last one.
    const auto row = static_cast<int>(std::distance(lines.cbegin(), found));
    const QPoint origin = view->viewport()->rect().topLeft() + QPoint(cursor.left(), 8);
    const QPoint at = origin + QPoint((static_cast<int>(found->indexOf(text)) + 1) * cursor.width(),
                                      row * cursor.height() + cursor.height() / 2);
    const QPoint global = view->viewport()->mapToGlobal(at);
    QCursor::setPos(global);
    // Moving the cursor queues a move without Cmd, which would undo the one below.
    QApplication::processEvents();
    QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton,
                     Qt::ControlModifier);
    QApplication::sendEvent(view->viewport(), &move);
    if (menu) {
        QContextMenuEvent open(QContextMenuEvent::Mouse, at, global, Qt::ControlModifier);
        QApplication::sendEvent(view->viewport(), &open);
    }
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
    const QCommandLineOption marks(QStringLiteral("marks"),
                                   QStringLiteral("Mark and bookmark the demo's commands."));
    const QCommandLineOption commands(
        QStringLiteral("commands"),
        QStringLiteral("Run sample commands: overview, long, menu, tooltip, inexact or select."),
        QStringLiteral("case"));
    const QCommandLineOption menu(QStringLiteral("menu"), QStringLiteral("Open a menu."),
                                  QStringLiteral("name"));
    const QCommandLineOption screenshot(QStringLiteral("screenshot"),
                                        QStringLiteral("Save the window to <file> and exit."),
                                        QStringLiteral("file"));
    const QCommandLineOption secure(QStringLiteral("secure"),
                                    QStringLiteral("Show Secure Keyboard Entry as on."));
    const QCommandLineOption appMenu(
        QStringLiteral("app-menu"),
        QStringLiteral("Draw the application menu into the screenshot."));
    const QCommandLineOption panes(QStringLiteral("panes"),
                                   QStringLiteral("Split the demo tab into 2 or 3 panes."),
                                   QStringLiteral("count"), QStringLiteral("1"));
    const QCommandLineOption zoomed(QStringLiteral("zoomed"),
                                    QStringLiteral("Zoom the focused pane."));
    const QCommandLineOption profile(QStringLiteral("profile"),
                                     QStringLiteral("Open the demo tab with profile <id>."),
                                     QStringLiteral("id"));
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
    const QCommandLineOption inspector(QStringLiteral("inspector"),
                                       QStringLiteral("Open the Inspector."));
    const QCommandLineOption signalName(QStringLiteral("signal"),
                                        QStringLiteral("Ask before <signal> in the Inspector."),
                                        QStringLiteral("name"));
    const QCommandLineOption tabTitle(QStringLiteral("tab-title"), QStringLiteral("Name the tab."),
                                      QStringLiteral("text"));
    const QCommandLineOption pasteQuestion(
        QStringLiteral("paste-question"),
        QStringLiteral("Ask before a sample paste: lines, control, long or command."),
        QStringLiteral("case"));
    const QCommandLineOption links(QStringLiteral("links"),
                                   QStringLiteral("Print links and hold Cmd over <text>."),
                                   QStringLiteral("text"));
    const QCommandLineOption linkMenu(QStringLiteral("link-menu"),
                                      QStringLiteral("Right-click the link of --links."));
    const QCommandLineOption attention(
        QStringLiteral("attention"),
        QStringLiteral("Badge other tabs and panes for a failed and a successful command and the "
                       "bell."));
    const QCommandLineOption commandNotifications(
        QStringLiteral("command-notifications"),
        QStringLiteral("Open Shell > Command Notifications."));
    const QCommandLineOption narrow(QStringLiteral("narrow"),
                                    QStringLiteral("Shrink the window to its smallest size."));
    const QCommandLineOption saveGroup(QStringLiteral("save-group"),
                                       QStringLiteral("Save the windows as group <name>."),
                                       QStringLiteral("name"));
    const QCommandLineOption groups(
        QStringLiteral("groups"),
        QStringLiteral("Open the window groups: list, rename, delete or empty."),
        QStringLiteral("view"));
    const QCommandLineOption lostFolder(
        QStringLiteral("lost-folder"),
        QStringLiteral("Say in the pane that its saved folder <path> is gone."),
        QStringLiteral("path"));
    const QCommandLineOption resumed(
        QStringLiteral("resumed"),
        QStringLiteral("Show the demo tab as Resume opens it, above a new prompt."));
    const QCommandLineOption resumeNotice(
        QStringLiteral("resume-notice"),
        QStringLiteral("Say why the windows did not come back: crashed or damaged."),
        QStringLiteral("reason"));
    const QCommandLineOption noTerminal(
        QStringLiteral("no-terminal"),
        QStringLiteral("Show the Inspector of a session without a terminal here."));
    parser.addOptions({dark,       light,      zoom,
                       cwd,        demo,       find,
                       marks,      commands,   secure,
                       appMenu,    panes,      zoomed,
                       profile,    menu,       settings,
                       scroll,     inspector,  signalName,
                       tabTitle,   noTerminal, pasteQuestion,
                       saveGroup,  groups,     lostFolder,
                       narrow,     worktrees,  tab,
                       tooltip,    resumed,    resumeNotice,
                       screenshot, attention,  commandNotifications,
                       links,      linkMenu});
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
    } else if (parser.isSet(commands)) {
        qputenv("FAIFOTERM_MOCK_COMMANDS", parser.value(commands).toUtf8());
        window->addTab(first, extractDemoScript(QStringLiteral("commands")), parser.value(profile));
    } else if (parser.isSet(demo)) {
        if (parser.isSet(attention)) {
            window->addTab(QDir::homePath(), extractDemoScript(QStringLiteral("log")));
            window->addTab(QDir::homePath(), extractDemoScript(QStringLiteral("server")));
        }
        window->addTab(QDir::homePath());
        window->addTab(first,
                       extractDemoScript(parser.isSet(resumed) ? QStringLiteral("resumed")
                                                               : QStringLiteral("demo")),
                       parser.value(profile));
    } else if (parser.isSet(links)) {
        window->addTab(first, extractDemoScript(QStringLiteral("links")), parser.value(profile));
    } else {
        window->addTab(first, {}, parser.value(profile));
    }
    window->setSecureKeyboardEntry(parser.isSet(secure));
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
    // After the window is laid out: a split needs the size of the pane it halves.
    QTimer::singleShot(
        500, window,
        [window, count = parser.value(panes).toInt(), zoom = parser.isSet(zoomed),
         small = parser.isSet(narrow)] {
            if (count > 1)
                window->splitPane(Qt::Horizontal, extractDemoScript(QStringLiteral("server")));
            if (count > 2)
                window->splitPane(Qt::Vertical, extractDemoScript(QStringLiteral("log")));
            window->currentPanes()->setZoomed(zoom);
            if (small)
                window->resize(window->minimumSize());
        });
    if (parser.isSet(settings))
        ProfilesWindow::showWindow(parser.value(settings));
    if (parser.isSet(marks))
        QTimer::singleShot(2500, window, [window] { markDemo(*window->currentTab()); });
    if (parser.isSet(commands))
        // The sample commands take about two seconds, and more on a busy computer.
        QTimer::singleShot(5000, window, [window, name = parser.value(commands)] {
            showCommands(*window->currentTab(), name);
        });
    if (parser.isSet(menu)) {
        // The in-window menu bar, so a capture shows the menus where they open.
        window->menuBar()->setNativeMenuBar(false);
        QTimer::singleShot(3000, window,
                           [window, name = parser.value(menu)] { openMenu(window, name); });
    }

    if (parser.isSet(inspector) || parser.isSet(signalName)) {
        QTimer::singleShot(2000, window,
                           [window, action = parser.value(signalName),
                            title = parser.value(tabTitle), none = parser.isSet(noTerminal)] {
                               if (!title.isEmpty())
                                   window->setTabTitle(title);
                               auto* panel = window->showInspector();
                               panel->selectForeground();
                               panel->confirmSignal(action);
                               if (none)
                                   panel->showWithoutTerminal();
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
    if (const QString sample = parser.value(pasteQuestion); !sample.isEmpty())
        QTimer::singleShot(3000, window, [window, sample] { askSamplePaste(window, sample); });
    if (const QString text = parser.value(links); !text.isEmpty())
        QTimer::singleShot(3000, window, [window, text, menu = parser.isSet(linkMenu)] {
            pointAtLink(window, text, menu);
        });
    if (parser.isSet(attention))
        QTimer::singleShot(3000, window, [window] {
            window->activateWindow();
            window->showSampleAttention();
        });
    if (parser.isSet(commandNotifications))
        QTimer::singleShot(3000, window,
                           [window] { faifocode::showCommandNoticeSettings(window); });
    if (const QString name = parser.value(saveGroup); !name.isEmpty())
        QTimer::singleShot(3000, window, [window, name] { askToSaveGroup(window, name); });
    if (const QString view = parser.value(groups); !view.isEmpty())
        QTimer::singleShot(3000, window, [view] { showGroups(view); });
    if (const QString folder = parser.value(lostFolder); !folder.isEmpty())
        QTimer::singleShot(1000, window,
                           [window, folder] { showLostFolder(window->currentTab(), folder); });
    if (const QString reason = parser.value(resumeNotice); !reason.isEmpty())
        QTimer::singleShot(1000, window,
                           [window, reason] { showResumeNotice(window->currentTab(), reason); });
    if (const QString file = parser.value(screenshot); !file.isEmpty()) {
        QTimer::singleShot(
            parser.isSet(commands) ? 6000 : 4000, window,
            [window, file, toEnd = parser.isSet(scroll), drawMenu = parser.isSet(appMenu)] {
                QWidget* shown = window;
                for (QWidget* top : QApplication::topLevelWidgets())
                    if (qobject_cast<ProfilesWindow*>(top) != nullptr ||
                        qobject_cast<GroupsWindow*>(top) != nullptr)
                        shown = top;
                if (auto* area = shown->findChild<QScrollArea*>(); area != nullptr && toEnd)
                    area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
                QPixmap image = capture(shown);
                if (drawMenu) {
                    QMenu* preview = window->applicationMenuPreview();
                    preview->ensurePolished();
                    preview->resize(preview->sizeHint());
                    QPainter(&image).drawPixmap(QPoint(12, 44), preview->grab());
                }
                if (auto* panel = window->findChild<InspectorWindow*>())
                    image = beside(image, panel->grab());
                QApplication::exit(image.save(file) ? 0 : 1);
            });
    }
    return QApplication::exec();
}
