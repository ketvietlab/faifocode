// The FaifoCode (Lite) window against the Lite mock (mockups/qt, --edition=lite).
#include "FaifoCommandPalette.h"
#include "TestSymlink.h"
#include "app/Keymap.h"
#include "app/MainWindow.h"
#include "app/ReviewCapture.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
#include "git/GitChangesPanel.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "terminal/TerminalPanel.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal/notice/AttentionBadge.h"
#include "terminal/notice/DesktopNotifier.h"
#include "ui/Theme.h"
#include "workspace/ExplorerPanel.h"
#include "workspace/NavigationPanelWidth.h"
#include "workspace/SearchPanel.h"

#include "FaifoAppearance.h"
#include "FaifoChrome.h"
#include "FaifoEmptyState.h"
#include "FaifoFileRow.h"
#include "FaifoNavItem.h"
#include "FaifoTokens.h"
#include <ScintillaMessages.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QProcess>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeView>

namespace {

void write(const QString& path, const QByteArray& text) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text);
}

class FakeNotifier final : public faifocode::DesktopNotifier {
  public:
    void post(const QString& id, const faifocode::CommandNotice& notice) override {
        Q_UNUSED(notice)
        posted.append(id);
    }
    void withdraw(const QString& id) override { withdrawn.append(id); }

    QStringList posted;
    QStringList withdrawn;
};

QAction* menuAction(QMainWindow& window, const QString& menuName, const QString& label) {
    for (auto* menu : window.menuBar()->actions()) {
        if (menu->text().remove('&') != menuName || menu->menu() == nullptr)
            continue;
        for (auto* action : menu->menu()->actions()) {
            if (action->text().remove('&') == label)
                return action;
        }
    }
    return nullptr;
}

QAction* viewAction(QMainWindow& window, const QString& label) {
    return menuAction(window, QStringLiteral("View"), label);
}

QAbstractButton* activityButton(QMainWindow& window, const QString& name) {
    auto* rail = window.findChild<QWidget*>(QStringLiteral("liteActivityBar"));
    for (auto* button : rail->findChildren<QAbstractButton*>()) {
        if (button->accessibleName() == name)
            return button;
    }
    return nullptr;
}

// The 2 px accent rule at the left edge marks the panel on screen.
bool marked(QAbstractButton* button) {
    const auto accent = faifo::Tokens::color(u"accent", faifo::Appearance::instance().theme());
    return button->grab().toImage().pixelColor(0, button->height() / 2) == accent;
}

class PaintCounter final : public QObject {
  public:
    int paints = 0;

  protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint)
            ++paints;
        return false;
    }
};

} // namespace

class LiteWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        // Hot exit writes its backups under the application data folder.
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(workspace_.isValid());
        QVERIFY(QDir(workspace_.path()).mkpath(QStringLiteral("docs")));
        write(workspace_.filePath(QStringLiteral("docs/guide.md")), "# Guide\n");
        write(workspace_.filePath(QStringLiteral("main.cpp")), "int main() {}\n");
    }

    // Alt and a letter opens one menu: two menus with the same letter only take turns.
    // QKeySequence::mnemonic answers nothing on macOS, so the titles are read directly.
    void everyMenuBarMenuHasItsOwnAltKey() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        QSet<QChar> taken;
        QVERIFY(!window.menuBar()->actions().isEmpty());
        for (const auto* menu : window.menuBar()->actions()) {
            const QString title = menu->text();
            const int mark = title.indexOf(QLatin1Char('&'));
            QVERIFY2(mark >= 0 && mark + 1 < title.size(), qPrintable(title));
            const QChar key = title.at(mark + 1).toUpper();
            QVERIFY2(!taken.contains(key), qPrintable(title));
            taken.insert(key);
        }
    }

    void modifierClickResolvesDefinitionWithoutOpeningSearch_data() {
        QTest::addColumn<QString>("sourceName");
        QTest::addColumn<QByteArray>("sourceText");
        QTest::addColumn<QString>("targetName");
        QTest::addColumn<QByteArray>("targetText");
        QTest::addColumn<int>("targetLine");

        QTest::newRow("local-tsx")
            << QStringLiteral("pages.tsx")
            << QByteArray("export const homePage = () => <main />;\n"
                          "export const render = () => <main>{homePage()}</main>;\n")
            << QStringLiteral("pages.tsx") << QByteArray() << 1;
        QTest::newRow("workspace-tsx")
            << QStringLiteral("pages.tsx")
            << QByteArray("export const render = () => <main>{homePage()}</main>;\n")
            << QStringLiteral("home.tsx")
            << QByteArray("// Page component\nexport const homePage = () => <main />;\n") << 2;
        QTest::newRow("workspace-cpp")
            << QStringLiteral("main.cpp") << QByteArray("int main() {\n    return homePage();\n}\n")
            << QStringLiteral("home.cpp")
            << QByteArray("// Home screen\nint homePage() {\n    return 0;\n}\n") << 2;
        QTest::newRow("missing-tsx")
            << QStringLiteral("pages.tsx")
            << QByteArray("export const render = () => <main>{homePage()}</main>;\n") << QString()
            << QByteArray() << 1;
    }

    void clangdNavigatesToExactOverloadFromUnsavedText() {
        if (QStandardPaths::findExecutable(QStringLiteral("clangd")).isEmpty()) {
            QSKIP("clangd is not installed");
        }
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        const QString source = workspace.filePath(QStringLiteral("source.cpp"));
        const QString declarations = workspace.filePath(QStringLiteral("defs.h"));
        const QByteArray body =
            "namespace Alpha { inline int pick(int) { return 1; } }\n"
            "namespace Alpha { /* \xe2\x9c\x93 */ inline int pick(double) { return 2; } }\n"
            "namespace Beta { inline int pick(int) { return 3; } }\n";
        const QByteArray prefix =
            "#include \"defs.h\"\nint main() { /* \xf0\x9f\xa7\xaa */ return ";
        write(declarations, body);
        write(source, prefix + "Alpha::pick(0); }\n");
        const QJsonObject command{
            {QStringLiteral("directory"), workspace.path()},
            {QStringLiteral("file"), source},
            {QStringLiteral("arguments"),
             QJsonArray{QStringLiteral("clang++"), QStringLiteral("-std=c++17"),
                        QStringLiteral("-c"), source}}};
        write(workspace.filePath(QStringLiteral("compile_commands.json")),
              QJsonDocument(QJsonArray{command}).toJson());

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1000, 800);
        window.openFolder(workspace.path());
        window.openFile(source);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs);
        auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        QVERIFY(editor);
        const QByteArray firstEdit = prefix + "Alpha::pick(0.0); }\n";
        editor->setText(firstEdit);
        const auto word = firstEdit.indexOf("pick") + 2;
        const QPointF point(
            editor->send(static_cast<unsigned int>(Scintilla::Message::PointXFromPosition), 0,
                         word),
            editor->send(static_cast<unsigned int>(Scintilla::Message::PointYFromPosition), 0,
                         word) +
                2);
        QMouseEvent click(QEvent::MouseButtonPress, point, editor->viewport()->mapToGlobal(point),
                          Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(editor->viewport(), &click);
        // The first lookup also starts clangd: the editor allows 30 s for that and 8 s more.
        QTRY_VERIFY_WITH_TIMEOUT(tabs->currentWidget() != editor, 40000);
        auto* target = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        QVERIFY(target);
        QCOMPARE(QFileInfo(target->document().filePath()).canonicalFilePath(),
                 QFileInfo(declarations).canonicalFilePath());
        QCOMPARE(target->caretPosition(), body.indexOf("pick(double)"));

        window.openFile(source);
        QCOMPARE(tabs->currentWidget(), editor);
        const QByteArray secondEdit = prefix + "Beta::pick(0); }\n";
        editor->setText(secondEdit);
        editor->setCaretPosition(secondEdit.indexOf("pick") + 2);
        editor->setFocus();
        QTest::keyClick(editor, Qt::Key_F12);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->currentWidget(), target, 10000);
        QCOMPARE(target->caretPosition(), body.lastIndexOf("pick(int)"));
        QVERIFY(!window.findChild<faifocode::SearchPanel*>());
    }

    void modifierClickResolvesDefinitionWithoutOpeningSearch() {
        QFETCH(QString, sourceName);
        QFETCH(QByteArray, sourceText);
        QFETCH(QString, targetName);
        QFETCH(QByteArray, targetText);
        QFETCH(int, targetLine);
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        const QString source = workspace.filePath(sourceName);
        write(source, sourceText);
        if (!targetText.isEmpty()) {
            write(workspace.filePath(targetName), targetText);
        }

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1000, 800);
        window.openFolder(workspace.path());
        window.openFile(source);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs);
        const auto currentEditor = [tabs] {
            return qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        };
        auto* editor = currentEditor();
        QVERIFY(editor);
        editor->goToLine(targetName == sourceName ? 2 : 1);
        const auto word = editor->text().lastIndexOf("homePage");
        QVERIFY(word >= 0);
        const auto position = word + 2;
        const QPointF click(
            editor->send(static_cast<unsigned int>(Scintilla::Message::PointXFromPosition), 0,
                         position),
            editor->send(static_cast<unsigned int>(Scintilla::Message::PointYFromPosition), 0,
                         position) +
                2);
        QSignalSpy definition(editor, &faifocode::EditorWidget::definitionRequested);
        QSignalSpy status(window.statusBar(), &QStatusBar::messageChanged);
        QMouseEvent event(QEvent::MouseButtonPress, click, editor->viewport()->mapToGlobal(click),
                          Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(editor->viewport(), &event);
        QCOMPARE(definition.count(), 1);
        QCOMPARE(definition.first().first().toString(), QStringLiteral("homePage"));

        if (targetName.isEmpty()) {
            QTRY_VERIFY(status.contains(
                {QStringLiteral("No definition of homePage found in this folder")}));
            QCOMPARE(currentEditor(), editor);
        } else {
            const QString target = QFileInfo(workspace.filePath(targetName)).canonicalFilePath();
            QTRY_COMPARE(currentEditor()->document().filePath(), target);
        }
        QCOMPARE(currentEditor()->currentLine(), targetLine);
        QVERIFY(!window.findChild<faifocode::SearchPanel*>());
    }

    void colorSchemeCommandOpensKeyboardPicker() {
        QTemporaryDir selection;
        faifocode::ThemeManager theme(*qApp, nullptr, selection.path());
        faifocode::MainWindow window(theme);
        window.resize(1000, 800);
        window.show();
        auto* action = window.findChild<QAction*>(QStringLiteral("selectColorScheme"));
        QVERIFY(action && action->isEnabled());
        action->trigger();
        auto* picker =
            window.findChild<faifo::CommandPalette*>(QStringLiteral("schemeQuickPicker"));
        QVERIFY(picker && picker->isOpen());
        QTest::keyClick(picker->searchField(), Qt::Key_Escape);
        QTRY_VERIFY(!theme.hasSchemePreview());
    }

    void themeChangeKeepsAnActiveDiffTab() {
        QTemporaryDir selection;
        faifocode::ThemeManager theme(*qApp, nullptr, selection.path());
        theme.setMode(faifocode::ThemeManager::Mode::Light);
        faifocode::MainWindow window(theme);
        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs);
        auto* diff = new faifocode::GitDiffView(tabs);
        tabs->setCurrentIndex(tabs->addTab(diff, QStringLiteral("Diff")));
        theme.setMode(faifocode::ThemeManager::Mode::Dark);
        QCOMPARE(tabs->currentWidget(), diff);
        QVERIFY(theme.palette().dark);
    }

    // An image opens as a picture in its own tab, not as text, and opening it again focuses
    // that tab instead of adding a second one.
    void anImageOpensInAnImageTab() {
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("icon.png"));
        QImage image(12, 8, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
        QTemporaryDir selection;
        faifocode::ThemeManager theme(*qApp, nullptr, selection.path());
        faifocode::MainWindow window(theme);
        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs);
        window.openFile(path);
        auto* view = qobject_cast<faifocode::ImageView*>(tabs->currentWidget());
        QVERIFY(view);
        QCOMPARE(view->imageSize(), QSize(12, 8));
        QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("icon.png"));
        const int count = tabs->count();
        window.openFile(workspace_.filePath(QStringLiteral("main.cpp")));
        window.openFile(path);
        QCOMPARE(tabs->currentWidget(), view);
        QCOMPARE(tabs->count(), count + 1);
    }

    void openingAFolderDropsThePreviousSearch() {
        QTemporaryDir other;
        QVERIFY(other.isValid());
        write(other.filePath(QStringLiteral("notes.md")), "# Guide\n");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        viewAction(window, QStringLiteral("Search in Files"))->trigger();
        auto* search = window.findChild<faifocode::SearchPanel*>();
        QVERIFY(search != nullptr);
        faifocode::WorkspaceSearchOptions options;
        options.query = QStringLiteral("Guide");
        search->setOptions(options);
        emit search->searchRequested();
        QTRY_VERIFY(!search->isSearching());
        QVERIFY(!search->resultPaths().isEmpty());

        // Finished results: Search stays open, without the old folder's paths.
        window.openFolder(other.path());
        QVERIFY(search->isVisibleTo(&window));
        QVERIFY(search->resultPaths().isEmpty());

        // A search still running: nothing it finds arrives after the folder changed.
        emit search->searchRequested();
        window.openFolder(workspace_.path());
        QVERIFY(!search->isSearching());
        QTest::qWait(200);
        QVERIFY(search->resultPaths().isEmpty());
    }

    void sidePanelStartsClosedAndItsButtonTogglesIt() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* tree = window.findChild<QTreeView*>(QStringLiteral("explorerTree"));
        QVERIFY(!tree->isVisibleTo(&window));
        auto* explorer = activityButton(window, QStringLiteral("Explorer"));
        QVERIFY(!marked(explorer));
        explorer->click();
        QVERIFY(tree->isVisibleTo(&window));
        QVERIFY(marked(explorer));
        explorer->click();
        QVERIFY(!tree->isVisibleTo(&window));
        QVERIFY(!marked(explorer));
        // Opening another folder keeps an open Explorer open.
        explorer->click();
        window.openFolder(workspace_.filePath(QStringLiteral("docs")));
        QVERIFY(tree->isVisibleTo(&window));
    }

    void explorerShowsTheFolderAsItsRootRow() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        auto* root = window.findChild<faifo::FileRow*>(QStringLiteral("explorerRoot"));
        QVERIFY(root != nullptr);
        QCOMPARE(root->text(), QFileInfo(workspace_.path()).fileName());
        // Only the name: the chevron and folder icon would take the narrow pane's width.
        QVERIFY(!root->iconsVisible());
        QVERIFY(root->isChecked());
        auto* tree = window.findChild<QTreeView*>(QStringLiteral("explorerTree"));
        QVERIFY(tree->isVisibleTo(&window));
        root->click();
        QVERIFY(!tree->isVisibleTo(&window));
        root->click();
        QVERIFY(tree->isVisibleTo(&window));

        // The mock's header: EXPLORER with Refresh; the other actions are in the context menu.
        auto* header = root->parentWidget()->findChild<faifo::PaneHeader*>();
        QCOMPARE(header->title(), QStringLiteral("EXPLORER"));
        QStringList actions;
        for (auto* button : header->findChildren<QAbstractButton*>())
            actions.append(button->accessibleName());
        QCOMPARE(actions, QStringList{QStringLiteral("Refresh Explorer")});
    }

    void activityBarMarksThePanelOnScreen() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        auto* explorer = activityButton(window, QStringLiteral("Explorer"));
        auto* search = activityButton(window, QStringLiteral("Search in Files"));
        QVERIFY(explorer && search);
        QVERIFY(marked(explorer));
        QVERIFY(!marked(search));
        // The shared navigation width, at the interface zoom.
        QCOMPARE(window.findChild<QTreeView*>(QStringLiteral("explorerTree"))->window(), &window);
        QCOMPARE(window.findChild<faifo::FileRow*>(QStringLiteral("explorerRoot"))->width(),
                 qRound(faifo::Appearance::instance().scaled(
                     faifocode::NavigationPanelWidth::defaultWidth)));

        // Switching panels sets the actions under signal blockers; the buttons still repaint.
        PaintCounter counter;
        explorer->installEventFilter(&counter);
        viewAction(window, QStringLiteral("Search in Files"))->trigger();
        QTRY_VERIFY(counter.paints > 0);
        QVERIFY(!marked(explorer));
        QVERIFY(marked(search));
        // Assistive technology reads the panel on screen as the checked button.
        QVERIFY(search->isCheckable() && search->isChecked() && !explorer->isChecked());
        search->click();
        QVERIFY(!search->isChecked());
        QVERIFY(!viewAction(window, QStringLiteral("Search in Files"))->isChecked());
    }

    // The Explorer and Source Control columns open at one width, and the width the user drags
    // either to is the one both open at: switching between them never moves the editor.
    void explorerAndSourceControlOpenAtOneWidth() {
        QTemporaryDir repository;
        QVERIFY(repository.isValid());
        QProcess git;
        git.setWorkingDirectory(repository.path());
        git.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q")});
        QVERIFY(git.waitForFinished(10000) && git.exitCode() == 0);
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1280, 820);
        window.openFolder(repository.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const int standard = qRound(
            faifo::Appearance::instance().scaled(faifocode::NavigationPanelWidth::defaultWidth));
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        auto* explorer = window.findChild<faifocode::ExplorerPanel*>();
        faifocode::GitChangesPanel* changes = nullptr;
        QVERIFY(explorer != nullptr);
        QTRY_COMPARE(explorer->width(), standard);
        QTRY_VERIFY_WITH_TIMEOUT(viewAction(window, QStringLiteral("Source Control"))->isEnabled(),
                                 10000);
        viewAction(window, QStringLiteral("Source Control"))->trigger();
        changes = window.findChild<faifocode::GitChangesPanel*>();
        QVERIFY(changes != nullptr);
        QTRY_COMPARE(changes->width(), standard);

        auto* outdated = changes->findChild<QWidget*>(QStringLiteral("gitStatusOutdated"));
        auto* service = window.findChild<faifocode::GitService*>();
        QVERIFY(outdated != nullptr && service != nullptr);
        QVERIFY(!outdated->isVisible());
        emit service->statusOutdatedChanged(true);
        QVERIFY(outdated->isVisible());
        emit service->statusOutdatedChanged(false);
        QVERIFY(!outdated->isVisible());

        // Dragging Source Control's edge sets the width the Explorer opens at, too.
        auto* split = qobject_cast<QSplitter*>(changes->parentWidget());
        QVERIFY(split != nullptr);
        auto sizes = split->sizes();
        const int panel = split->indexOf(changes);
        const int editor =
            split->indexOf(window.findChild<QWidget*>(QStringLiteral("editorColumn")));
        const int dragged = standard + 60;
        sizes[editor] -= dragged - sizes[panel];
        sizes[panel] = dragged;
        split->setSizes(sizes);
        QMetaObject::invokeMethod(split, "splitterMoved", Q_ARG(int, dragged), Q_ARG(int, panel));
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        QTRY_COMPARE(explorer->width(), dragged);
        viewAction(window, QStringLiteral("Source Control"))->trigger();
        QTRY_COMPARE(changes->width(), dragged);
    }

    void sidePanelWidthFollowsTheZoom() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1280, 820);
        window.openFolder(workspace_.path());
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* explorer = window.findChild<faifocode::ExplorerPanel*>();
        // A width the user dragged scales with the zoom, too.
        auto* split = qobject_cast<QSplitter*>(explorer->parentWidget());
        QVERIFY(split != nullptr);
        auto sizes = split->sizes();
        const int panel = split->indexOf(explorer);
        const int editor =
            split->indexOf(window.findChild<QWidget*>(QStringLiteral("editorColumn")));
        sizes[editor] += sizes[panel] - 300;
        sizes[panel] = 300;
        split->setSizes(sizes);
        QCOMPARE(explorer->width(), 300);
        faifo::Appearance::instance().setZoom(1.25);
        QTRY_COMPARE(explorer->width(), 375);
        faifo::Appearance::instance().setZoom(1.0);
        QTRY_COMPARE(explorer->width(), 300);
    }

    void revealOpensACollapsedRoot() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        viewAction(window, QStringLiteral("Explorer"))->trigger();
        auto* root = window.findChild<faifo::FileRow*>(QStringLiteral("explorerRoot"));
        auto* tree = window.findChild<QTreeView*>(QStringLiteral("explorerTree"));
        root->click();
        QVERIFY(!tree->isVisibleTo(&window));
        auto* explorer = window.findChild<faifocode::ExplorerPanel*>();
        explorer->revealPath(explorer->rootPath() + QStringLiteral("/docs/guide.md"));
        QVERIFY(root->isChecked());
        QVERIFY(tree->isVisibleTo(&window));
    }

    // A computer without Git, as a Microsoft Store reviewer's may be: Source Control says so,
    // and editing, saving and the terminal go on working.
    void withoutGitSourceControlSaysSoAndTheRestWorks() {
        QTemporaryDir folder;
        QTemporaryDir nothing;
        QVERIFY(folder.isValid() && nothing.isValid());
        const QString notes = folder.filePath(QStringLiteral("notes.txt"));
        write(notes, "before\n");
        const QByteArray path = qgetenv("PATH");
        const bool hadShell = qEnvironmentVariableIsSet("SHELL");
        const QByteArray shell = qgetenv("SHELL");
        const auto restore = qScopeGuard([&path, hadShell, &shell] {
            qputenv("PATH", path);
            if (hadShell)
                qputenv("SHELL", shell);
            else
                qunsetenv("SHELL");
        });
#ifdef Q_OS_WIN
        // The shell still needs Windows itself.
        const QString system = qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32");
        qputenv("PATH", (system + QStringLiteral(";") + system +
                         QStringLiteral("\\WindowsPowerShell\\v1.0"))
                            .toLocal8Bit());
#else
        qputenv("PATH", nothing.path().toLocal8Bit());
        // Without SHELL the terminal looks for a shell on PATH, which is empty here.
        qputenv("SHELL", "/bin/sh");
#endif
        QVERIFY(QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty());

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1100, 700);
        window.openFolder(folder.path());
        window.show();
        auto* sourceControl = viewAction(window, QStringLiteral("Source Control"));
        QVERIFY(sourceControl->isEnabled());
        sourceControl->trigger();
        auto* changes = window.findChild<faifocode::GitChangesPanel*>();
        QVERIFY(changes != nullptr);
        auto* empty = changes->findChild<faifo::EmptyState*>(QStringLiteral("sourceControlEmpty"));
        QCOMPARE(empty->title(), QStringLiteral("Git not found"));

        window.openFile(notes);
        // The split view holds an editor of its own, so ask the tabs for the one on screen.
        auto* tabs = window.findChild<QTabWidget*>();
        auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        QVERIFY(editor != nullptr);
        QCOMPARE(QFileInfo(editor->document().filePath()).canonicalFilePath(),
                 QFileInfo(notes).canonicalFilePath());
        QTest::keyClicks(editor, QStringLiteral("after "));
        QVERIFY(editor->document().isModified());
        auto* save = menuAction(window, QStringLiteral("File"), QStringLiteral("Save"));
        QVERIFY(save != nullptr);
        save->trigger();
        QFile saved(notes);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll().trimmed(), QByteArray("after before"));

        viewAction(window, QStringLiteral("Terminal"))->trigger();
        auto* view = window.findChild<faifocode::TerminalView*>();
        QVERIFY(view != nullptr);
        // Typing before the shell has drawn its prompt may be lost.
        QTRY_VERIFY_WITH_TIMEOUT(!view->visibleText().trimmed().isEmpty(), 20000);
        QTest::keyClicks(view, QStringLiteral("echo ran > terminal-ran.txt"));
        QTest::keyClick(view, Qt::Key_Return);
        QFileInfo ran(folder.filePath(QStringLiteral("terminal-ran.txt")));
        const bool done = QTest::qWaitFor(
            [ran]() mutable {
                ran.refresh();
                return ran.size() > 0;
            },
            20000);
        QVERIFY2(done, qPrintable(view->visibleText()));
    }

    void terminalSitsBelowTheEditorOnly() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        viewAction(window, QStringLiteral("Terminal"))->trigger();
        auto* terminal = window.findChild<faifocode::TerminalPanel*>();
        QVERIFY(terminal != nullptr);
        auto* column = window.findChild<QWidget*>(QStringLiteral("editorColumn"));
        QVERIFY(column->isAncestorOf(terminal));
        QVERIFY(
            !column->isAncestorOf(window.findChild<QTreeView*>(QStringLiteral("explorerTree"))));
    }

    void aTerminalFileLinkOpensAtItsLine() {
        const QString path =
            QDir(workspace_.path()).canonicalPath() + QStringLiteral("/linked file.txt");
        write(path, "one\ntwo\nthree\nfour\n");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.openFile(workspace_.filePath(QStringLiteral("main.cpp")));
        // Taken first: the terminal has a tab widget of its own.
        auto* tabs = window.findChild<QTabWidget*>();
        viewAction(window, QStringLiteral("Terminal"))->trigger();
        auto* view = window.findChild<faifocode::TerminalView*>();
        QVERIFY(view != nullptr);
        const auto currentEditor = [tabs] {
            return qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        };

        emit view->fileLinkActivated(path, 3, 2);
        QVERIFY(currentEditor() != nullptr);
        QCOMPARE(currentEditor()->document().filePath(), path);
        QCOMPARE(currentEditor()->currentLine(), 3);
        const int count = tabs->count();

        // The same file again goes to the new line in its tab; a link without a line only shows it.
        emit view->fileLinkActivated(path, 2, 0);
        QCOMPARE(currentEditor()->currentLine(), 2);
        window.openFile(workspace_.filePath(QStringLiteral("main.cpp")));
        emit view->fileLinkActivated(path, 0, 0);
        QCOMPARE(currentEditor()->document().filePath(), path);
        QCOMPARE(currentEditor()->currentLine(), 2);
        QCOMPARE(tabs->count(), count);
    }

    // Only an application with a notifier has command notices: Lite on Linux.
    void commandNoticesNeedANotifier() {
        faifocode::TerminalCommand command;
        command.exitCode = 1;
        command.finishedAt = QDateTime::currentDateTimeUtc();
        command.finishedAtIsExact = true;
        command.startedAt = command.finishedAt.addSecs(-60);
        const auto badge = [](const QTabWidget* tabs, const int index) {
            return dynamic_cast<faifocode::AttentionBadge*>(
                tabs->tabBar()->tabButton(index, QTabBar::LeftSide));
        };
        faifocode::ThemeManager theme(*qApp);
        {
            faifocode::MainWindow window(theme);
            viewAction(window, QStringLiteral("Terminal"))->trigger();
            auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("terminalPanelTabs"));
            window.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"))->click();
            emit qobject_cast<faifocode::TerminalTab*>(tabs->widget(0))->commandFinished(command);
            QVERIFY(badge(tabs, 0) == nullptr);
            activityButton(window, QStringLiteral("Settings"))->click();
            QVERIFY(window.findChild<QWidget*>(QStringLiteral("commandNoticeMode")) == nullptr);
        }

        FakeNotifier notifier;
        faifocode::DesktopNotifier::setShared(&notifier);
        faifocode::MainWindow window(theme);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        viewAction(window, QStringLiteral("Terminal"))->trigger();
        auto* panel = window.findChild<faifocode::TerminalPanel*>();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("terminalPanelTabs"));
        window.findChild<QAbstractButton*>(QStringLiteral("newTerminalTab"))->click();
        QCOMPARE(tabs->currentIndex(), 1);
        auto* first = qobject_cast<faifocode::TerminalTab*>(tabs->widget(0));

        emit qobject_cast<faifocode::TerminalTab*>(tabs->widget(1))->commandFinished(command);
        QVERIFY(notifier.posted.isEmpty());
        emit first->commandFinished(command);
        QVERIFY(badge(tabs, 0) != nullptr);
        QCOMPARE(badge(tabs, 0)->attention(), faifocode::Attention::Failed);
        QCOMPARE(notifier.posted.size(), 1);

        // A click brings back the panel, with the tab in front.
        viewAction(window, QStringLiteral("Terminal"))->trigger();
        QVERIFY(!panel->isVisible());
        activityButton(window, QStringLiteral("Settings"))->click();
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("commandNoticeMode")) != nullptr);
        emit notifier.activated(notifier.posted.constFirst());
        QVERIFY(panel->isVisible());
        QCOMPARE(tabs->currentIndex(), 0);
        QVERIFY(badge(tabs, 0) == nullptr);
        QCOMPARE(notifier.withdrawn, notifier.posted);
    }

    void oneStatusBarAndTabIcons() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.openFile(workspace_.filePath(QStringLiteral("main.cpp")));
        window.openFile(workspace_.filePath(QStringLiteral("docs/guide.md")));

        // One status bar, as the Lite mock: nothing else in the editor column.
        QCOMPARE(window.findChild<QWidget*>(QStringLiteral("editorColumn"))
                     ->findChildren<faifo::StatusBar*>()
                     .size(),
                 0);
        auto* row = window.statusBar()->findChild<faifo::StatusBar*>();
        QVERIFY(row != nullptr);
        QStringList items;
        for (auto* item : row->findChildren<faifo::StatusItem*>())
            items.append(item->text());
        QVERIFY(items.contains(QStringLiteral("Ln 1, Col 1")));
        QVERIFY(!items.contains(QStringLiteral("FaifoCode")));
        QStringList buttons;
        for (auto* button : row->findChildren<QAbstractButton*>())
            if (button->isVisibleTo(row))
                buttons.append(button->accessibleName());
        QCOMPARE(buttons,
                 (QStringList{QStringLiteral("Indentation"), QStringLiteral("Language"),
                              QStringLiteral("File encoding"), QStringLiteral("Line endings")}));

        // Every item and menu button is centred in the bar, and the host is as tall as it.
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCOMPARE(window.statusBar()->height(), row->height());
        const int middle = (row->height() + 1) / 2; // below the 1 px top hairline
        for (auto* child : row->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
            if (!child->isVisibleTo(row))
                continue;
            QVERIFY2(qAbs(child->geometry().center().y() - middle) <= 1,
                     qPrintable(child->accessibleName()));
        }

        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs->count() >= 2);
        for (int index = 0; index < tabs->count(); ++index)
            QVERIFY2(!tabs->tabIcon(index).isNull(), qPrintable(tabs->tabText(index)));
        QVERIFY(tabs->cornerWidget(Qt::TopRightCorner) != nullptr);
    }

    void viewDiffFollowsTheFilesChanges() {
        QTemporaryDir repository;
        QVERIFY(repository.isValid());
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.setWorkingDirectory(repository.path());
            process.start(QStringLiteral("git"), arguments);
            return process.waitForFinished(10000) && process.exitCode() == 0;
        };
        write(repository.filePath(QStringLiteral("clean.txt")), "clean\n");
        write(repository.filePath(QStringLiteral("changed.txt")), "before\n");
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q")}));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral(".")}));
        QVERIFY(git({QStringLiteral("-c"), QStringLiteral("user.name=Test"), QStringLiteral("-c"),
                     QStringLiteral("user.email=test@example.com"), QStringLiteral("commit"),
                     QStringLiteral("-qm"), QStringLiteral("start")}));
        write(repository.filePath(QStringLiteral("changed.txt")), "after\n");

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository.path());
        window.openFile(repository.filePath(QStringLiteral("changed.txt")));
        auto* tabs = window.findChild<QTabWidget*>();
        auto* bar = window.statusBar();
        auto* viewDiff = bar->findChild<QWidget*>(QStringLiteral("viewDiffButton"));
        QVERIFY(viewDiff != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(viewDiff->isVisibleTo(bar), 10000);
        // The path sits in the status bar; the editor has no breadcrumb row above the text.
        auto* path = bar->findChild<faifo::StatusItem*>(QStringLiteral("statusFilePath"));
        QVERIFY(path != nullptr);
        QCOMPARE(path->text(), QStringLiteral("changed.txt"));
        QVERIFY(tabs->currentWidget()->findChild<faifo::Breadcrumb*>() == nullptr);
        window.openFile(repository.filePath(QStringLiteral("clean.txt")));
        QTRY_VERIFY(!viewDiff->isVisibleTo(bar));
        QCOMPARE(path->text(), QStringLiteral("clean.txt"));
        // Folders read as the breadcrumb did: "a / b › file".
        QVERIFY(QDir(repository.path()).mkpath(QStringLiteral("src/app")));
        write(repository.filePath(QStringLiteral("src/app/nested.txt")), "nested\n");
        window.openFile(repository.filePath(QStringLiteral("src/app/nested.txt")));
        QCOMPARE(path->text(), QStringLiteral("src / app \u203A nested.txt"));
    }

    void sourceControlKeepsSymlinkDiffTabsDistinct() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(QFileInfo(temp.path()).canonicalFilePath());
        QVERIFY(root.mkdir("checkout"));
        const QDir checkout(root.filePath("checkout"));
        const QString external = root.filePath("target.txt");
        write(external, "target outside the checkout\n");
        const QString first = checkout.filePath("link-one.txt");
        const QString second = checkout.filePath("link-two.txt");
        for (const auto& path : {first, second}) {
            const auto error = faifocode::test::createSymlink(external, path);
            QVERIFY2(error.isEmpty(), qPrintable(error));
        }

        for (const QStringList& command :
             {QStringList{"init", "-q"}, QStringList{"config", "core.symlinks", "true"}}) {
            QProcess git;
            git.setWorkingDirectory(checkout.path());
            git.start(QStringLiteral("git"), command);
            QVERIFY(git.waitForFinished(10000) && git.exitCode() == 0);
        }

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(checkout.path());
        auto* git = window.findChild<faifocode::GitService*>();
        QVERIFY(git);
        QTRY_COMPARE(git->snapshot().files.size(), 2);
        auto* sourceControl = viewAction(window, QStringLiteral("Source Control"));
        QVERIFY(sourceControl && sourceControl->isEnabled());
        sourceControl->trigger();
        auto* panel = window.findChild<faifocode::GitChangesPanel*>();
        QVERIFY(panel);
        auto* tabs = window.findChild<QTabWidget*>();
        QVERIFY(tabs);
        for (const auto& path : {first, second}) {
            emit panel->diffRequested(path, faifocode::GitDiffMode::Unstaged);
            QTRY_VERIFY(qobject_cast<faifocode::GitDiffView*>(tabs->currentWidget()));
            QTRY_COMPARE(qobject_cast<faifocode::GitDiffView*>(tabs->currentWidget())->filePath(),
                         path);
        }
        QCOMPARE(tabs->findChildren<faifocode::GitDiffView*>().size(), 2);
        auto* diff = qobject_cast<faifocode::GitDiffView*>(tabs->currentWidget());
        emit diff->refreshRequested(diff->filePath(), diff->mode());
        QTRY_COMPARE(window.statusBar()->currentMessage(), QStringLiteral("Updated Git diff"));
    }

    void settingsIsAPageOfTheWindow() {
        // A repository, so Source Control is available too.
        QTemporaryDir repository;
        QVERIFY(repository.isValid());
        QProcess git;
        git.setWorkingDirectory(repository.path());
        git.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q")});
        QVERIFY(git.waitForFinished(10000) && git.exitCode() == 0);
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository.path());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* settings = activityButton(window, QStringLiteral("Settings"));
        QVERIFY(!marked(settings));
        settings->click();
        auto* pages = window.findChild<QStackedWidget*>(QStringLiteral("liteWorkspacePages"));
        auto* page = window.findChild<QWidget*>(QStringLiteral("settingsWorkspacePage"));
        QVERIFY(page != nullptr);
        QCOMPARE(pages->currentWidget(), page);
        QVERIFY(marked(settings));
        QVERIFY(settings->isChecked());
        QVERIFY(!window.statusBar()->isVisible());
        QVERIFY(page->findChild<faifo::Kbd*>(QStringLiteral("settingsWorkspaceShortcut")) !=
                nullptr);

        // Lite's sections, and Typography without Pro's Conversation width.
        QStringList sections;
        for (auto* item : page->findChildren<faifo::NavItem*>())
            if (item->isVisibleTo(page))
                sections.append(item->text());
        QCOMPARE(sections, (QStringList{QStringLiteral("Appearance"), QStringLiteral("Typography"),
                                        QStringLiteral("Terminal")}));
        QVERIFY(page->findChild<QWidget*>(QStringLiteral("agentConversationWidth")) == nullptr);
        QVERIFY(page->findChild<QWidget*>(QStringLiteral("interfaceZoom"))->isVisibleTo(page));

        // The Explorer's button returns to the editor.
        activityButton(window, QStringLiteral("Explorer"))->click();
        QCOMPARE(pages->currentWidget(),
                 window.findChild<QWidget*>(QStringLiteral("editorColumn"))->parentWidget());
        QVERIFY(!marked(settings));
        QVERIFY(window.statusBar()->isVisible());

        // A panel open behind Settings: its button or shortcut returns to the editor with
        // the panel still open, not closes it while Settings stays.
        for (const auto* name : {"Explorer", "Search in Files", "Source Control"}) {
            const QString label = QString::fromLatin1(name);
            for (const bool shortcut : {false, true}) {
                QAction* action = window.findChild<QAction*>();
                for (auto* candidate : window.findChildren<QAction*>())
                    if (candidate->text().remove('&') == label && candidate->isCheckable())
                        action = candidate;
                QTRY_VERIFY_WITH_TIMEOUT(action->isEnabled(), 10000);
                if (!action->isChecked())
                    action->trigger();
                QVERIFY2(action->isChecked(), name);
                settings->click();
                QCOMPARE(pages->currentWidget(), page);
                if (shortcut)
                    action->trigger();
                else
                    activityButton(window, label)->click();
                QVERIFY2(pages->currentWidget() != page, name);
                QVERIFY2(action->isChecked(), name);
                QVERIFY2(activityButton(window, label)->isChecked(), name);
            }
        }
    }

    void reviewCaptureRunsItsSteps() {
        QTemporaryDir out;
        QVERIFY(out.isValid());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace_.path());
        window.show();
        const auto saved = out.filePath(QStringLiteral("terminal.png"));
        qputenv("FAIFOCODE_CAPTURE_STEPS", "View/Terminal");
        faifocode::runReviewCapture(theme, window, saved);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(saved), 5000);
        QVERIFY(window.findChild<faifocode::TerminalPanel*>() != nullptr);

        // A step that finds nothing fails the capture instead of saving the wrong state.
        const auto missing = out.filePath(QStringLiteral("missing.png"));
        qputenv("FAIFOCODE_CAPTURE_STEPS", "View/No Such Panel");
        faifocode::runReviewCapture(theme, window, missing);
        QTest::qWait(2000);
        QVERIFY(!QFile::exists(missing));
        qunsetenv("FAIFOCODE_CAPTURE_STEPS");
    }

    // Closing the window remembers its folder and file tabs; the next window reopens them
    // with the active tab and each caret.
    void restoresTheLastSessionsTabs() {
        const QString source = workspace_.filePath(QStringLiteral("main.cpp"));
        const QString guide = workspace_.filePath(QStringLiteral("docs/guide.md"));
        {
            faifocode::ThemeManager theme(*qApp);
            faifocode::MainWindow window(theme);
            window.openFolder(workspace_.path());
            window.openFile(source);
            auto* tabs = window.findChild<QTabWidget*>();
            auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
            QVERIFY(editor != nullptr);
            editor->setCaretPosition(4);
            window.openFile(guide);
            QVERIFY(window.close());
        }

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        QVERIFY(window.restoreSession());
        auto* tabs = window.findChild<QTabWidget*>();
        QCOMPARE(tabs->count(), 2);
        auto* active = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        QVERIFY(active != nullptr);
        QCOMPARE(QFileInfo(active->document().filePath()), QFileInfo(guide));
        auto* first = qobject_cast<faifocode::EditorWidget*>(tabs->widget(0));
        QVERIFY(first != nullptr);
        QCOMPARE(QFileInfo(first->document().filePath()), QFileInfo(source));
        QCOMPARE(first->caretPosition(), sptr_t(4));
        QVERIFY(window.findChild<faifocode::ExplorerPanel*>() != nullptr);

        // A file removed since then is left out.
        QSettings().setValue(
            QStringLiteral("session/tabs"),
            QVariantList{QVariantMap{
                {QStringLiteral("path"), workspace_.filePath(QStringLiteral("gone.cpp"))}}});
        QSettings().setValue(QStringLiteral("session/workspace"), QString());
        faifocode::MainWindow empty(theme);
        QVERIFY(!empty.restoreSession());
    }

    // Edit > Keymap lays another editor's shortcuts over the menus: every name the presets use
    // is a menu command, no two commands share a key, and FaifoCode brings the menus' own back.
    void keymapPresetsSwitchShortcuts() {
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        faifocode::keymap::Keymap probe;
        probe.captureDefaults(window.menuBar());
        auto* keymapAction = menuAction(window, QStringLiteral("Edit"), QStringLiteral("Keymap"));
        QVERIFY(keymapAction != nullptr && keymapAction->menu() != nullptr);
        QMenu* keymapMenu = keymapAction->menu();

        const std::function<void(QMenu*, QList<QAction*>&)> collect =
            [&collect](QMenu* menu, QList<QAction*>& actions) {
                for (auto* action : menu->actions()) {
                    if (action->menu() != nullptr)
                        collect(action->menu(), actions);
                    // An action can sit in two menus, such as Source Control.
                    else if (!action->isSeparator() && !actions.contains(action))
                        actions.append(action);
                }
            };
        const auto shortcutOf = [&window](const QString& menu, const QString& submenu,
                                          const QString& label) {
            QAction* holder = menuAction(window, menu, submenu);
            if (holder == nullptr || holder->menu() == nullptr)
                return QKeySequence();
            for (auto* action : holder->menu()->actions()) {
                if (action->text().remove('&') == label)
                    return action->shortcut();
            }
            return QKeySequence();
        };

        for (auto* choice : keymapMenu->actions()) {
            const QString name = choice->text();
            const auto preset = faifocode::keymap::presetFromKey(choice->data().toString());
            QVERIFY(preset.has_value());
            QVERIFY2(probe.unknownPaths(*preset).isEmpty(),
                     qPrintable(probe.unknownPaths(*preset).join(", ")));
            choice->trigger();
            QVERIFY(choice->isChecked());
            QList<QAction*> actions;
            for (auto* top : window.menuBar()->actions()) {
                if (top->menu() != nullptr)
                    collect(top->menu(), actions);
            }
            QHash<QKeySequence, QString> owners;
            for (auto* action : actions) {
                for (const auto& key : action->shortcuts()) {
                    QVERIFY2(!owners.contains(key),
                             qPrintable(QStringLiteral("%1: %2 is on %3 and %4")
                                            .arg(name, key.toString(), owners.value(key),
                                                 action->text())));
                    owners.insert(key, action->text());
                }
            }
        }

        const QKeySequence addNext(QStringLiteral("Ctrl+D"));
        for (auto* choice : keymapMenu->actions()) {
            if (choice->text() == QStringLiteral("JetBrains"))
                choice->trigger();
        }
        QCOMPARE(shortcutOf(QStringLiteral("Edit"), QStringLiteral("Line"),
                            QStringLiteral("Duplicate Line")),
                 addNext);
        QVERIFY(shortcutOf(QStringLiteral("Edit"), QStringLiteral("Selection"),
                           QStringLiteral("Add Next Occurrence")) != addNext);
        QCOMPARE(faifocode::keymap::loadPreset(), faifocode::keymap::Preset::JetBrains);

        keymapMenu->actions().first()->trigger();
        QCOMPARE(shortcutOf(QStringLiteral("Edit"), QStringLiteral("Selection"),
                            QStringLiteral("Add Next Occurrence")),
                 addNext);
        QCOMPARE(faifocode::keymap::loadPreset(), faifocode::keymap::Preset::FaifoCode);
    }

    // A file previewed from the Explorer replaces the last preview until it is edited, its
    // tab double-clicked or the file opened for good.
    void previewTabsReplaceUntilKept() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QStringList paths;
        for (const char* name : {"a.txt", "b.txt", "c.txt", "d.txt", "e.txt"}) {
            paths.append(directory.filePath(QString::fromLatin1(name)));
            write(paths.last(), name);
        }
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        auto* tabs = window.findChild<QTabWidget*>();
        const auto currentPath = [tabs] {
            auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
            return editor != nullptr ? QFileInfo(editor->document().filePath()).fileName()
                                     : QString();
        };

        window.previewFile(paths.at(0));
        window.previewFile(paths.at(1));
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(currentPath(), QStringLiteral("b.txt"));

        emit tabs->tabBar()->tabBarDoubleClicked(0);
        window.previewFile(paths.at(2));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(currentPath(), QStringLiteral("c.txt"));

        auto* edited = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        edited->replaceAllText("changed");
        window.previewFile(paths.at(3));
        QCOMPARE(tabs->count(), 3);
        // Opening the preview's file for good keeps it.
        window.openFile(paths.at(3));
        window.previewFile(paths.at(0));
        QCOMPARE(tabs->count(), 4);
        QCOMPARE(currentPath(), QStringLiteral("a.txt"));

        // With preview tabs off, every file gets its own tab.
        auto* option = menuAction(window, QStringLiteral("View"), QStringLiteral("Preview Tabs"));
        QVERIFY(option != nullptr);
        option->setChecked(false);
        window.previewFile(paths.at(4));
        QCOMPARE(tabs->count(), 5);
        QCOMPARE(currentPath(), QStringLiteral("e.txt"));
        option->setChecked(true);
    }

    // Hot exit: quitting with unsaved changes asks nothing, and the next start brings the
    // changes back, in a file's tab and in an untitled one.
    void hotExitKeepsUnsavedChanges() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("draft.txt"));
        write(path, "on disk\n");
        {
            faifocode::ThemeManager theme(*qApp);
            faifocode::MainWindow window(theme);
            window.openFile(path);
            auto* tabs = window.findChild<QTabWidget*>();
            auto* file = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
            QVERIFY(file != nullptr);
            file->replaceAllText("edited\n");
            QVERIFY(file->document().isModified());
            auto* newTab = menuAction(window, QStringLiteral("File"), QStringLiteral("New Tab"));
            QVERIFY(newTab != nullptr);
            newTab->trigger();
            auto* untitled = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
            QVERIFY(untitled != nullptr && untitled != file);
            untitled->replaceAllText("scratch");
            // No dialog: a modal one would block here.
            QVERIFY(window.close());
        }
        QFile disk(path);
        QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(disk.readAll(), QByteArray("on disk\n"));

        {
            faifocode::ThemeManager theme(*qApp);
            faifocode::MainWindow window(theme);
            QVERIFY(window.restoreSession());
            auto* tabs = window.findChild<QTabWidget*>();
            QCOMPARE(tabs->count(), 2);
            auto* file = qobject_cast<faifocode::EditorWidget*>(tabs->widget(0));
            QVERIFY(file != nullptr);
            QCOMPARE(QFileInfo(file->document().filePath()), QFileInfo(path));
            QCOMPARE(file->text(), QByteArray("edited\n"));
            QVERIFY(file->document().isModified());
            auto* untitled = qobject_cast<faifocode::EditorWidget*>(tabs->widget(1));
            QVERIFY(untitled != nullptr && untitled->document().isUntitled());
            QCOMPARE(untitled->text(), QByteArray("scratch"));
            QCOMPARE(tabs->currentWidget(), untitled);

            // Quitting again replaces the backups it was restored from.
            QVERIFY(window.close());
            const QDir backups(
                QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                    .filePath(QStringLiteral("backups")));
            QCOMPARE(backups.entryList(QDir::Files).size(), 2);
        }
        QSettings().remove(QStringLiteral("session"));
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).removeRecursively();
    }

    // Auto Save writes a titled file a moment after the last edit, as typed: the save-time
    // trim applies only to a save the user asks for.
    void autoSaveWritesChangedFilesAfterAPause() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("notes.txt"));
        write(path, "first\n");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFile(path);
        auto* editor = qobject_cast<faifocode::EditorWidget*>(
            window.findChild<QTabWidget*>()->currentWidget());
        QVERIFY(editor != nullptr);
        auto* autoSave = menuAction(window, QStringLiteral("File"), QStringLiteral("Auto Save"));
        auto* trim = menuAction(window, QStringLiteral("File"),
                                QStringLiteral("Trim Trailing Whitespace on Save"));
        QVERIFY(autoSave != nullptr && trim != nullptr);
        trim->setChecked(true);
        autoSave->setChecked(true);

        editor->replaceAllText("second  \n");
        QVERIFY(editor->document().isModified());
        const auto read = [&path] {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QTRY_COMPARE_WITH_TIMEOUT(read(), QByteArray("second  \n"), 5000);
        QVERIFY(!editor->document().isModified());

        // Saved settings outlive the window; later tests start without them.
        autoSave->setChecked(false);
        trim->setChecked(false);
    }

  private:
    QTemporaryDir settings_;
    QTemporaryDir workspace_;
};

QTEST_MAIN(LiteWindowTest)
#include "LiteWindowTest.moc"
