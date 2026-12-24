#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/ConversationViewLayout.h"
#include "app/MainWindow.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "ui/Theme.h"
#include "workspace/ExplorerPanel.h"

#include "FaifoAppearance.h"
#include "SidebarDestinations.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QProcess>
#include <QQuickItem>
#include <QQuickView>
#include <QScopeGuard>
#include <QSettings>
#include <QSplitter>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest>

#include <algorithm>

using namespace faifocode;
using conversation_view::View;

namespace {

int windowX(const QWidget* widget) { return widget->mapTo(widget->window(), QPoint()).x(); }

qreal px(const qreal value) {
    return faifo::Appearance::scale(value, faifo::Appearance::instance().zoom());
}

bool run(const QString& folder, const QStringList& arguments) {
    QProcess git;
    git.setWorkingDirectory(folder);
    git.start(QStringLiteral("git"), arguments);
    return git.waitForFinished(10000) && git.exitStatus() == QProcess::NormalExit &&
           git.exitCode() == 0;
}

bool writeFile(const QString& path, const QByteArray& text) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(text) == text.size();
}

QQuickItem* item(QQuickView* view, const char* name) {
    if (view == nullptr || view->rootObject() == nullptr)
        return nullptr;
    if (view->rootObject()->objectName() == QLatin1String(name))
        return view->rootObject();
    return view->rootObject()->findChild<QQuickItem*>(QString::fromLatin1(name));
}

// The header bar's own QML window (AgentWorkspaceView::createHeaderBar).
QQuickView* headerBarView() {
    for (QWindow* window : QGuiApplication::allWindows()) {
        auto* view = qobject_cast<QQuickView*>(window);
        if (view != nullptr && view->rootObject() != nullptr &&
            view->rootObject()->objectName() == QLatin1String("agentWorkspaceHeaderBar"))
            return view;
    }
    return nullptr;
}

QAction* actionNamed(const MainWindow& window, const QString& text) {
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == text)
            return action;
    return nullptr;
}

// The window has read its Git status: the status bar's Git button names the branch.
bool gitStatusRead(const MainWindow& window) {
    const auto buttons = window.findChildren<QToolButton*>();
    return std::any_of(buttons.cbegin(), buttons.cend(), [](const QToolButton* button) {
        return button->text().startsWith(QStringLiteral("Git: main"));
    });
}

// The window as it looks: the widgets, with each visible QML view (the transcript, the header
// bar) painted where its container sits; a widget grab leaves those containers empty.
QImage windowPicture(QWidget& window) {
    QImage picture = window.grab().toImage();
    QPainter painter(&picture);
    const QPoint origin = window.windowHandle()->mapToGlobal(QPoint());
    for (QWindow* child : QGuiApplication::allWindows()) {
        auto* view = qobject_cast<QQuickView*>(child);
        if (view == nullptr || !view->isVisible() || view->transientParent() != nullptr ||
            view == window.windowHandle())
            continue;
        QWindow* top = view;
        while (top->parent() != nullptr)
            top = top->parent();
        if (top != window.windowHandle())
            continue;
        painter.drawImage(view->mapToGlobal(QPoint()) - origin, view->grabWindow());
    }
    return picture;
}

int diffTabs(const QTabWidget* tabs) {
    int count = 0;
    for (int index = 0; tabs != nullptr && index < tabs->count(); ++index)
        count += qobject_cast<GitDiffView*>(tabs->widget(index)) != nullptr ? 1 : 0;
    return count;
}

} // namespace

// The mock's per-conversation views (step 4 of the mock-to-app plan): the header's Git | Editor |
// Chat switch, View > Git/Editor/Chat View, Git > Source Control and the 1600 point breakpoint.
class ConversationViewsTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings_;
    QTemporaryDir repository_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && repository_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeConversationViewsTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());

        const QString root = repository_.path();
        QVERIFY(run(root, {"init", "-q", "-b", "main"}));
        QVERIFY(run(root, {"config", "user.email", "views@example.invalid"}));
        QVERIFY(run(root, {"config", "user.name", "Views"}));
        QVERIFY(run(root, {"config", "commit.gpgsign", "false"}));
        QVERIFY(writeFile(repository_.filePath("trail.txt"), "first\n"));
        QVERIFY(run(root, {"add", "trail.txt"}));
        QVERIFY(run(root, {"commit", "-q", "-m", "Start"}));
        QVERIFY(writeFile(repository_.filePath("trail.txt"), "first\nchanged\n"));
    }
    void init() { QSettings().clear(); }

    void gitShowsTheFirstLiveEditInTheExecutionWorktree() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString linked = directory.filePath("execution");
        const QString root = QFileInfo(repository_.path()).canonicalFilePath();
        QVERIFY(run(root, {"worktree", "add", "-qb", "agent-live-edit", linked}));
        const auto removeWorktree =
            qScopeGuard([&] { run(root, {"worktree", "remove", "--force", linked}); });
        const QString checkout = QFileInfo(linked).canonicalFilePath();
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1440, 900);
        window.openFolder(root);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* manager = window.findChild<AgentSessionManager*>();
        auto* workspace = window.findChild<AgentWorkspaceView*>();
        auto* git = window.findChild<GitService*>();
        QVERIFY(manager && workspace && git);
        QCOMPARE(workspace->activePath(), root);
        // A turn retained under its original conversation path can execute in another checkout.
        emit manager->executionContextChanged(root, manager->activeConversationId(root),
                                              QStringLiteral("agent-live-edit"), checkout, 2);
        QCOMPARE(workspace->executionPath(), checkout);
        QTRY_COMPARE(git->snapshot().repositoryRoot, checkout);

        auto* action = window.findChild<QAction*>(QStringLiteral("gitViewAction"));
        QVERIFY(action);
        QSignalSpy snapshots(git, &GitService::snapshotChanged);
        action->trigger();
        auto* tree = window.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
        QVERIFY(tree);
        QTRY_VERIFY(!snapshots.isEmpty());
        QCOMPARE(tree->topLevelItemCount(), 0);

        emit manager->sessionStateChanged(root, QStringLiteral("Agent"), QStringLiteral("Working…"),
                                          true);
        QVERIFY(writeFile(QDir(checkout).filePath("trail.txt"), "edited by the agent\n"));
        // A completed tool can arrive via an appended daemon group and never be updated.
        emit manager->messageAppended(root, 0, {{"kind", "tool"}, {"subtype", "daemonGroup"}});
        QTRY_VERIFY_WITH_TIMEOUT(
            !tree->findItems(QStringLiteral("trail.txt"), Qt::MatchExactly | Qt::MatchRecursive)
                 .isEmpty(),
            3000);
        QCOMPARE(git->snapshot().repositoryRoot, checkout);
        QCOMPARE(git->snapshot().files.size(), 1);
        QVERIFY(git->snapshot().files.constFirst().hasUnstagedChange());
    }

    // The Git view opens the first change's diff itself. Clicking that change in Source Control
    // shows the same diff, so it must reuse the tab rather than add a second one beside it.
    void aClickReusesTheDiffTheGitViewOpened_data() {
        QTest::addColumn<bool>("newFile");
        QTest::addColumn<bool>("stageFirst");
        QTest::addColumn<bool>("editAgain");
        QTest::newRow("working tree") << false << false << false;
        QTest::newRow("new file") << true << false << false;
        QTest::newRow("staged") << false << true << false;
        QTest::newRow("staged and edited again") << false << true << true;
    }

    void aClickReusesTheDiffTheGitViewOpened() {
        QFETCH(bool, newFile);
        QFETCH(bool, stageFirst);
        QFETCH(bool, editAgain);
        QTemporaryDir repository;
        const QString root = QFileInfo(repository.path()).canonicalFilePath();
        QVERIFY(run(root, {"init", "-q", "-b", "main"}));
        QVERIFY(run(root, {"config", "user.email", "views@example.invalid"}));
        QVERIFY(run(root, {"config", "user.name", "Views"}));
        QVERIFY(run(root, {"config", "commit.gpgsign", "false"}));
        const QString notes = QDir(root).filePath("notes.txt");
        // A new file is one the start commit does not have.
        const QString committed =
            newFile ? QStringLiteral("kept.txt") : QStringLiteral("notes.txt");
        QVERIFY(writeFile(QDir(root).filePath(committed), "first\n"));
        QVERIFY(run(root, {"add", "."}));
        QVERIFY(run(root, {"commit", "-q", "-m", "Start"}));
        QVERIFY(writeFile(notes, "first\nsecond\n"));
        if (stageFirst)
            QVERIFY(run(root, {"add", "notes.txt"}));
        if (editAgain)
            QVERIFY(writeFile(notes, "first\nsecond\nthird\n"));

        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1440, 900);
        window.openFolder(root);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(gitStatusRead(window));
        auto* git = window.findChild<GitService*>();
        QVERIFY(git);
        QSignalSpy diffs(git, &GitService::diffReady);

        window.findChild<QAction*>(QStringLiteral("gitViewAction"))->trigger();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        auto* tree = window.findChild<QTreeWidget*>(QStringLiteral("sourceControlFiles"));
        QVERIFY(tabs && tree);
        QTRY_VERIFY(!diffs.isEmpty());
        QCOMPARE(diffTabs(tabs), 1);

        QTRY_VERIFY(tree->isVisible());
        const auto rows =
            tree->findItems(QStringLiteral("notes.txt"), Qt::MatchExactly | Qt::MatchRecursive);
        QVERIFY(!rows.isEmpty());
        // The first of the rows is the one in Changes when the file is in both groups.
        const QPoint row = tree->visualItemRect(rows.constFirst()).center();
        for (int click = 0; click < 2; ++click) {
            diffs.clear();
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, row);
            QTRY_VERIFY(!diffs.isEmpty());
            QCOMPARE(diffTabs(tabs), 1);
            // A second click soon after the first would be a double click, which opens the file.
            QTest::qWait(QApplication::doubleClickInterval() + 50);
        }

        // Activating the row still opens the file itself.
        GitChangesPanel* panel = nullptr;
        for (auto* up = tree->parentWidget(); up && !panel; up = up->parentWidget())
            panel = qobject_cast<GitChangesPanel*>(up);
        QVERIFY(panel);
        QSignalSpy opened(panel, &GitChangesPanel::fileOpenRequested);
        const auto fileIsOpen = [tabs] {
            for (int index = 0; index < tabs->count(); ++index) {
                const auto* editor = qobject_cast<EditorWidget*>(tabs->widget(index));
                if (editor != nullptr &&
                    QFileInfo(editor->document().filePath()).fileName() == "notes.txt")
                    return true;
            }
            return false;
        };
        const auto openTabs = [tabs] {
            QStringList names;
            for (int index = 0; index < tabs->count(); ++index)
                names.append(tabs->tabText(index) + ' ' + tabs->tabToolTip(index));
            return names.join(QStringLiteral(" | "));
        };
        QVERIFY(!fileIsOpen());
        // The clicks may have let Git rebuild the list, so the row is looked up again.
        const auto current =
            tree->findItems(QStringLiteral("notes.txt"), Qt::MatchExactly | Qt::MatchRecursive);
        QVERIFY(!current.isEmpty());
        tree->setFocus();
        tree->setCurrentItem(current.constFirst());
#ifdef Q_OS_MACOS
        // Return does not activate a row on macOS, so the activation is sent itself.
        Q_EMIT tree->itemActivated(current.constFirst(), 0);
#else
        QTest::keyClick(tree, Qt::Key_Return);
#endif
        QCOMPARE(opened.size(), 1);
        QTRY_VERIFY2(fileIsOpen(), qPrintable(openTabs()));
        QCOMPARE(diffTabs(tabs), 1);
    }

    // WorkspaceScreen.preferredChat: below 1600 points the explorer and the change list give up
    // 15%; from 1600 the conversation beside them takes 20% more. A narrow window drops the
    // explorer first; Git's change list stays.
    void layoutFollowsTheBreakpoint() {
        QCOMPARE(conversation_view::fromName(QStringLiteral("editor")), View::Editor);
        QCOMPARE(conversation_view::fromName(QStringLiteral("git")), View::Git);
        QCOMPARE(conversation_view::fromName(QStringLiteral("anything")), View::Chat);
        QCOMPARE(conversation_view::name(View::Git), QStringLiteral("git"));

        const auto chat = conversation_view::layout(View::Chat, 1200, 1440, 1.0);
        QCOMPARE(chat.chatWidth, 1200);
        QCOMPARE(chat.listWidth, 0);

        const auto narrow = conversation_view::layout(View::Editor, 1200, 1440, 1.0);
        QCOMPARE(narrow.listWidth, 211);
        QCOMPARE(narrow.chatWidth, 396);
        QCOMPARE(narrow.contentWidth, 1200 - 211 - 396 - 2);

        const auto wide = conversation_view::layout(View::Editor, 1360, 1600, 1.0);
        QCOMPARE(wide.listWidth, 248);
        QCOMPARE(wide.chatWidth, 435);
        QCOMPARE(wide.contentWidth, 1360 - 248 - 435 - 2);

        const auto small = conversation_view::layout(View::Editor, 700, 940, 1.0);
        QCOMPARE(small.listWidth, 0);
        QCOMPARE(small.chatWidth, 320);
        QCOMPARE(small.contentWidth, 700 - 320 - 1);

        const auto git = conversation_view::layout(View::Git, 700, 940, 1.0);
        QCOMPARE(git.listWidth, 211);
        QCOMPARE(git.chatWidth, 240);
        QCOMPARE(git.contentWidth, 700 - 211 - 240 - 2);

        const auto zoomed = conversation_view::layout(View::Editor, 1200, 1440, 1.25);
        QCOMPARE(zoomed.listWidth, 264);
        QCOMPARE(zoomed.chatWidth, 400);
    }

    // From 1600 points (a 16-inch MacBook Pro's 1728) the conversation takes 32% of the
    // workspace, from 384 to 576 points; below it the defaults stay as they were.
    void wideWindowsGiveTheConversationMoreRoom() {
        const auto laptop = conversation_view::layout(View::Editor, 1680, 1728, 1.0);
        QCOMPARE(laptop.listWidth, 248);
        QCOMPARE(laptop.chatWidth, 538);
        QCOMPARE(laptop.contentWidth, 1680 - 248 - 538 - 2);
        QVERIFY(laptop.chatWidth >
                conversation_view::layout(View::Editor, 1550, 1599, 1.0).chatWidth + 100);
        QCOMPARE(conversation_view::layout(View::Editor, 1550, 1599, 1.0).chatWidth, 400);
        QCOMPARE(conversation_view::layout(View::Git, 1600, 1648, 1.0).chatWidth, 512);
        QCOMPARE(conversation_view::layout(View::Editor, 2500, 2560, 1.0).chatWidth, 576);
        QCOMPARE(conversation_view::layout(View::Editor, 1680, 1728, 1.25).chatWidth, 538);
        QCOMPARE(conversation_view::layout(View::Editor, 2500, 2560, 1.25).chatWidth, 720);
    }

    // Dragged widths replace the defaults, at the interface zoom. A window too narrow for them
    // narrows the conversation before it folds the explorer away.
    void draggedWidthsReplaceTheDefaults() {
        const conversation_view::DraggedWidths dragged{.list = 320, .chat = 500};
        const auto sized = conversation_view::layout(View::Editor, 1680, 1728, 1.0, dragged);
        QCOMPARE(sized.listWidth, 320);
        QCOMPARE(sized.chatWidth, 500);
        QCOMPARE(sized.contentWidth, 1680 - 320 - 500 - 2);

        const auto zoomed = conversation_view::layout(View::Editor, 1680, 1728, 1.25, dragged);
        QCOMPARE(zoomed.listWidth, 400);
        QCOMPARE(zoomed.chatWidth, 625);

        const auto narrow = conversation_view::layout(View::Editor, 900, 1140, 1.0, dragged);
        QCOMPARE(narrow.listWidth, 320);
        QCOMPARE(narrow.chatWidth, 900 - 320 - 240 - 1);

        const auto chatOnly =
            conversation_view::layout(View::Editor, 1200, 1440, 1.0, {.list = 0, .chat = 600});
        QCOMPARE(chatOnly.listWidth, 211);
        QCOMPARE(chatOnly.chatWidth, 600);
    }

    // With FAIFOCODE_CONVERSATION_VIEWS_CAPTURE set to a folder, saves the Editor view of a
    // 1728 x 1117 window (a 16-inch MacBook Pro) as it opens (editor-default.png), after the
    // explorer and the conversation are dragged wider (editor-dragged.png) and after another
    // file opens from the explorer (editor-opened.png).
    void captureEditorViewWidths() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_CONVERSATION_VIEWS_CAPTURE");
        if (folder.isEmpty())
            QSKIP("FAIFOCODE_CONVERSATION_VIEWS_CAPTURE is not set");
        QVERIFY(QDir().mkpath(folder));
        const QString notes = repository_.filePath("notes");
        QVERIFY(QDir().mkpath(notes));
        const auto cleanup = qScopeGuard([notes] { QDir(notes).removeRecursively(); });
        for (const char* name : {"desktop-workspace-metadata-20261018.md", "mobile-api-analysis.md",
                                 "native-workspaces.md", "daemon-backend-handoff.md",
                                 "domain-cutover.md", "runner-protocol.md"})
            QVERIFY(writeFile(QDir(notes).filePath(QString::fromLatin1(name)),
                              "# Notes\n\nA file to open from the explorer.\n"));
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1728, 1117);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<AgentWorkspaceView*>();
        QVERIFY(view);
        auto* split = qobject_cast<QSplitter*>(view->parentWidget());
        QTRY_VERIFY(gitStatusRead(window));
        window.findChild<QAction*>(QStringLiteral("editorViewAction"))->trigger();
        auto* explorer = window.findChild<ExplorerPanel*>();
        auto* pane = window.findChild<QWidget*>(QStringLiteral("agentDetailPane"));
        QVERIFY(explorer && pane);
        QTRY_VERIFY(explorer->isVisible() && pane->isVisible());
        emit explorer->fileOpenRequested(QDir(notes).filePath(QStringLiteral("domain-cutover.md")));
        QTest::qWait(500);
        const auto save = [&](const char* name) {
            QTest::qWait(300);
            const QImage picture = windowPicture(window);
            QVERIFY(picture.save(QDir(folder).filePath(QString::fromLatin1(name))));
            qInfo() << name << "explorer" << explorer->width() << "content" << pane->width()
                    << "conversation" << view->width();
        };
        save("editor-default.png");

        const int list = qRound(px(340));
        const int chat = view->width() + qRound(px(120));
        QList<int> sizes(split->count(), 0);
        sizes[split->indexOf(explorer)] = list;
        sizes[split->indexOf(view)] = chat;
        sizes[split->indexOf(pane)] = split->width() - list - chat - 2;
        split->setSizes(sizes);
        QVERIFY(QMetaObject::invokeMethod(split, "splitterMoved", Q_ARG(int, list),
                                          Q_ARG(int, split->indexOf(explorer) + 1)));
        save("editor-dragged.png");

        emit explorer->fileOpenRequested(
            QDir(notes).filePath(QStringLiteral("desktop-workspace-metadata-20261018.md")));
        save("editor-opened.png");
    }

    // The columns the user dragged in Editor survive opening and switching files, other
    // conversations and window resizes; a new window starts from the defaults.
    void draggedWidthsSurviveOpeningFiles() {
        QVERIFY(writeFile(repository_.filePath("second.md"), "second\n"));
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1440, 900);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<AgentWorkspaceView*>();
        QVERIFY(view);
        auto* split = qobject_cast<QSplitter*>(view->parentWidget());
        QVERIFY(split);
        QTRY_VERIFY(gitStatusRead(window));
        window.findChild<QAction*>(QStringLiteral("editorViewAction"))->trigger();
        auto* explorer = window.findChild<ExplorerPanel*>();
        auto* pane = window.findChild<QWidget*>(QStringLiteral("agentDetailPane"));
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(explorer && pane && tabs);
        QTRY_VERIFY(explorer->isVisible() && pane->isVisible());
        const auto defaults = conversation_view::layout(
            View::Editor, split->width(), window.width(), faifo::Appearance::instance().zoom());
        QTRY_COMPARE(view->width(), defaults.chatWidth);

        // The user drags the explorer wider and the conversation wider.
        const int list = defaults.listWidth + 120;
        const int chat = defaults.chatWidth + 140;
        QList<int> sizes(split->count(), 0);
        sizes[split->indexOf(explorer)] = list;
        sizes[split->indexOf(view)] = chat;
        sizes[split->indexOf(pane)] = split->width() - list - chat - 2;
        split->setSizes(sizes);
        QVERIFY(QMetaObject::invokeMethod(split, "splitterMoved", Q_ARG(int, list),
                                          Q_ARG(int, split->indexOf(explorer) + 1)));
        QCOMPARE(explorer->width(), list);
        QCOMPARE(view->width(), chat);
        const auto keeps = [&] { return explorer->width() == list && view->width() == chat; };

        // Opening another file from the explorer, and going back to the first.
        emit explorer->fileOpenRequested(repository_.filePath("second.md"));
        QTRY_COMPARE(tabs->count(), 2);
        QCoreApplication::processEvents();
        QVERIFY(keeps());
        tabs->setCurrentIndex(0);
        QCoreApplication::processEvents();
        QVERIFY(keeps());

        // Another conversation, then back to this one in Editor.
        const QString conversation = view->activePath();
        QTemporaryDir other;
        view->setActivePath(other.path());
        QCOMPARE(view->conversationView(), QStringLiteral("chat"));
        view->setActivePath(conversation);
        QCOMPARE(view->conversationView(), QStringLiteral("editor"));
        QTRY_VERIFY(explorer->isVisible());
        QTRY_VERIFY(keeps());

        // A narrower window narrows the conversation first; widening it again restores both.
        window.resize(1100, 900);
        QTRY_COMPARE(window.width(), 1100);
        QTRY_VERIFY(view->width() < chat);
        QVERIFY(explorer->isVisible());
        QCOMPARE(explorer->width(), list);
        window.resize(1440, 900);
        QTRY_COMPARE(window.width(), 1440);
        QTRY_VERIFY(keeps());

        // Git keeps the conversation where it was dragged.
        window.findChild<QAction*>(QStringLiteral("gitViewAction"))->trigger();
        auto* changes = window.findChild<GitChangesPanel*>();
        QVERIFY(changes);
        QTRY_VERIFY(changes->isVisible());
        QTRY_COMPARE(view->width(), chat);
        QCOMPARE(changes->width(), list);

        auto* outdated = changes->findChild<QWidget*>(QStringLiteral("gitStatusOutdated"));
        auto* service = window.findChild<GitService*>();
        QVERIFY(outdated && service);
        QVERIFY(!outdated->isVisible());
        emit service->statusOutdatedChanged(true);
        QVERIFY(outdated->isVisible());
        emit service->statusOutdatedChanged(false);
        QVERIFY(!outdated->isVisible());
    }

    void eachConversationKeepsItsView() {
        ThemeManager theme(*qApp);
        MainWindow window(theme);
        window.resize(1440, 900);
        window.openFolder(repository_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<AgentWorkspaceView*>();
        QVERIFY(view);
        auto* split = qobject_cast<QSplitter*>(view->parentWidget());
        QVERIFY(split);
        // The window's Git status has been read: its status button names the branch.
        QTRY_VERIFY(gitStatusRead(window));

        // Chat: the switch leads the header, after where its content used to start.
        QTRY_VERIFY(item(view->quickView(), "conversationViewSwitch"));
        auto* header = item(view->quickView(), "agentWorkspaceHeader");
        auto* viewSwitch = item(view->quickView(), "conversationViewSwitch");
        QTRY_VERIFY(viewSwitch->isVisible());
        const qreal switchX = viewSwitch->x();
        QCOMPARE(switchX, header->property("contentStart").toReal() - px(6));
        QCOMPARE(viewSwitch->property("currentIndex").toInt(), 2);
        QVERIFY(window.findChild<QAction*>(QStringLiteral("chatViewAction"))->isChecked());

        // Editor: the explorer, the content and the conversation on the right, under the header
        // bar across the window. The editor opens the first changed file.
        QVERIFY(QMetaObject::invokeMethod(viewSwitch, "select", Q_ARG(QVariant, 1)));
        QCOMPARE(view->conversationView(), QStringLiteral("editor"));
        auto* bar = window.findChild<QWidget*>(QStringLiteral("agentWorkspaceHeaderBar"));
        QVERIFY(bar);
        QTRY_VERIFY(bar->isVisible());
        QTRY_VERIFY(!header->isVisible());
        QTRY_VERIFY(headerBarView());
        auto* barSwitch = item(headerBarView(), "conversationViewSwitch");
        QVERIFY(barSwitch && barSwitch->isVisible());
        QCOMPARE(barSwitch->x(), switchX);
        QCOMPARE(barSwitch->property("currentIndex").toInt(), 1);
        auto* explorer = window.findChild<ExplorerPanel*>();
        auto* pane = window.findChild<QWidget*>(QStringLiteral("agentDetailPane"));
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(explorer && pane && tabs);
        QTRY_VERIFY(explorer->isVisible() && pane->isVisible());
        QVERIFY(windowX(explorer) < windowX(pane));
        QVERIFY(windowX(pane) < windowX(view));
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->tabToolTip(0),
                 QFileInfo(repository_.filePath("trail.txt")).canonicalFilePath());
        const auto expected = [&window, split](const View shown) {
            return conversation_view::layout(shown, split->width(), window.width(),
                                             faifo::Appearance::instance().zoom());
        };
        QTRY_COMPARE(view->width(), expected(View::Editor).chatWidth);
        QCOMPARE(explorer->width(), expected(View::Editor).listWidth);
        QVERIFY(window.findChild<QAction*>(QStringLiteral("editorViewAction"))->isChecked());

        // From 1600 points the conversation takes 20% more; a narrow window drops the explorer.
        window.resize(1700, 900);
        QTRY_COMPARE(window.width(), 1700);
        QTRY_COMPARE(explorer->width(), qRound(px(248)));
        QTRY_COMPARE(view->width(), expected(View::Editor).chatWidth);
        window.resize(900, 700);
        QTRY_VERIFY(!explorer->isVisible());
        QTRY_COMPARE(view->width(), expected(View::Editor).chatWidth);
        window.resize(1440, 900);
        QTRY_VERIFY(explorer->isVisible());

        // Git, from the View menu: the changes and the first change's diff in the middle.
        window.findChild<QAction*>(QStringLiteral("gitViewAction"))->trigger();
        QCOMPARE(view->conversationView(), QStringLiteral("git"));
        auto* changes = window.findChild<GitChangesPanel*>();
        QVERIFY(changes);
        QTRY_VERIFY(changes->isVisible());
        QVERIFY(!explorer->isVisible());
        QVERIFY(windowX(changes) < windowX(pane) && windowX(pane) < windowX(view));
        QTRY_COMPARE(diffTabs(tabs), 1);
        QTRY_COMPARE(barSwitch->property("currentIndex").toInt(), 0);
        QTRY_COMPARE(view->width(), expected(View::Git).chatWidth);

        // Another conversation opens in its own view, and this one keeps Git.
        const QString conversation = view->activePath();
        QTemporaryDir other;
        view->setActivePath(other.path());
        QCOMPARE(view->conversationView(), QStringLiteral("chat"));
        QTRY_VERIFY(!bar->isVisible());
        QVERIFY(!changes->isVisible());
        QTRY_VERIFY(header->isVisible());
        QVERIFY(windowX(view) < windowX(pane));
        view->setActivePath(conversation);
        QCOMPARE(view->conversationView(), QStringLiteral("git"));
        QTRY_VERIFY(bar->isVisible() && changes->isVisible());

        // The compact window always shows the chat, without the switch.
        auto* compact =
            window.findChild<QAction*>(QStringLiteral("compactConversationWindowAction"));
        QVERIFY(compact);
        compact->trigger();
        QCOMPARE(view->conversationView(), QStringLiteral("chat"));
        QTRY_VERIFY(!bar->isVisible());
        QTRY_VERIFY(header->isVisible());
        QTRY_VERIFY(!viewSwitch->isVisible());
        compact->trigger();
        QCOMPARE(view->conversationView(), QStringLiteral("git"));
        QTRY_VERIFY(bar->isVisible());

        // Chat from the switch: the transcript back on the left, the documents beside it.
        QVERIFY(QMetaObject::invokeMethod(barSwitch, "select", Q_ARG(QVariant, 2)));
        QCOMPARE(view->conversationView(), QStringLiteral("chat"));
        QTRY_VERIFY(!bar->isVisible());
        QTRY_VERIFY(header->isVisible());
        QVERIFY(!changes->isVisible() && !explorer->isVisible());
        QTRY_VERIFY(pane->isVisible());
        QVERIFY(windowX(view) < windowX(pane));
        QCOMPARE(viewSwitch->property("currentIndex").toInt(), 2);

        // Git > Source Control comes to the Git view, not the Source Control screen.
        auto* sourceControl = actionNamed(window, QStringLiteral("Source Control"));
        QVERIFY(sourceControl);
        sourceControl->trigger();
        QCOMPARE(view->conversationView(), QStringLiteral("git"));
        QVERIFY(view->isVisible());
        QVERIFY(!sourceControl->isChecked());
        QTRY_VERIFY(changes->isVisible());
    }
};

QTEST_MAIN(ConversationViewsTest)
#include "ConversationViewsTest.moc"
