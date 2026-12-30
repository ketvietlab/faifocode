#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoDialog.h"
#include "FaifoRecipes.h"
#include "FaifoSelect.h"
#include "FaifoToast.h"
#include "FaifoTokens.h"
#include "SidebarDestinations.h"
#include "ThisMachine.h"
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/ConversationChangesPane.h"
#include "agent/WorkReportPane.h"
#include "app/AgentWorktreeCreator.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MainWindow.h"
#include "app/PullRequestsPane.h"
#include "app/WindowFrame.h"
#include "daemon/FakeCodex.h"
#include "editor/EditorWidget.h"
#include "git/GitChangesPanel.h"
#include "git/GitService.h"
#include "git/GitTypes.h"
#include "ui/FindReplaceBar.h"
#include "ui/Theme.h"
#include "workspace/AtlasIndex.h"
#include "workspace/ExplorerPanel.h"

#include "FaifoSegmentedControl.h"
#include "app/SpotlightDialog.h"
#include "ui/TitleBand.h"
#include "workspace/ActivityBar.h"
#include "workspace/AttentionBell.h"
#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QQuickItem>
#include <QQuickView>
#include <QRadioButton>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QSplitter>
#include <QStatusBar>
#include <QStyleOptionButton>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtMath>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {

// The card open over `window`: a closed one lingers until the event loop deletes it.
faifo::Dialog* openCard(const QWidget& window, const QString& name) {
    for (auto* card : window.findChildren<faifo::Dialog*>(name))
        if (card->isOpen())
            return card;
    return nullptr;
}

QQuickItem* visualItemNamed(QQuickItem* item, const QString& name) {
    if (item->objectName() == name)
        return item;
    for (auto* child : item->childItems())
        if (auto* match = visualItemNamed(child, name))
            return match;
    return nullptr;
}

// FAIFOCODE_DIALOG_CAPTURE_DIR=<dir> saves `<name>-light.png` and `<name>-dark.png` of a dialog
// card over `target`, for the side by side with the mock (#422).
void captureDialog(QWidget& target, const QString& name, faifocode::ThemeManager* theme = nullptr) {
    const QString directory = qEnvironmentVariable("FAIFOCODE_DIALOG_CAPTURE_DIR");
    if (directory.isEmpty())
        return;
    for (const bool dark : {false, true}) {
        faifo::Appearance::instance().setMode(dark ? faifo::Appearance::Mode::Dark
                                                   : faifo::Appearance::Mode::Light);
        if (theme != nullptr) {
            theme->previewMode(dark ? faifocode::ThemeManager::Mode::Dark
                                    : faifocode::ThemeManager::Mode::Light);
        } else {
            // A bare host has no app palette: give it the window's colours, as MainWindow does.
            const auto tone = faifo::Appearance::instance().theme();
            QPalette palette = target.palette();
            palette.setColor(QPalette::Window, faifo::Tokens::color(u"page-bg", tone));
            palette.setColor(QPalette::WindowText, faifo::Tokens::color(u"text-main", tone));
            target.setPalette(palette);
            target.setAutoFillBackground(true);
        }
        QTest::qWait(50);
        target.grab().save(QDir(directory).filePath(
            QStringLiteral("%1-%2.png")
                .arg(name, dark ? QStringLiteral("dark") : QStringLiteral("light"))));
    }
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    if (theme != nullptr)
        theme->previewMode(faifocode::ThemeManager::Mode::Light);
}

} // namespace

class AgentWorkspaceShellTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir conversationWorktrees_;

  private slots:
    void initTestCase() {
        QVERIFY(conversationWorktrees_.isValid());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                QDir(conversationWorktrees_.path())
                    .filePath(QStringLiteral("conversation-worktrees.sqlite"))
                    .toUtf8());
    }
    void windowToastsStayAboveTheRealComposer_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    void windowToastsStayAboveTheRealComposer() {
        QFETCH(bool, dark);
        QTemporaryDir settings;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QVERIFY(
            QFileInfo(QSettings().fileName()).absoluteFilePath().startsWith(settings.path() + "/"));
        faifocode::ThemeManager theme(*qApp);
        const auto restoreTheme =
            qScopeGuard([&] { theme.setMode(faifocode::ThemeManager::Mode::Light); });
        theme.setMode(dark ? faifocode::ThemeManager::Mode::Dark
                           : faifocode::ThemeManager::Mode::Light);
        QVERIFY(!QSettings().contains(QStringLiteral("workspace/lastRoot")));
        QWidget window;
        window.resize(1000, 760);
        auto* layout = new QVBoxLayout(&window);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* workspace = new faifocode::AgentWorkspaceView(&window);
        layout->addWidget(workspace);
        window.show();
        auto* composer = workspace->quickView()->rootObject()->findChild<QQuickItem*>(
            QStringLiteral("agentBottomComposer"));
        QVERIFY(composer);
        faifo::Toast toast(QStringLiteral("Files and Source Control"), &window,
                           faifo::ToastTone::Neutral);
        toast.popup(0);
        const auto composerTop = [&] {
            return workspace->mapTo(&window, QPoint()).y() +
                   qFloor(composer->mapToScene(QPointF()).y());
        };
        const int gap = qRound(faifo::Appearance::instance().scaled(toast.recipe().bottomOffset));
        // The native scene receives its viewport asynchronously. Do not use its
        // pre-layout top (zero) as the baseline for the growth regression.
        QTRY_VERIFY(composerTop() > window.height() / 2);
        QTRY_VERIFY(composer->height() > 0);
        QTRY_COMPARE(toast.y(), composerTop() - gap - toast.height());
        const qreal initialHeight = composer->height();
        const int initialToastY = toast.y();
        auto* prompt =
            workspace->quickView()->rootObject()->property("prompt").value<QQuickItem*>();
        QVERIFY(prompt);
        prompt->setProperty("text", QStringLiteral("One\nTwo\nThree\nFour\nFive"));
        const QString attachment = QDir(settings.path()).filePath(QStringLiteral("fixture.txt"));
        QFile file(attachment);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("synthetic attachment");
        file.close();
        workspace->addAttachments({attachment});
        QTRY_VERIFY(composer->height() > initialHeight);
        QTRY_VERIFY(toast.y() < initialToastY);
        QTRY_VERIFY(toast.geometry().bottom() < composerTop() - gap);
        const auto capture = [&](const QString& state) {
            const QString directory = qEnvironmentVariable("FAIFOCODE_TOAST_CAPTURES");
            if (!directory.isEmpty()) {
                QVERIFY(QDir().mkpath(directory));
                // QWidget::grab excludes embedded native QQuickView pixels. Compose
                // the two actual rendered surfaces and the real toast at window coordinates.
                const QImage scene = workspace->quickView()->grabWindow();
                QVERIFY(!scene.isNull());
                QPixmap frame = window.grab();
                QPainter painter(&frame);
                painter.drawImage(workspace->mapTo(&window, QPoint()), scene);
                painter.drawPixmap(toast.pos(), toast.grab());
                painter.end();
                const QString name =
                    QStringLiteral("composer-%1-%2").arg(dark ? "dark" : "light", state);
                QVERIFY(frame.save(QDir(directory).filePath(name + ".png")));
                QVERIFY(scene.save(QDir(directory).filePath(
                    QStringLiteral("composer-%1-native-scene.png").arg(dark ? "dark" : "light"))));
            }
        };
        const int reserved = window.height() - composerTop();
        faifo::Toast::setBottomAvoidance(&window, 0);
        const int defaultYFromBottom = window.height() - toast.y();
        capture(QStringLiteral("before"));
        faifo::Toast::setBottomAvoidance(&window, reserved);
        QTRY_VERIFY(toast.geometry().bottom() < composerTop() - gap);
        capture(QStringLiteral("after"));
        window.resize(1100, 860);
        QTRY_VERIFY(toast.geometry().bottom() < composerTop() - gap);
        auto* inset = new QWidget(&window);
        inset->setGeometry(0, 40, window.width(), window.height() - 80);
        workspace->setParent(inset);
        workspace->setGeometry(inset->rect());
        inset->show();
        workspace->show();
        QTRY_COMPARE(toast.y(), composerTop() - gap - toast.height());
        inset->move(0, 60);
        QTRY_COMPARE(toast.y(), composerTop() - gap - toast.height());
        layout->addWidget(workspace);
        workspace->show();
        delete inset;
        QTRY_COMPARE(toast.y(), composerTop() - gap - toast.height());
        workspace->setTranscriptOnly(QStringLiteral("Synthetic remote transcript"));
        QTRY_VERIFY(!composer->isVisible());
        QTRY_COMPARE(toast.y(), window.height() - defaultYFromBottom);
        workspace->setTranscriptOnly(QString());
        QTRY_VERIFY(composer->isVisible());
        QTRY_COMPARE(toast.y(), composerTop() - gap - toast.height());
        workspace->hide();
        QTRY_COMPARE(toast.y(), window.height() - defaultYFromBottom);
        faifo::Toast baseline(QStringLiteral("Files and Source Control"), &window,
                              faifo::ToastTone::Neutral);
        baseline.popup(0);
        QTRY_COMPARE(toast.geometry(), baseline.geometry());
    }

    void compactConversationWindowPreservesSessionAndDraft() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1100, 760);
        window.show();
        for (auto* action : window.findChildren<QAction*>())
            if (action->text() == QStringLiteral("Agent Workspace"))
                action->setChecked(true);
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* action = window.findChild<QAction*>("compactConversationWindowAction");
        auto* sidebar = window.findChild<faifocode::ActivityBar*>();
        QVERIFY(view && action && sidebar);
        auto* prompt = view->quickView()->rootObject()->findChild<QQuickItem*>("agentPrompt");
        QVERIFY(prompt);
        prompt->setProperty("text", QStringLiteral("Keep this unfinished draft"));
        const auto path = view->activePath();
        const auto normalSize = window.size();
        const auto normalMinimum = window.minimumSize();
        QSignalSpy pathChanged(view, &faifocode::AgentWorkspaceView::activePathChanged);
        action->trigger();
        QTRY_VERIFY(view->compactWindow());
        QVERIFY(!view->compactMode()); // Atlas restrictions and token compaction are independent.
        QVERIFY(!sidebar->isVisible());
        QTRY_VERIFY(window.width() <= 520);
        QCOMPARE(view->activePath(), path);
        QCOMPARE(prompt->property("text").toString(), QStringLiteral("Keep this unfinished draft"));
        QVERIFY(view->isVisible());
        QVERIFY(view->width() > 300 && view->width() <= window.width());
        auto* scope = view->quickView()->rootObject()->findChild<QQuickItem*>("composerBranch");
        auto* expand =
            view->quickView()->rootObject()->findChild<QQuickItem*>("headerCompactWindowButton");
        QVERIFY(scope && expand);
        QTRY_VERIFY(scope->isVisible());
        QVERIFY(expand->isVisible());
        QVERIFY(expand->mapToScene(QPointF(expand->width(), 0)).x() <= view->width());
        const auto capture = qEnvironmentVariable("FAIFOCODE_COMPACT_UI_CAPTURE");
        if (!capture.isEmpty()) {
            QTest::qWait(60);
            QVERIFY(view->quickView()->grabWindow().save(capture));
        }
        view->requestCompactWindow();
        QTRY_VERIFY(!view->compactWindow());
        QVERIFY(!action->isChecked());
        QTRY_VERIFY(sidebar->isVisible());
        QCOMPARE(window.minimumSize(), normalMinimum);
        QCOMPARE(window.size(), normalSize);
        QCOMPARE(prompt->property("text").toString(), QStringLiteral("Keep this unfinished draft"));
        QCOMPARE(pathChanged.count(), 0);
    }

    void transcriptFileReopenReadsExternalChangesAndKeepsDirtyEdits() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        const auto path = workspace.filePath("refresh.txt");
        const auto write = [&](const QByteArray& text) {
            QSaveFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(text), text.size());
            QVERIFY(file.commit());
        };
        write("VERSION 1\n");
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);
        const auto link = QUrl::fromLocalFile(path).toString();
        emit agent->fileOpenRequested(link);
        auto* tabs = window.findChild<QTabWidget*>("agentDetailTabs");
        QVERIFY(tabs);
        auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
        QVERIFY(editor);
        QCOMPARE(editor->text(), QByteArray("VERSION 1\n"));
        const auto count = tabs->count();
        write("VERSION 2\n");
        emit agent->fileOpenRequested(link);
        QCOMPARE(tabs->count(), count);
        QCOMPARE(tabs->currentWidget(), editor);
        QCOMPARE(editor->text(), QByteArray("VERSION 2\n"));
        editor->replaceAllText("MY UNSAVED EDITS\n");
        QVERIFY(editor->document().isModified());
        write("VERSION 3\n");
        emit agent->fileOpenRequested(link);
        QCOMPARE(editor->text(), QByteArray("MY UNSAVED EDITS\n"));
        QVERIFY(editor->document().isModified());
        QFile disk(path);
        QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(disk.readAll(), QByteArray("VERSION 3\n"));
        editor->undoEdit();
    }
    // The content pane opens at 45% of the workspace and keeps any width it is dragged to.
    void detailPaneOpensAtFortyFivePercentAndResizesFreely() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);
        const auto open = [&](const QString& name) {
            QFile file(workspace.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("text\n");
            file.close();
            emit agent->fileOpenRequested(QUrl::fromLocalFile(file.fileName()).toString());
        };
        open("one.txt");
        auto* pane = window.findChild<QWidget*>("agentDetailPane");
        QVERIFY(pane);
        auto* split = qobject_cast<QSplitter*>(pane->parentWidget());
        QVERIFY(split);
        QTRY_VERIFY(pane->isVisible());
        const auto share = [&] { return double(pane->width()) / (pane->width() + agent->width()); };
        QTRY_VERIFY(qAbs(share() - 0.45) < 0.02);

        // Drag the handle until the pane is about a quarter of the workspace.
        struct Handle : QSplitter {
            using QSplitter::moveSplitter;
        };
        const int total = pane->width() + agent->width() + split->handleWidth();
        static_cast<Handle*>(split)->moveSplitter(total - total / 4, split->indexOf(pane));
        QTRY_VERIFY(share() < 0.3);
        const int dragged = pane->width();

        // Opening another file switches tabs without resetting the width.
        open("two.txt");
        QCOMPARE(window.findChild<QTabWidget*>("agentDetailTabs")->count(), 2);
        QCOMPARE(pane->width(), dragged);
    }

    void overflowingDetailTabsShowBothScrollArrowsAcrossThemesAndZoom() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(settings.isValid() && workspace.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        const auto appearance = qScopeGuard([&] {
            theme.setInterfaceScale(14, 100);
            theme.cancelPreview();
        });
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1200, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);

        for (int i = 0; i < 20; ++i) {
            QFile file(workspace.filePath(QStringLiteral("Long document name %1.txt").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
            emit agent->fileOpenRequested(QUrl::fromLocalFile(file.fileName()).toString());
        }
        auto* tabs = window.findChild<QTabWidget*>("agentDetailTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 20);
        auto* bar = tabs->tabBar();
        auto* earlier =
            bar->findChild<QToolButton*>("ScrollLeftButton", Qt::FindDirectChildrenOnly);
        auto* later = bar->findChild<QToolButton*>("ScrollRightButton", Qt::FindDirectChildrenOnly);
        QVERIFY(earlier && later);
        auto* actions = tabs->cornerWidget(Qt::TopRightCorner);
        QVERIFY(actions);

        const auto hasPaintedArrow = [](QToolButton& button) {
            const QImage drawn = button.grab().toImage();
            const auto icon = button.icon();
            const auto arrow = button.arrowType();
            button.setIcon({});
            button.setArrowType(Qt::NoArrow);
            const QImage blank = button.grab().toImage();
            button.setArrowType(arrow);
            button.setIcon(icon);
            return drawn != blank;
        };

        for (const auto mode :
             {faifocode::ThemeManager::Mode::Light, faifocode::ThemeManager::Mode::Dark,
              faifocode::ThemeManager::Mode::System}) {
            theme.previewMode(mode);
            for (const int zoom : {90, 100, 110, 125}) {
                theme.setInterfaceScale(14, zoom);
                tabs->setCurrentIndex(tabs->count() - 1);
                tabs->setCurrentIndex(0);
                QTRY_VERIFY(earlier->isVisible() && later->isVisible() && later->isEnabled());
                const int start = bar->tabRect(0).left();
                later->click();
                QTRY_VERIFY(bar->tabRect(0).left() < start && earlier->isEnabled());
                QVERIFY2(hasPaintedArrow(*earlier), "The earlier-tabs arrow must be painted");
                QVERIFY2(hasPaintedArrow(*later), "The later-tabs arrow must be painted");
                QCOMPARE(earlier->toolTip(), QStringLiteral("Scroll to earlier tabs"));
                QCOMPARE(later->toolTip(), QStringLiteral("Scroll to later tabs"));
                QVERIFY(later->mapTo(tabs, later->rect().topRight()).x() < actions->x());
                earlier->click();
                QTRY_COMPARE(bar->tabRect(0).left(), start);
                QCOMPARE(tabs->currentIndex(), 0);
            }
        }
    }

    // ADR 0106: one Report tab, for the selected conversation only.
    void workReportOpensOneTabForTheActiveConversation() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(agent && manager);
        emit agent->workReportRequested();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(tabs);
        auto* pane = qobject_cast<faifocode::WorkReportPane*>(tabs->currentWidget());
        QVERIFY(pane);
        QTRY_VERIFY(pane->isVisible());
        QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Report"));
        QCOMPARE(pane->conversationId(), manager->activeConversationId(agent->activePath()));
        // A conversation that has not started reads as an empty report.
        QTRY_VERIFY(!pane->loading());
        QVERIFY(pane->report().isEmpty());
        emit agent->workReportRequested();
        int panes = 0;
        for (int index = 0; index < tabs->count(); ++index)
            panes += qobject_cast<faifocode::WorkReportPane*>(tabs->widget(index)) != nullptr;
        QCOMPARE(panes, 1);

        const QVariantMap report{{"version", 1}, {"turn", 1}, {"items", QVariantList{}}};
        emit manager->workReportChanged(agent->activePath(), "another-conversation",
                                        QVariantMap{{"version", 4}}, {});
        QVERIFY(pane->report().isEmpty());
        emit manager->workReportChanged(agent->activePath(), pane->conversationId(), report, {});
        QCOMPARE(pane->report().value("version").toInt(), 1);
    }
    // The mock's header Changes opens the details pane's Changes tab; while the pane is open,
    // its Open content menu replaces the header's openers, and Hide content pane keeps the tabs.
    void headerChangesOpensTheDetailsPaneChangesTab() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);
        QVERIFY(!agent->detailsOpen());
        QVERIFY(QMetaObject::invokeMethod(agent, "requestChanges"));
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(tabs);
        QVERIFY(qobject_cast<faifocode::ConversationChangesPane*>(tabs->currentWidget()));
        QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Changes"));
        QTRY_VERIFY(tabs->isVisible());
        QVERIFY(agent->detailsOpen());
        // Asked again, the same tab is selected.
        emit agent->workReportRequested();
        QVERIFY(QMetaObject::invokeMethod(agent, "requestChanges"));
        int panes = 0;
        for (int index = 0; index < tabs->count(); ++index)
            panes +=
                qobject_cast<faifocode::ConversationChangesPane*>(tabs->widget(index)) != nullptr;
        QCOMPARE(panes, 1);
        QVERIFY(qobject_cast<faifocode::ConversationChangesPane*>(tabs->currentWidget()));
        QVERIFY(window.findChild<QAbstractButton*>(QStringLiteral("agentDetailOpenContent")));
        QVERIFY(window.findChild<QAbstractButton*>(QStringLiteral("agentDetailOpenTabs")));
        auto* hide = window.findChild<QAbstractButton*>(QStringLiteral("agentDetailHidePane"));
        QVERIFY(hide);
        const int count = tabs->count();
        hide->click();
        QTRY_VERIFY(!tabs->isVisible());
        QVERIFY(!agent->detailsOpen());
        QCOMPARE(tabs->count(), count);
        QVERIFY(QMetaObject::invokeMethod(agent, "requestChanges"));
        QTRY_VERIFY(tabs->isVisible());
        QVERIFY(agent->detailsOpen());
    }
    void pullRequestsReusesTabAndFiltersTheCurrentScope() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);
        agent->requestPullRequests();
        auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(tabs);
        auto* pane = qobject_cast<faifocode::PullRequestsPane*>(tabs->currentWidget());
        QVERIFY(pane);
        agent->requestPullRequests();
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), pane);
        emit agent->workReportRequested();
        QVERIFY(qobject_cast<faifocode::WorkReportPane*>(tabs->currentWidget()));
        agent->requestPullRequests();
        QCOMPARE(tabs->currentWidget(), pane);

        // Use a standalone presenter for deterministic data. The window's pane follows its
        // authenticated Engine connection and may refresh while the event loop is running.
        faifocode::PullRequestsPane presenter;
        presenter.resize(420, 420);
        presenter.show();
        using Request = faifocode::WorkspacePullRequest;
        using Snapshot = faifocode::WorkspacePullRequests;
        const Request draft{.repository = "cinder-labs/cinder-trail",
                            .number = 418,
                            .title = "Show pending sync in settings",
                            .ci = Request::Ci::Running,
                            .draft = true};
        const Request merged{.repository = "cinder-labs/cinder-trail",
                             .number = 405,
                             .title = "Restore a saved note after restart",
                             .state = Request::State::Merged,
                             .ci = Request::Ci::Passed};
        const Snapshot conversation{.scope = "conversation:a",
                                    .label = "Conversation · Release handoff",
                                    .rows = {draft, draft, merged},
                                    .freshness = Snapshot::Freshness::Current};
        QVERIFY(conversation.hasOpen());
        presenter.setSnapshot(conversation);
        const auto visibleActions = [&presenter] {
            QList<QAbstractButton*> actions;
            for (auto* action :
                 presenter.findChildren<QAbstractButton*>(QStringLiteral("pullRequestGitHub")))
                if (action->isVisibleTo(&presenter))
                    actions.append(action);
            return actions;
        };
        QTRY_COMPARE(visibleActions().size(), 1);
        QCOMPARE(visibleActions().front()->accessibleName(),
                 QStringLiteral("Open on GitHub · #418"));
        auto* filter = presenter.findChild<QWidget*>(QStringLiteral("pullRequestsFilter"));
        QVERIFY(filter);
        filter->setFocus();
        QTest::keyClick(filter, Qt::Key_Right);
        QTRY_COMPARE(visibleActions().size(), 2);
        presenter.setSnapshot({.scope = "conversation:b",
                               .label = "Conversation · Previous release",
                               .rows = {merged},
                               .freshness = Snapshot::Freshness::Current});
        QTRY_COMPARE(visibleActions().size(), 0);

        // Asked for by name, a merged one is listed even so, and scrolled to.
        Snapshot release{.scope = "conversation:b", .label = "Conversation · Previous release"};
        release.freshness = Snapshot::Freshness::Current;
        for (int number = 1; number <= 30; ++number) {
            auto request = draft;
            request.number = number;
            release.rows.append(request);
        }
        release.rows.append(merged);
        presenter.setSnapshot(release);
        const QString repository = merged.repository.toUpper();
        QVERIFY(!presenter.reveal("conversation:a", repository, 405));
        QVERIFY(!presenter.reveal("conversation:b", repository, 418));
        QTRY_COMPARE(visibleActions().size(), 30);
        QVERIFY(presenter.reveal("conversation:b", repository, 405));
        QTRY_COMPARE(visibleActions().size(), 31);
        QTRY_VERIFY(!visibleActions().last()->visibleRegion().isEmpty());
        presenter.hide();
        QVERIFY(!presenter.reveal("conversation:b", repository, 405));
    }

    void pullRequestsReadTheEngineSessionOfTheSelectedConversation() {
#ifdef Q_OS_WIN
        QSKIP("The GitHub fixture is a POSIX shell script.");
#else
        QTemporaryDir fixture(QDir::tempPath() + QStringLiteral("/kp-pr-XXXXXX"));
        QVERIFY(fixture.isValid());
        const QString checkout = fixture.filePath("checkout");
        const QString other = fixture.filePath("other");
        QVERIFY(QDir().mkpath(checkout));
        const auto git = [&checkout](const QStringList& arguments) {
            return QProcess::execute("git", QStringList{"-C", checkout} + arguments);
        };
        QCOMPARE(git({"init", "-qb", "docs"}), 0);
        QCOMPARE(git({"-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit",
                      "-qm", "Initial", "--allow-empty"}),
                 0);
        QCOMPARE(git({"remote", "add", "origin", "https://github.com/octo/docs.git"}), 0);
        QCOMPARE(git({"worktree", "add", "-qb", "other", other}), 0);

        QFile gh(fixture.filePath("gh"));
        QVERIFY(gh.open(QIODevice::WriteOnly));
        const QByteArray script =
            "#!/bin/sh\n"
            "head=$(git rev-parse HEAD)\n"
            "case \"$1 $2 $6\" in\n"
            "  'pr list docs') printf '[{\"url\":\"https://github.com/octo/docs/pull/4\","
            "\"headRefName\":\"docs\",\"headRefOid\":\"%s\",\"baseRefName\":\"integration\","
            "\"isCrossRepository\":false}]\\n' \"$head\" ;;\n"
            "  'pr list other') printf '[]\\n' ;;\n"
            "  'pr view ') printf '{\"url\":\"https://github.com/octo/docs/pull/4\","
            "\"headRefName\":\"docs\",\"headRefOid\":\"%s\",\"baseRefName\":\"integration\","
            "\"state\":\"OPEN\",\"isDraft\":true,\"title\":\"Draft docs\"}\\n' \"$head\" ;;\n"
            "  *) printf '{\"workflow_runs\":[]}\\n' ;;\n"
            "esac\n";
        QCOMPARE(gh.write(script), script.size());
        gh.close();
        QVERIFY(gh.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));

        const QString socket = fixture.filePath("daemon.sock");
        const QString state = fixture.filePath("journal.sqlite3");
        const QString token = fixture.filePath("local.token");
        const QList<std::pair<const char*, QByteArray>> variables{
            {"PATH", fixture.path().toUtf8() + ':' + qgetenv("PATH")},
            {"FAIFOCODE_DAEMON_SOCKET", socket.toUtf8()},
            {"FAIFOCODE_DAEMON_STATE", state.toUtf8()},
            {"FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8()},
            {"FAIFOCODE_DAEMON_EXECUTABLE", QByteArray(FAIFOCODE_TEST_DAEMON)}};
        QList<std::pair<const char*, QByteArray>> previous;
        for (const auto& [name, value] : variables) {
            previous.append({name, qgetenv(name)});
            qputenv(name, value);
        }
        const auto restore = qScopeGuard([&] {
            for (const auto& [name, value] : previous) {
                if (value.isNull())
                    qunsetenv(name);
                else
                    qputenv(name, value);
            }
        });

        const QString path = QFileInfo(checkout).canonicalFilePath();
        const QString otherPath = QFileInfo(other).canonicalFilePath();
        const QString fakeProvider = fixture.filePath("fake-codex");
        QVERIFY(writeFakeCodex(fakeProvider, fixture.filePath("codex.log")));
        QProcess engine;
        engine.start(
            QStringLiteral(FAIFOCODE_TEST_DAEMON),
            {"--socket", socket, "--state", state, "--token-file", token, "--codex", fakeProvider});
        QVERIFY(engine.waitForStarted());
        const auto stop = qScopeGuard([&] {
            engine.terminate();
            if (!engine.waitForFinished(2000)) {
                engine.kill();
                engine.waitForFinished(2000);
            }
        });
        QTRY_VERIFY(QFileInfo::exists(token));
        QSet<QString> completed;
        faifocode::remote::DaemonClient client;
        QTRY_VERIFY(client.isReady());
        connect(&client, &faifocode::remote::DaemonClient::eventReceived, this,
                [&completed](const QJsonObject& envelope) {
                    if (envelope.value("payload").toObject().value("event_type") ==
                        "turn.completed")
                        completed.insert(envelope.value("session_id").toString());
                });
        const auto createSession = [&](const QString& id, const QString& worktree) {
            const auto reply = std::make_shared<QPair<bool, QString>>();
            client.call("session.start_turn", {{"prompt", "Fixture"}, {"worktree_path", worktree}},
                        id, 1, [reply](const QJsonObject& result, const QString& failure) {
                            *reply = {result.value("ok").toBool(), failure};
                        });
            QTRY_VERIFY(reply->first || !reply->second.isEmpty());
            QVERIFY2(reply->first, qPrintable(reply->second));
            QTRY_VERIFY(completed.contains(id));
        };
        createSession("engine-docs", path);
        if (QTest::currentTestFailed())
            return;
        createSession("engine-other", otherPath);
        if (QTest::currentTestFailed())
            return;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           fixture.filePath("settings"));
        const auto remember = [](const QString& worktree, const QString& local, const QString& id) {
            QSettings().setValue(
                faifocode::agent_message::persistedKey(worktree),
                QVariantMap{
                    {"path", worktree},
                    {"activeId", local},
                    {"conversations", QVariantList{QVariantMap{{"id", local}, {"threadId", id}}}}});
        };
        remember(path, "desktop-docs", "engine-docs");
        remember(otherPath, "desktop-other", "engine-other");

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(path);
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* sidebar = window.findChild<faifocode::ActivityBar*>("activityBar");
        QVERIFY(view && manager && sidebar);
        QCOMPARE(manager->activeConversationId(path), QStringLiteral("desktop-docs"));
        view->requestPullRequests();
        const auto pane = QPointer(window.findChild<faifocode::PullRequestsPane*>());
        QVERIFY(pane);
        QTRY_VERIFY_WITH_TIMEOUT(view->hasOpenPullRequests(), 12000);
        QTRY_VERIFY(pane->findChild<QAbstractButton*>("pullRequestGitHub"));

        emit sidebar->conversationRequested(otherPath, "desktop-other", "local");
        QCOMPARE(manager->activeConversationId(otherPath), QStringLiteral("desktop-other"));
        QTRY_VERIFY(!view->hasOpenPullRequests());
        const auto showsEmpty = [pane] {
            if (!pane)
                return false;
            for (const auto* label : pane->findChildren<QLabel*>())
                if (label->isVisibleTo(pane) && label->text() == "No open pull requests")
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(showsEmpty(), 12000);
        emit sidebar->conversationRequested(path, "desktop-docs", "local");
        QTRY_VERIFY(view->hasOpenPullRequests());
#endif
    }

    void agentDetailEditorHasFindAndGoToLine() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QFile file(QDir(workspace.path()).filePath(QStringLiteral("notes.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("first\nsecond needle\nthird\nfourth needle\n");
        file.close();
        window.openFile(file.fileName());
        auto* detailTabs = window.findChild<QTabWidget*>(QStringLiteral("agentDetailTabs"));
        QVERIFY(detailTabs);
        faifocode::EditorWidget* editor = nullptr;
        QTRY_VERIFY((editor = qobject_cast<faifocode::EditorWidget*>(
                         detailTabs->currentWidget())) != nullptr);
        QTRY_VERIFY(editor->isVisible());
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        editor->setFocus(Qt::OtherFocusReason);
        QTRY_VERIFY(editor->hasFocus() || editor->isAncestorOf(QApplication::focusWidget()));

        QAction* findAction = nullptr;
        QAction* goToLineAction = nullptr;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("&Find…"))
                findAction = action;
            if (action->text() == QStringLiteral("Go to &Line…"))
                goToLineAction = action;
        }
        QVERIFY(findAction && goToLineAction);

        // Find opens a bar beside the agent editor, not in the hidden main editor area.
        findAction->trigger();
        auto* findBar = window.findChild<faifocode::FindReplaceBar*>();
        QVERIFY(findBar);
        QTRY_VERIFY(findBar->isVisible());
        QVERIFY(detailTabs->parentWidget()->isAncestorOf(findBar));
        auto* query = findBar->findChild<QLineEdit*>();
        QVERIFY(query);
        query->setText(QStringLiteral("needle"));
        QTest::keyClick(query, Qt::Key_Return);
        QTRY_COMPARE(editor->currentLine(), 2);
        QTest::keyClick(query, Qt::Key_Return);
        QTRY_COMPARE(editor->currentLine(), 4);

        // Go to Line moves the agent editor's cursor.
        QTimer::singleShot(0, [] {
            QTRY_VERIFY(qobject_cast<QInputDialog*>(QApplication::activeModalWidget()));
            auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            dialog->setIntValue(3);
            dialog->accept();
        });
        goToLineAction->trigger();
        QCOMPARE(editor->currentLine(), 3);

        // The shortcuts reach the agent editor too.
        findBar->hide();
        const auto focusEditor = [&] {
            window.activateWindow();
            QVERIFY(QTest::qWaitForWindowActive(&window));
            editor->setFocus(Qt::OtherFocusReason);
            QTRY_VERIFY(QApplication::focusWidget() != nullptr &&
                        (QApplication::focusWidget() == editor ||
                         editor->isAncestorOf(QApplication::focusWidget())));
        };
        focusEditor();
        QTest::keySequence(QApplication::focusWidget(), QKeySequence::Find);
        QTRY_VERIFY(findBar->isVisible());
        focusEditor();
        bool dialogShown = false;
        QTimer::singleShot(0, [&dialogShown] {
            QTRY_VERIFY(qobject_cast<QInputDialog*>(QApplication::activeModalWidget()));
            dialogShown = true;
            auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            dialog->setIntValue(1);
            dialog->accept();
        });
        QTest::keySequence(QApplication::focusWidget(), QKeySequence(QStringLiteral("Ctrl+L")));
        QTRY_VERIFY(dialogShown);
        QCOMPARE(editor->currentLine(), 1);
    }
    void transcriptSelectionOwnsEditingShortcuts() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agentWorkspace = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agentWorkspace);
        const QString answer = QStringLiteral("Alpha beta gamma delta epsilon zeta eta theta");
        agentWorkspace->resetMessages(
            {QVariantMap{{"messageKey", "a"}, {"kind", "assistant"}, {"body", answer}}},
            "shortcuts");

        // An agent detail editor with its own selection stays the current editor.
        QFile file(QDir(workspace.path()).filePath(QStringLiteral("notes.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("EDITOR TEXT\n");
        file.close();
        window.openFile(file.fileName());
        faifocode::EditorWidget* editor = nullptr;
        QTRY_VERIFY((editor = window.findChild<faifocode::EditorWidget*>()) != nullptr);
        for (auto* candidate : window.findChildren<faifocode::EditorWidget*>())
            if (candidate->isVisible())
                editor = candidate;
        editor->selectAllText();
        QAction* copyAction = nullptr;
        QAction* undoAction = nullptr;
        QAction* redoAction = nullptr;
        QAction* cutAction = nullptr;
        QAction* pasteAction = nullptr;
        QAction* selectAllAction = nullptr;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->shortcut() == QKeySequence(QKeySequence::Copy))
                copyAction = action;
            if (action->shortcut() == QKeySequence(QKeySequence::Undo))
                undoAction = action;
            if (action->shortcut() == QKeySequence(QKeySequence::Redo))
                redoAction = action;
            if (action->shortcut() == QKeySequence(QKeySequence::Cut))
                cutAction = action;
            if (action->shortcut() == QKeySequence(QKeySequence::Paste))
                pasteAction = action;
            if (action->shortcut() == QKeySequence(QKeySequence::SelectAll))
                selectAllAction = action;
        }
        QVERIFY(copyAction && undoAction && redoAction && cutAction && pasteAction &&
                selectAllAction);
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        editor->setFocus(Qt::OtherFocusReason);
        QTRY_VERIFY(copyAction->isEnabled());
        QVERIFY(!undoAction->isEnabled());

        auto* quick = agentWorkspace->quickView();
        auto* transcript = quick->rootObject()->findChild<QQuickItem*>("agentTranscript");
        QVERIFY(transcript);
        QQuickItem* body = nullptr;
        QTRY_VERIFY((body = visualItemNamed(transcript, QStringLiteral("messageBody"))) &&
                    body->isVisible() && body->width() > 120);
        const QPointF from = body->mapToScene(QPointF(2, body->height() / 2));
        const QPointF to = body->mapToScene(QPointF(120, body->height() / 2));
        QTest::mousePress(quick, Qt::LeftButton, {}, from.toPoint());
        for (int step = 1; step <= 10; ++step)
            QTest::mouseMove(quick, (from + (to - from) * step / 10.0).toPoint(), 5);
        QTest::mouseRelease(quick, Qt::LeftButton, {}, to.toPoint(), 5);
        const QString selected = body->property("selectedText").toString();
        QVERIFY2(selected.size() > 3 && answer.startsWith(selected), qPrintable(selected));

        // Pressing into the transcript moves keyboard focus there. Copy stays enabled: macOS
        // swallows the shortcut of a disabled menu item. The selected text claims it first.
        QTRY_VERIFY(agentWorkspace->isAncestorOf(QApplication::focusWidget()));
        QVERIFY(copyAction->isEnabled() && undoAction->isEnabled());
        QKeyEvent shortcutOverride(QEvent::ShortcutOverride, Qt::Key_C, Qt::ControlModifier);
        shortcutOverride.ignore();
        QCoreApplication::sendEvent(QGuiApplication::focusObject(), &shortcutOverride);
        QVERIFY(shortcutOverride.isAccepted());
        QGuiApplication::clipboard()->setText(QStringLiteral("before"));
        QTest::keySequence(quick, QKeySequence::Copy);
        QCOMPARE(QGuiApplication::clipboard()->text(), selected);

        // Edit > Copy chosen from the menu copies the transcript selection, not the editor's.
        QGuiApplication::clipboard()->setText(QStringLiteral("before"));
        copyAction->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(), selected);
        QVERIFY(editor->hasSelection());

        // Edit menu commands must reach the Quick text item without reactivating
        // their QAction through the window shortcut map (which used to recurse).
        auto* prompt = quick->rootObject()->findChild<QQuickItem*>("agentPrompt");
        QVERIFY(prompt);
        prompt->forceActiveFocus(Qt::OtherFocusReason);
        QTRY_COMPARE(quick->activeFocusItem(), prompt);
        QTest::keyClick(quick, 'x');
        QTRY_COMPARE(prompt->property("text").toString(), QStringLiteral("x"));
        QSignalSpy undoTriggers(undoAction, &QAction::triggered);
        undoAction->trigger();
        QCOMPARE(undoTriggers.count(), 1);
        QTRY_COMPARE(prompt->property("text").toString(), QString());
        redoAction->trigger();
        QTRY_COMPARE(prompt->property("text").toString(), QStringLiteral("x"));
        selectAllAction->trigger();
        QCOMPARE(prompt->property("selectedText").toString(), QStringLiteral("x"));
        copyAction->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("x"));
        cutAction->trigger();
        QTRY_COMPARE(prompt->property("text").toString(), QString());
        pasteAction->trigger();
        QTRY_COMPARE(prompt->property("text").toString(), QStringLiteral("x"));
        QTest::keySequence(quick, QKeySequence::Undo);
        QTRY_COMPARE(prompt->property("text").toString(), QString());

        // Back in the editor, the commands follow its state again.
        editor->setFocus(Qt::OtherFocusReason);
        QTRY_VERIFY(!agentWorkspace->isAncestorOf(QApplication::focusWidget()));
        QVERIFY(copyAction->isEnabled());
        QVERIFY(!undoAction->isEnabled());
    }
    void deleteCardOffersArchiveInstead() {
        QWidget host;
        host.resize(900, 600);
        host.show();
        auto* form =
            new faifocode::AgentConversationDeleteDialog({}, QStringLiteral("@agent/4821"));
        QSignalSpy archived(form, &faifocode::AgentConversationDeleteDialog::archiveRequested);
        QPointer<faifo::Dialog> card = form->present(&host);
        QVERIFY(card);
        QSignalSpy accepted(card.data(), &faifo::Dialog::accepted);
        auto* message = form->findChild<QLabel*>(QStringLiteral("conversationDeleteMessage"));
        QVERIFY(message);
        QVERIFY(message->text().startsWith(QStringLiteral("@agent/4821 and its transcript")));
        // T-60: what the daemon deletes and what stays with the provider.
        auto* retained = form->findChild<QLabel*>(QStringLiteral("conversationDeleteRetained"));
        QVERIFY(retained);
        QVERIFY(retained->text().contains(QStringLiteral("Codex and Claude threads")));
        QVERIFY(
            retained->text().contains(QStringLiteral("such as Cursor, keep their own history")));
        QStringList actions;
        for (auto* button : card->card()->findChildren<QAbstractButton*>())
            if (!card->body()->isAncestorOf(button) && !button->text().isEmpty())
                actions.append(button->text());
        QCOMPARE(actions, (QStringList{QStringLiteral("Cancel"), QStringLiteral("Archive instead"),
                                       QStringLiteral("Delete")}));
        captureDialog(host, QStringLiteral("delete-card"));
        card->findChild<QAbstractButton*>(QStringLiteral("conversationDeleteArchive"))->click();
        QCOMPARE(archived.count(), 1);
        QCOMPARE(accepted.count(), 0); // archiving never deletes
        QTRY_VERIFY(card.isNull() || !card->isOpen());
    }

    void deleteConfirmationReportsFailureWithHiddenStatusBar() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(view && manager);
        window.statusBar()->hide();
        QSignalSpy result(manager, &faifocode::AgentSessionManager::conversationDeletionFinished);
        view->requestDeleteConversation(QStringLiteral("missing-conversation"));
        {
            auto* card = openCard(window, QStringLiteral("conversationDeleteDialogCard"));
            QVERIFY(card);
            auto* dialog = card->findChild<QWidget*>(QStringLiteral("conversationDeleteDialog"));
            auto* confirm =
                card->findChild<QAbstractButton*>(QStringLiteral("conversationDeleteConfirm"));
            QVERIFY(dialog && confirm);
            auto* linked =
                dialog->findChild<QCheckBox*>(QStringLiteral("deleteLinkedWorktreeCheck"));
            QVERIFY(linked && !linked->isEnabled());
            QVERIFY(!dialog->findChild<QCheckBox*>(QStringLiteral("forceDeleteWorktreeCheck")));
            // The mock's card: nothing to remove, so no worktree choices, and Archive instead.
            QCOMPARE(card->title(), QStringLiteral("Delete conversation?"));
            QVERIFY(linked->isHidden());
            auto* message = dialog->findChild<QLabel*>(QStringLiteral("conversationDeleteMessage"));
            QVERIFY(message);
            QVERIFY(message->text().contains(QStringLiteral("Its worktree and files stay.")));
            QVERIFY(card->findChild<QAbstractButton*>(QStringLiteral("conversationDeleteArchive")));
            captureDialog(window, QStringLiteral("delete-conversation"), &theme);
            confirm->click();
        }
        QCOMPARE(result.size(), 1);
        auto* error = window.findChild<QMessageBox*>(QStringLiteral("conversationDeletionError"));
        QVERIFY(error);
        QVERIFY(error->isVisible());
        QVERIFY(error->text().contains(QStringLiteral("could not be found")));
        error->accept();
    }

    void productSidebarMatchesDesignGeometryAndAvoidsAgentDuplication() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(settings.isValid());
        QVERIFY(workspace.isValid());
        // This geometry fixture needs a real repository heading, not a no-repository folder.
        QProcess git;
        git.setWorkingDirectory(workspace.path());
        git.start("git", {"init", "--quiet", "-b", "main"});
        QVERIFY(git.waitForFinished(15000));
        QCOMPARE(git.exitCode(), 0);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1440, 900);
        window.show();

        auto* sidebar = window.findChild<faifocode::ActivityBar*>(QStringLiteral("activityBar"));
        auto* search = window.findChild<QLineEdit*>(QStringLiteral("sidebarRepositoryFilter"));
        auto* addRepository =
            window.findChild<QAbstractButton*>(QStringLiteral("productMachineAddRepository"));
        auto* settingsAction = window.findChild<QAction*>(QStringLiteral("productSettingsAction"));
        auto* identity = window.findChild<QToolButton*>(QStringLiteral("productIdentityButton"));
        QVERIFY(sidebar && search && addRepository && settingsAction && identity);
        auto* productSurface = window.findChild<QWidget*>(QStringLiteral("productSurface"));
        auto* mainSplit = window.findChild<QSplitter*>(QStringLiteral("mainSplit"));
        QVERIFY(productSurface);
        QVERIFY(mainSplit);
        QVERIFY(productSurface->testAttribute(Qt::WA_StyledBackground));
        QCOMPARE(sidebar->grab().toImage().pixelColor(1, 1),
                 QColor(theme.palette().sidebarBackground));
        // A 1440 pt window is below the 1600 pt breakpoint: the default width less 15%.
        // Never narrower than the sidebar's own content: its top band, with the Attention bell,
        // and the rows under it.
        auto* bell = window.findChild<faifocode::AttentionBell*>();
        QVERIFY(bell);
        const qreal zoom = faifo::Appearance::instance().zoom();
        const int band =
            qRound(sidebar->titleBand()->toggleRight() + faifo::Appearance::scale(10, zoom)) +
            bell->widestWidth();
        const int narrowWidth = std::max({qRound(faifocode::ActivityBar::kWidth * 0.85), band,
                                          sidebar->layout()->minimumSize().width()});
        QCOMPARE(sidebar->width(), narrowWidth);
        QCOMPARE(sidebar->minimumWidth(), narrowWidth);
        QCOMPARE(sidebar->maximumWidth(), narrowWidth);
        // The sidebar filter is a real kit field, not a navigation row.
        QCOMPARE(search->height(), search->sizeHint().height());
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("productTopBar")) == nullptr);
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("productBranchButton")) == nullptr);
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("productTerminalButton")) == nullptr);
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("productThemeButton")) == nullptr);
        QCOMPARE(mainSplit->mapTo(productSurface, QPoint()).y(), 0);
        QTRY_VERIFY([&] {
            const auto groups = sidebar->findChildren<QAbstractButton*>(
                QStringLiteral("productRepositoryGroupButton"));
            return std::any_of(
                groups.cbegin(), groups.cend(), [&workspace](const QAbstractButton* group) {
                    return group->accessibleName() == QFileInfo(workspace.path()).fileName() &&
                           group->property("activeRepository").toBool();
                });
        }());
        QVERIFY(
            sidebar->findChildren<QToolButton*>(QStringLiteral("productWorktreeButton")).isEmpty());
        const auto repositoryHeadings = sidebar->findChildren<QLabel*>();
        QVERIFY(std::none_of(
            repositoryHeadings.cbegin(), repositoryHeadings.cend(), [](const QLabel* label) {
                return label->property("kvRole") == QStringLiteral("productSidebarSection") &&
                       label->text() == QStringLiteral("Repositories");
            }));
        QVERIFY(settingsAction->text().startsWith(QStringLiteral("Settings")));
        QVERIFY(window.findChild<QToolButton*>(QStringLiteral("productSettingsButton")) == nullptr);
        QVERIFY(identity->accessibleName().contains(QStringLiteral("Personal workspace")));
        QVERIFY(sidebar->isVisible());

        QTest::mouseClick(search, Qt::LeftButton);
        QTest::keyClicks(search, "no matching synthetic repository");
        QTest::keyClick(search, Qt::Key_Return);
        QVERIFY(window.findChild<faifocode::SpotlightDialog*>() == nullptr);
        QTest::keyClick(search, Qt::Key_Escape);
        QVERIFY(search->text().isEmpty());
        window.findChild<QAction*>(QStringLiteral("goToFileAction"))->trigger();
        QTRY_VERIFY(window.findChild<faifocode::SpotlightDialog*>() != nullptr);
        window.findChild<faifocode::SpotlightDialog*>()->close();

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(sidebar->isVisible());
        QCOMPARE(sidebar->mode(), faifocode::ActivityBar::Mode::AgentWorkspace);
        QTRY_VERIFY(!window.statusBar()->isVisible());

        auto* agentWorkspace = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agentWorkspace);
        QVERIFY(!agentWorkspace->productSidebarVisible());
        const auto capture = qEnvironmentVariable("FAIFOCODE_PRODUCT_CAPTURE");
        if (!capture.isEmpty()) {
            agentWorkspace->setSessionState("Transcript integration", "Ready", false);
            agentWorkspace->resetMessages(
                {QVariantMap{{"kind", "assistant"},
                             {"body", "The new transcript keeps the product sidebar and header. "
                                      "Command output stays hidden."}},
                 QVariantMap{{"kind", "tool"},
                             {"subtype", "command"},
                             {"title", "Ran: git status --short"},
                             {"command", "git status --short"},
                             {"status", "completed"}},
                 QVariantMap{{"kind", "user"}, {"body", "Continue"}}},
                "capture");
            window.raise();
            window.activateWindow();
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            QTest::qWait(400);
            QVERIFY(window.grab().save(capture));
            // Embedded QQuickView content is not included in QWidget::grab().
            QVERIFY(agentWorkspace->quickView()->grabWindow().save(capture + ".transcript.png"));
        }
        agentWorkspace->requestProductNavigation(QStringLiteral("explorer"));
        auto* explorer = window.findChild<faifocode::ExplorerPanel*>();
        QVERIFY(explorer);
        QVERIFY(explorer->testAttribute(Qt::WA_StyledBackground));
        QTRY_VERIFY(sidebar->isVisible());
        QTRY_COMPARE(explorer->width(), faifocode::NavigationPanelWidth().shown());
        QCOMPARE(sidebar->mode(), faifocode::ActivityBar::Mode::Explorer);
        QTRY_VERIFY(window.statusBar()->isVisible());
        QCOMPARE(window.statusBar()->contentsMargins().left(), narrowWidth);

        QAction* explorerAction = nullptr;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Explorer")) {
                explorerAction = action;
                break;
            }
        }
        QVERIFY(explorerAction);
        QVERIFY(explorerAction->isChecked());
    }

    void keepsRepositoryIdentityAndHidesPrunableWorktrees() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString repository = directory.filePath(QStringLiteral("sample-project"));
        const QString linked = directory.filePath(QStringLiteral("sample-project-feature"));
        const QString linkedTwo = directory.filePath(QStringLiteral("sample-project-feature-two"));
        const QString linkedThree =
            directory.filePath(QStringLiteral("sample-project-feature-three"));
        const QString promoted =
            directory.filePath(QStringLiteral("sample-project-feature-promoted"));
        const QString stale =
            directory.filePath(QStringLiteral("sample-project-hospitality-stale"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("sidebar-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Sidebar Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(readme.write("test\n") > 0);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"),
                     linked, QStringLiteral("HEAD")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"),
                     linkedTwo, QStringLiteral("HEAD")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"),
                     linkedThree, QStringLiteral("HEAD")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"),
                     promoted, QStringLiteral("HEAD")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"),
                     stale, QStringLiteral("HEAD")}));
        QVERIFY(QFile::remove(QDir(stale).filePath(QStringLiteral(".git"))));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        const auto activeRepositoryGroup = [&window] {
            for (auto* group : window.findChildren<QAbstractButton*>(
                     QStringLiteral("productRepositoryGroupButton"))) {
                if (group->property("activeRepository").toBool())
                    return group->accessibleName();
            }
            return QString();
        };

        // Worktrees are carried by conversations, not listed as a sidebar level.
        QTRY_COMPARE(activeRepositoryGroup(), QStringLiteral("sample-project"));
        QVERIFY(
            window.findChildren<QToolButton*>(QStringLiteral("productWorktreeButton")).isEmpty());

        window.switchToWorktree(linked);
        auto* agentView = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agentView);
        QTRY_COMPARE(agentView->activePath(), QFileInfo(linked).canonicalFilePath());
        QTest::qWait(300);
        // A linked worktree keeps the main repository identity.
        QCOMPARE(activeRepositoryGroup(), QStringLiteral("sample-project"));
        auto* sourceControl = window.findChild<QAction*>(QStringLiteral("sourceControlAction"));
        QVERIFY(sourceControl);
        QTRY_VERIFY(sourceControl->isEnabled());

        // There is no Worktrees screen to reach: a worktree opens from its conversation.
        QVERIFY(window.findChild<QAction*>(QStringLiteral("manageWorktreesAction")) == nullptr);
        auto* worktreeCreator = window.findChild<faifocode::AgentWorktreeCreator*>(
            QStringLiteral("agentWorktreeCreator"));
        QVERIFY(worktreeCreator);
        window.switchToWorktree(promoted);
        QTRY_COMPARE(agentView->activePath(), QFileInfo(promoted).canonicalFilePath());
        auto* editorSplit = window.findChild<QSplitter*>(QStringLiteral("editorSplit"));
        QVERIFY(editorSplit);
        QVERIFY(sidebar_destinations::openExplorer(window));
        QTRY_VERIFY(editorSplit->isVisible());
        QTRY_VERIFY(window.findChild<faifocode::ExplorerPanel*>() != nullptr &&
                    window.findChild<faifocode::ExplorerPanel*>()->isVisible());
        QTRY_VERIFY(sourceControl->isEnabled());
        sourceControl->trigger();
        QTRY_VERIFY(window.findChild<faifocode::GitChangesPanel*>() != nullptr &&
                    window.findChild<faifocode::GitChangesPanel*>()->isVisible());

        const QString title = window.windowTitle();
        window.switchToWorktree(stale);
        QCOMPARE(window.windowTitle(), title);
        QCOMPARE(activeRepositoryGroup(), QStringLiteral("sample-project"));

        QSignalSpy created(worktreeCreator, &faifocode::AgentWorktreeCreator::created);
        worktreeCreator->create(repository, repository, QStringLiteral("feature/created-active"),
                                QStringLiteral("main"));
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        const QString createdPath =
            QFileInfo(directory.filePath(QStringLiteral("sample-project-feature-created-active")))
                .canonicalFilePath();
        QVERIFY(!createdPath.isEmpty());
        QTRY_COMPARE(agentView->activePath(), createdPath);
        QTRY_VERIFY(([&window] {
            for (auto* process : window.findChildren<QProcess*>()) {
                if (process->state() != QProcess::NotRunning) {
                    return false;
                }
            }
            return true;
        })());
    }

    // Another repository's saved view (here Explorer) must not replace the conversation the
    // sidebar asked for.
    void sidebarConversationInAnotherRepositoryOpensAgentWorkspace() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto repository = [&directory](const QString& name) {
            const QString path = directory.filePath(name);
            QDir().mkpath(path);
            QProcess git;
            git.start(QStringLiteral("git"),
                      {QStringLiteral("-C"), path, QStringLiteral("init"), QStringLiteral("-q")});
            git.waitForFinished(5000);
            return QFileInfo(path).canonicalFilePath();
        };
        const QString first = repository(QStringLiteral("first"));
        const QString second = repository(QStringLiteral("second"));
        QVERIFY(!first.isEmpty() && !second.isEmpty());

        faifocode::ThemeManager theme(*qApp);
        {
            // Leave the second repository in Explorer; closing the window saves that view.
            faifocode::MainWindow window(theme);
            window.openFolder(second);
            window.resize(1200, 800);
            window.show();
            QVERIFY(sidebar_destinations::openExplorer(window));
            QVERIFY(window.close());
        }

        faifocode::MainWindow window(theme);
        window.openFolder(first);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* sidebar = window.findChild<faifocode::ActivityBar*>(QStringLiteral("activityBar"));
        QVERIFY(view && manager && sidebar);
        manager->activate(second);
        const QString conversationId = manager->activeConversationId(second);
        QVERIFY(!conversationId.isEmpty());

        emit sidebar->conversationRequested(second, conversationId, "local");
        QTRY_COMPARE(view->activePath(), second);
        QTest::qWait(200);
        QVERIFY(view->isVisible());
        auto* explorer = window.findChild<faifocode::ExplorerPanel*>();
        QVERIFY(explorer == nullptr || !explorer->isVisible());
        QCOMPARE(manager->activeConversationId(second), conversationId);
    }

    void sidebarSelectionDoesNotReactivateThePreviousConversation() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* sidebar = window.findChild<faifocode::ActivityBar*>("activityBar");
        QVERIFY(view && manager && sidebar);
        const QString path = view->activePath();
        const QString first = manager->activeConversationId(path);
        view->requestNewSession();
        QTRY_VERIFY(manager->activeConversationId(path) != first);
        QSignalSpy resets(manager, &faifocode::AgentSessionManager::messagesReset);
        emit sidebar->conversationRequested(path, first, "local");
        QCOMPARE(manager->activeConversationId(path), first);
        QCOMPARE(resets.size(), 1);
        resets.clear();
        emit sidebar->conversationRequested(path, first, "local");
        QCOMPARE(resets.size(), 0);
    }

    void sidebarConversationInAnotherWorktreeResetsTranscriptOnce() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString repository = directory.filePath(QStringLiteral("sample-project"));
        const QString linked = directory.filePath(QStringLiteral("sample-project-feature"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("single-reset-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Single Reset Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(readme.write("test\n") > 0);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-qb"),
                     QStringLiteral("feature/single-reset"), linked, QStringLiteral("HEAD")}));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* sidebar = window.findChild<faifocode::ActivityBar*>(QStringLiteral("activityBar"));
        QVERIFY(view && manager && sidebar);
        const QString repositoryPath = QFileInfo(repository).canonicalFilePath();
        const QString linkedPath = QFileInfo(linked).canonicalFilePath();

        // The linked worktree holds two conversations; the second one is its current one.
        manager->activate(linkedPath);
        const QString earlier = manager->activeConversationId(linkedPath);
        manager->renameConversation(linkedPath, earlier, QStringLiteral("Earlier"));
        manager->newSession(linkedPath);
        const QString later = manager->activeConversationId(linkedPath);
        QVERIFY(!earlier.isEmpty() && later != earlier);
        view->setActivePath(repositoryPath);
        manager->activate(repositoryPath);
        QTest::qWait(200);

        QStringList published;
        connect(manager, &faifocode::AgentSessionManager::messagesReset, &window,
                [&published, manager, linkedPath](const QString& path, const QVariantList&) {
                    if (path == linkedPath)
                        published.append(manager->activeConversationId(path));
                });
        emit sidebar->conversationRequested(linkedPath, earlier, "local");
        QCOMPARE(view->activePath(), linkedPath);
        QCOMPARE(manager->activeConversationId(linkedPath), earlier);
        // Only the requested conversation reaches the transcript: the worktree's current one is
        // never published first.
        QCOMPARE(published, QStringList{earlier});
    }

    void renameOpensTheMocksDialogInTheWindow() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        // Never the installed app's daemon: a socket where none listens.
        const QByteArray oldData = qgetenv("FAIFOCODE_DAEMON_DATA_DIR");
        const QByteArray oldSocket = qgetenv("FAIFOCODE_DAEMON_SOCKET");
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", settings.path().toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", (settings.path() + "/no-daemon").toUtf8());
        const auto restore = qScopeGuard([&] {
            oldData.isNull() ? qunsetenv("FAIFOCODE_DAEMON_DATA_DIR")
                             : qputenv("FAIFOCODE_DAEMON_DATA_DIR", oldData);
            oldSocket.isNull() ? qunsetenv("FAIFOCODE_DAEMON_SOCKET")
                               : qputenv("FAIFOCODE_DAEMON_SOCKET", oldSocket);
        });
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* sidebar = window.findChild<faifocode::ActivityBar*>(QStringLiteral("activityBar"));
        QVERIFY(manager && sidebar);
        const QString path = QFileInfo(workspace.path()).canonicalFilePath();
        manager->activate(path);
        const QString id = manager->activeConversationId(path);
        QVERIFY(!id.isEmpty());
        manager->renameConversation(path, id, QStringLiteral("Old name"));
        const auto title = [&] {
            for (const QVariant& value : manager->conversations(path))
                if (value.toMap().value(QStringLiteral("id")).toString() == id)
                    return value.toMap().value(QStringLiteral("title")).toString();
            return QString();
        };
        const auto openRename = [&]() -> faifo::Dialog* {
            emit sidebar->conversationRenameRequested(path, id, "local");
            faifo::Dialog* dialog = nullptr;
            QTest::qWaitFor(
                [&] {
                    dialog = window.findChild<faifo::Dialog*>(
                        QStringLiteral("renameConversationDialog"));
                    return dialog != nullptr && dialog->isVisible();
                },
                2000);
            return dialog;
        };

        // A card inside the window, as the mock's: title, a Name field, Cancel and Rename.
        QPointer<faifo::Dialog> dialog = openRename();
        QVERIFY(dialog);
        QVERIFY(!dialog->isWindow());
        QCOMPARE(dialog->title(), QStringLiteral("Rename conversation"));
        auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("renameConversationField"));
        QVERIFY(field);
        QCOMPARE(field->text(), QStringLiteral("Old name"));
        QStringList actions;
        for (auto* button : dialog->card()->findChildren<QAbstractButton*>())
            if (!dialog->body()->isAncestorOf(button) && !button->text().isEmpty())
                actions.append(button->text());
        QCOMPARE(actions, (QStringList{QStringLiteral("Cancel"), QStringLiteral("Rename")}));
        captureDialog(window, QStringLiteral("rename-conversation"), &theme);

        // Escape keeps the name; Return renames.
        QTest::keyClick(field, Qt::Key_Escape);
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(title(), QStringLiteral("Old name"));
        dialog = openRename();
        QVERIFY(dialog);
        field = dialog->findChild<QLineEdit*>(QStringLiteral("renameConversationField"));
        field->setText(QStringLiteral("New name"));
        QTest::keyClick(field, Qt::Key_Return);
        QTRY_VERIFY(dialog.isNull());
        QTRY_COMPARE(title(), QStringLiteral("New name"));
    }

    void sidebarConversationOpensItsWorktree() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString repository = directory.filePath(QStringLiteral("sample-project"));
        const QString linked = directory.filePath(QStringLiteral("sample-project-feature"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("conversation-switch-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Conversation Switch Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(readme.write("test\n") > 0);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-qb"),
                     QStringLiteral("feature/sidebar-switch"), linked, QStringLiteral("HEAD")}));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));

        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(view && manager);
        const QString repositoryPath = QFileInfo(repository).canonicalFilePath();
        const QString linkedPath = QFileInfo(linked).canonicalFilePath();
        manager->renameConversation(repositoryPath, manager->activeConversationId(repositoryPath),
                                    QStringLiteral("Main conversation"));
        manager->activate(linkedPath);
        manager->renameConversation(linkedPath, manager->activeConversationId(linkedPath),
                                    QStringLiteral("Feature conversation"));
        view->setActivePath(repositoryPath);
        manager->activate(repositoryPath);

        QVERIFY(sidebar_destinations::openExplorer(window));
        QTRY_VERIFY(!view->isVisible());
        const auto conversationButton = [&window](const QString& title) -> QAbstractButton* {
            for (auto* button : window.findChildren<QAbstractButton*>(
                     QStringLiteral("productConversationButton"))) {
                if (button->accessibleName() == title)
                    return button;
            }
            return nullptr;
        };
        // Repository > conversation: both worktrees' conversations share one repository group.
        QTRY_VERIFY(conversationButton(QStringLiteral("Feature conversation")) != nullptr);
        QVERIFY(conversationButton(QStringLiteral("Main conversation")) != nullptr);
        QCOMPARE(conversationButton(QStringLiteral("Feature conversation"))
                     ->property("worktreePath")
                     .toString(),
                 linkedPath);
        conversationButton(QStringLiteral("Feature conversation"))->click();

        // Opening a conversation switches to the worktree it runs in.
        QTRY_COMPARE(view->activePath(), linkedPath);
        QTRY_VERIFY(view->isVisible());
        QTRY_VERIFY(conversationButton(QStringLiteral("Feature conversation")) != nullptr &&
                    conversationButton(QStringLiteral("Feature conversation"))->isChecked());
        QVERIFY(conversationButton(QStringLiteral("Main conversation")) != nullptr);
        QTRY_VERIFY(([&window] {
            for (auto* process : window.findChildren<QProcess*>()) {
                if (process->state() != QProcess::NotRunning) {
                    return false;
                }
            }
            return true;
        })());

        // A deleted worktree keeps its conversation under the repository and opens as history,
        // never through openFolder (which would reject the missing path with a modal error).
        conversationButton(QStringLiteral("Main conversation"))->click();
        QTRY_COMPARE(view->activePath(), repositoryPath);
        QVERIFY(QDir(linkedPath).removeRecursively());
        QTRY_VERIFY(conversationButton(QStringLiteral("Feature conversation")) != nullptr);
        const QString featureId = conversationButton(QStringLiteral("Feature conversation"))
                                      ->property("conversationId")
                                      .toString();
        bool modalShown = false;
        // The old path opened a blocking QMessageBox; close it so a regression fails instead of
        // hanging.
        QTimer::singleShot(500, &window, [&modalShown] {
            if (auto* modal = QApplication::activeModalWidget()) {
                modalShown = true;
                modal->close();
            }
        });
        conversationButton(QStringLiteral("Feature conversation"))->click();
        QTRY_COMPARE(view->activePath(), linkedPath);
        QCOMPARE(manager->activeConversationId(linkedPath), featureId);
        QTest::qWait(600);
        QVERIFY(!modalShown);
        QTRY_VERIFY(conversationButton(QStringLiteral("Feature conversation")) != nullptr &&
                    conversationButton(QStringLiteral("Feature conversation"))->isChecked());
        QVERIFY(!conversationButton(QStringLiteral("Main conversation"))->isChecked());
    }

    void listsUserCreatedConversationInSidebarBeforeFirstTurn() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(settings.isValid());
        QVERIFY(workspace.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(view);
        const auto conversationButton = [&window](const QString& title) -> QAbstractButton* {
            for (auto* button : window.findChildren<QAbstractButton*>(
                     QStringLiteral("productConversationButton"))) {
                if (button->accessibleName() == title)
                    return button;
            }
            return nullptr;
        };
        QVERIFY(conversationButton(QStringLiteral("New conversation")) == nullptr);
        view->requestNewSession();
        QTRY_VERIFY(conversationButton(QStringLiteral("New conversation")) != nullptr);
        QVERIFY(conversationButton(QStringLiteral("New conversation"))->isChecked());
    }

    // Repository & worktree → Create worktree… makes a worktree for the conversation that
    // opened the picker: the open folder stays, and deleting the conversation offers it.
    void pickerCreatesTheWorktreeForThisConversation() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString repository = directory.filePath(QStringLiteral("sample-project"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("picker-worktree-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Picker Worktree Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(readme.write("test\n") > 0);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(view && manager);
        QTRY_VERIFY(!manager->activeConversationId(view->activePath()).isEmpty());
        const QString agentPath = view->activePath();
        const QString conversation = manager->activeConversationId(agentPath);

        view->requestExecutionWorktree();
        faifo::Dialog* picker = nullptr;
        QTRY_VERIFY((picker = window.findChild<faifo::Dialog*>(
                         QStringLiteral("executionWorktreeDialog"))) != nullptr);
        auto* createButton =
            picker->findChild<QAbstractButton*>(QStringLiteral("createWorktreeButton"));
        QVERIFY(createButton);
        createButton->click();
        {
            auto* card = openCard(window, QStringLiteral("agentWorktreeDialogCard"));
            QVERIFY(card);
            auto* start = card->findChild<QWidget*>(QStringLiteral("worktreeStartConversation"));
            auto* note = card->findChild<QWidget*>(QStringLiteral("worktreeConversationNote"));
            QVERIFY(start && note);
            QVERIFY(!start->isVisibleTo(card));
            QVERIFY(note->isVisibleTo(card));
            auto* name = card->findChild<QLineEdit*>(QStringLiteral("worktreeBranchName"));
            auto* confirm =
                card->findChild<QAbstractButton*>(QStringLiteral("worktreeDialogConfirm"));
            QVERIFY(name && confirm);
            name->setText(QStringLiteral("feature/from-picker"));
            QTRY_VERIFY(confirm->isEnabled());
            confirm->click();
        }
        const QString createdPath =
            directory.filePath(QStringLiteral("sample-project-feature-from-picker"));
        QTRY_VERIFY_WITH_TIMEOUT(
            manager->conversationOwnedWorktreePaths(agentPath, conversation).size() == 1, 5000);
        QCOMPARE(
            QFileInfo(manager->conversationOwnedWorktreePaths(agentPath, conversation).constFirst())
                .canonicalFilePath(),
            QFileInfo(createdPath).canonicalFilePath());
        // The folder the window opened stays open; only the conversation moves.
        QCOMPARE(view->activePath(), agentPath);
        QCOMPARE(manager->activeConversationId(agentPath), conversation);
    }

    void listsLinkedWorktreeConversationInSidebarBeforeFirstTurn() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString repository = directory.filePath(QStringLiteral("sample-project"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("listed-worktree-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Listed Worktree Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(readme.write("test\n") > 0);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(view);
        const auto conversationButton = [&window](const QString& title) -> QAbstractButton* {
            for (auto* button : window.findChildren<QAbstractButton*>(
                     QStringLiteral("productConversationButton"))) {
                if (button->accessibleName() == title)
                    return button;
            }
            return nullptr;
        };
        QVERIFY(conversationButton(QStringLiteral("New conversation")) == nullptr);

        view->requestNewSession();
        {
            auto* card = openCard(window, QStringLiteral("agentConversationDialogCard"));
            QVERIFY(card);
            auto* dialog = card->findChild<QWidget*>(QStringLiteral("agentConversationDialog"));
            auto* confirm =
                card->findChild<QAbstractButton*>(QStringLiteral("worktreeDialogConfirm"));
            QVERIFY(dialog && confirm);
            QVERIFY(dialog->findChild<QCheckBox*>(QStringLiteral("createWorktreeCheck")) ==
                    nullptr);
            auto* base = dialog->findChild<QComboBox*>(QStringLiteral("worktreeBaseWorktree"));
            auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("worktreeBranchName"));
            auto* create =
                dialog->findChild<QRadioButton*>(QStringLiteral("createNewWorktreeRadio"));
            QVERIFY(base && name && create);
            QVERIFY(base->count() >= 1);
            // The second section cuts a branch; the first runs in a checkout as it is.
            QVERIFY(!name->isEnabled());
            create->setChecked(true);
            QVERIFY(name->isEnabled());
            QCOMPARE(name->placeholderText(), QStringLiteral("new branch name"));
            name->setText(QStringLiteral("feature/sidebar-listed"));
            QTRY_VERIFY(confirm->isEnabled());
            confirm->click();
        }

        QTRY_VERIFY_WITH_TIMEOUT(conversationButton(QStringLiteral("New conversation")) != nullptr,
                                 5000);
        const QString linkedPath =
            QFileInfo(directory.filePath(QStringLiteral("sample-project-feature-sidebar-listed")))
                .canonicalFilePath();
        QVERIFY(!linkedPath.isEmpty());
        QCOMPARE(conversationButton(QStringLiteral("New conversation"))
                     ->property("worktreePath")
                     .toString(),
                 linkedPath);
        QVERIFY(conversationButton(QStringLiteral("New conversation"))->isChecked());
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(manager);
        QCOMPARE(manager->ownedWorktrees(linkedPath).size(), 1);
        const QString conversationId = manager->activeConversationId(linkedPath);
        QVERIFY(!conversationId.isEmpty());
        QVERIFY(manager->conversationOwnsWorktree(linkedPath, conversationId));
        view->requestDeleteConversation(conversationId);
        {
            auto* card = openCard(window, QStringLiteral("conversationDeleteDialogCard"));
            QVERIFY(card);
            auto* dialog = card->findChild<QWidget*>(QStringLiteral("conversationDeleteDialog"));
            auto* confirm =
                card->findChild<QAbstractButton*>(QStringLiteral("conversationDeleteConfirm"));
            QVERIFY(dialog && confirm);
            auto* linked =
                dialog->findChild<QCheckBox*>(QStringLiteral("deleteLinkedWorktreeCheck"));
            QVERIFY(linked);
            QVERIFY(linked->isEnabled());
            // The dialog names every checkout the deletion would remove.
            auto* paths = dialog->findChild<QLabel*>(QStringLiteral("linkedWorktreePaths"));
            QVERIFY(paths);
            QVERIFY(paths->text().contains(QFileInfo(linkedPath).fileName()));
            QVERIFY(!dialog->findChild<QCheckBox*>(QStringLiteral("forceDeleteWorktreeCheck")));
            linked->setChecked(true);
            QCOMPARE(confirm->text(), QStringLiteral("Delete"));
            card->reject();
        }
        QCOMPARE(manager->ownedWorktrees(linkedPath).size(), 1);

        // Deleting the conversation keeps a worktree that has an unsaved editor, like the
        // sidebar's "Delete worktree…" does.
        const QString notes = QDir(linkedPath).filePath(QStringLiteral("notes.txt"));
        {
            QFile file(notes);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("saved\n"), 6);
        }
        window.openFile(notes);
        faifocode::EditorWidget* notesEditor = nullptr;
        QTRY_VERIFY([&] {
            for (auto* editor : window.findChildren<faifocode::EditorWidget*>()) {
                if (QFileInfo(editor->document().filePath()).canonicalFilePath() ==
                    QFileInfo(notes).canonicalFilePath())
                    notesEditor = editor;
            }
            return notesEditor != nullptr;
        }());
        notesEditor->replaceAllText("unsaved\n");
        QVERIFY(notesEditor->document().isModified());
        // Another conversation, born in the main checkout, now runs in the linked worktree.
        auto* appServer = window.findChild<faifocode::CodexAppServer*>();
        QVERIFY(appServer);
        emit appServer->daemonSessionDiscovered(
            QJsonObject{{QStringLiteral("session_id"), QStringLiteral("running-elsewhere")},
                        {QStringLiteral("session_generation"), 1},
                        {QStringLiteral("conversation_path"), repository},
                        {QStringLiteral("worktree_path"), linkedPath},
                        {QStringLiteral("state"), QStringLiteral("running")}});
        QVERIFY(manager->runningCheckoutPaths().contains(linkedPath));
        auto* gitService = window.findChild<faifocode::GitService*>();
        QVERIFY(gitService);
        gitService->setWorkspacePath(linkedPath);
        QCOMPARE(gitService->worktrees().size(), 0);
        // Keep the refresh pending while testing the deletion guard.
        const QSignalBlocker holdRefresh(gitService);
        QSignalSpy deleted(manager, &faifocode::AgentSessionManager::conversationDeletionFinished);
        view->requestDeleteConversation(conversationId);
        {
            auto* card = openCard(window, QStringLiteral("conversationDeleteDialogCard"));
            QVERIFY(card);
            auto* dialog = card->findChild<QWidget*>(QStringLiteral("conversationDeleteDialog"));
            auto* confirm =
                card->findChild<QAbstractButton*>(QStringLiteral("conversationDeleteConfirm"));
            QVERIFY(dialog && confirm);
            auto* linked =
                dialog->findChild<QCheckBox*>(QStringLiteral("deleteLinkedWorktreeCheck"));
            QVERIFY(linked);
            linked->setChecked(true);
            // The workbench goes behind, so the notice about what was kept has to wait.
            auto* frame = window.findChild<faifocode::WindowFrame*>();
            QVERIFY(frame);
            const QWidget elsewhere;
            frame->setFront(&elsewhere);
            confirm->click();
        }
        QTRY_COMPARE_WITH_TIMEOUT(deleted.size(), 1, 5000);
        QVERIFY(!window.findChild<QMessageBox*>(QStringLiteral("worktreeDeletionSkipped")));
        window.findChild<faifocode::WindowFrame*>()->setFront(&window);
        QMessageBox* kept = nullptr;
        QTRY_VERIFY((kept = window.findChild<QMessageBox*>(
                         QStringLiteral("worktreeDeletionSkipped"))) != nullptr);
        QVERIFY(kept->text().contains(QStringLiteral("unsaved changes")));
        QVERIFY(kept->text().contains(QStringLiteral("an agent is running")));
        kept->accept();
        QVERIFY(QFileInfo(QDir(linkedPath).filePath(QStringLiteral(".git"))).isFile());
    }

    void restoresConversationConfigurationFromConversationStore() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(settings.isValid());
        QVERIFY(workspace.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString path = QFileInfo(workspace.path()).canonicalFilePath();
        {
            faifocode::ThemeManager theme(*qApp);
            faifocode::MainWindow window(theme);
            window.openFolder(path);
            window.show();
            QVERIFY(sidebar_destinations::openAgentWorkspace(window));
            auto* manager = window.findChild<faifocode::AgentSessionManager*>();
            QVERIFY(manager);
            manager->setConversationConfiguration(path, QStringLiteral("stale-model"),
                                                  QStringLiteral("low"),
                                                  QStringLiteral("read-only"));
            QVERIFY(window.close());
        }

        {
            faifocode::AgentSessionManager manager;
            manager.activate(path);
            manager.setConversationConfiguration(path, QStringLiteral("persisted-model"),
                                                 QStringLiteral("high"),
                                                 QStringLiteral("danger-full-access"));
        }

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow reopened(theme);
        reopened.openFolder(path);
        reopened.show();
        auto* view = reopened.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = reopened.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(view && manager);
        QTRY_COMPARE(view->conversationModel(), QStringLiteral("persisted-model"));
        QCOMPARE(view->conversationEffort(), QStringLiteral("high"));
        QCOMPARE(view->conversationPermission(), QStringLiteral("danger-full-access"));
        const QVariantMap configuration = manager->conversationConfiguration(path);
        QCOMPARE(configuration.value(QStringLiteral("model")).toString(),
                 QStringLiteral("persisted-model"));
        QCOMPARE(configuration.value(QStringLiteral("effort")).toString(), QStringLiteral("high"));
        QCOMPARE(configuration.value(QStringLiteral("permission")).toString(),
                 QStringLiteral("danger-full-access"));
    }

    void selectsMissingWorktreeWithoutChangingEditorWorkspace() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const QString missing =
            QDir(QFileInfo(directory.path()).canonicalFilePath()).filePath("removed-worktree");
        QVERIFY(QDir().mkdir(missing));
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(directory.path());
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(view);
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(manager);
        manager->activate(missing);
        const QString id = manager->activeConversationId(missing);
        manager->renameConversation(missing, id, "Retained conversation");
        QVERIFY(QDir().rmdir(missing));
        const QString title = window.windowTitle();
        view->selectWorktree(missing);
        QCOMPARE(view->activePath(), missing);
        QCOMPARE(manager->activeConversationId(missing), id);
        QCOMPARE(view->sessionTitle(), QStringLiteral("Retained conversation"));
        QCOMPARE(view->sessionStatus(), QStringLiteral("Worktree missing"));
        // The registry key may outlive its checkout after the daemon moves execution.
        emit manager->executionContextChanged(missing, id, "replacement", directory.path(), 2);
        QCOMPARE(view->executionPath(), directory.path());
        QVERIFY(view->sessionStatus() != QStringLiteral("Worktree missing"));
        emit manager->sessionStateChanged(missing, "Retained conversation", "Working", true);
        QCOMPARE(view->sessionStatus(), QStringLiteral("Working"));
        QCOMPARE(window.windowTitle(), title);
        view->selectWorktree(directory.path());
        QCOMPARE(view->activePath(), QFileInfo(directory.path()).canonicalFilePath());
        QVERIFY(view->sessionStatus() != QStringLiteral("Worktree missing"));

        const QString currentPath = view->activePath();
        const QString currentId = manager->activeConversationId(currentPath);
        manager->renameConversation(currentPath, currentId, "Current conversation");
        view->selectWorktree(missing);
        QCOMPARE(view->activePath(), missing);
        auto* sidebar = window.findChild<faifocode::ActivityBar*>("activityBar");
        QVERIFY(sidebar);
        emit sidebar->conversationRequested(currentPath, currentId, "local");
        QCOMPARE(view->activePath(), currentPath);
        QCOMPARE(manager->activeConversationId(currentPath), currentId);
        QCOMPARE(view->sessionTitle(), QStringLiteral("Current conversation"));
        QVERIFY(view->sessionStatus() != QStringLiteral("Worktree missing"));
        QCOMPARE(window.windowTitle(), title);
    }

    // A conversation whose worktree was deleted still opens its repository: Atlas listed the
    // Atlases of whichever repository was open before, under a sidebar showing another.
    void missingWorktreeConversationOpensItsRepository() {
        QTemporaryDir settings;
        QTemporaryDir directory;
        QVERIFY(settings.isValid());
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString faifocode = directory.filePath(QStringLiteral("faifocode"));
        const QString sampleProject = directory.filePath(QStringLiteral("sample-project"));
        const QString linked = directory.filePath(QStringLiteral("faifocode-refactor"));
        const auto git = [](const QString& repository, const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        for (const QString& repository : {faifocode, sampleProject}) {
            QVERIFY(QDir().mkpath(repository));
            QVERIFY(git(repository, {QStringLiteral("init"), QStringLiteral("-q"),
                                     QStringLiteral("-b"), QStringLiteral("main")}));
            QVERIFY(git(repository, {QStringLiteral("config"), QStringLiteral("user.email"),
                                     QStringLiteral("atlas-root-test@example.invalid")}));
            QVERIFY(git(repository, {QStringLiteral("config"), QStringLiteral("user.name"),
                                     QStringLiteral("Atlas Root Test")}));
            QVERIFY(git(repository, {QStringLiteral("commit"), QStringLiteral("-q"),
                                     QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                                     QStringLiteral("initial")}));
        }
        QVERIFY(git(faifocode,
                    {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-qb"),
                     QStringLiteral("refactor"), linked, QStringLiteral("HEAD")}));
        const QString atlas = QDir(sampleProject).filePath(QStringLiteral("design/crm.ketatlas"));
        QVERIFY(QDir().mkpath(atlas));
        QFile manifest(QDir(atlas).filePath(QStringLiteral("atlas.json")));
        QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(manifest.write(R"({"version":1,"title":"CRM","screens":[],"flows":[]})") > 0);
        manifest.close();

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(faifocode);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* view = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        auto* index = window.findChild<faifocode::AtlasIndex*>();
        QVERIFY(view && manager && index);
        const QString faifocodePath = QFileInfo(faifocode).canonicalFilePath();
        const QString sampleProjectPath = QFileInfo(sampleProject).canonicalFilePath();
        const QString linkedPath = QFileInfo(linked).canonicalFilePath();
        manager->activate(linkedPath);
        const QString id = manager->activeConversationId(linkedPath);
        manager->renameConversation(linkedPath, id, QStringLiteral("Refactor conversation"));
        const auto conversationButton = [&window]() -> QAbstractButton* {
            for (auto* button : window.findChildren<QAbstractButton*>(
                     QStringLiteral("productConversationButton"))) {
                if (button->accessibleName() == QStringLiteral("Refactor conversation"))
                    return button;
            }
            return nullptr;
        };
        QTRY_VERIFY(conversationButton() != nullptr);

        window.openFolder(sampleProject);
        QVERIFY(QDir(linkedPath).removeRecursively());
        QCOMPARE(index->workspaceRoot(), sampleProjectPath);
        QTRY_COMPARE(index->atlases().size(), 1);

        // Still listed under faifocode in the sidebar; that is the row the reader clicks.
        QTRY_VERIFY(conversationButton() != nullptr);
        conversationButton()->click();
        QCOMPARE(index->workspaceRoot(), faifocodePath);
        QTRY_VERIFY(index->atlases().isEmpty());
        // The conversation itself still opens as history of its deleted worktree.
        QCOMPARE(view->activePath(), linkedPath);
        QCOMPARE(manager->activeConversationId(linkedPath), id);
        QCOMPARE(view->sessionStatus(), QStringLiteral("Worktree missing"));

        // Source Control shows the window's folder, but the sidebar keeps this conversation
        // selected and the status bar says which folder is shown instead.
        QAction* sourceControl = nullptr;
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Source Control"))
                sourceControl = action;
        }
        QVERIFY(sourceControl);
        sourceControl->setChecked(true);
        QTRY_VERIFY(conversationButton() != nullptr &&
                    conversationButton()->property("selectedConversation").toBool());
        QVERIFY(
            window.statusBar()->currentMessage().contains(QStringLiteral("worktree was deleted")));
    }

    void derivesWorktreeNameFromBranchName() {
        QCOMPARE(faifocode::AgentWorktreeCreator::directoryNameForBranch(
                     QStringLiteral(" feature/agent-ui ")),
                 QStringLiteral("feature-agent-ui"));
        QCOMPARE(faifocode::AgentWorktreeCreator::worktreePath(
                     QStringLiteral("/projects/faifocode"), QStringLiteral("feature/agent-ui")),
                 QStringLiteral("/projects/faifocode-feature-agent-ui"));
    }

    void createsBranchAndWorktree() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString repository = directory.filePath(QStringLiteral("faifocode"));
        QVERIFY(QDir().mkpath(repository));

        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.setWorkingDirectory(repository);
            process.start(QStringLiteral("git"), arguments);
            if (!process.waitForFinished(5000)) {
                return false;
            }
            return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("develop")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("agent-worktree-test@example.invalid")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"),
                     QStringLiteral("Agent Worktree Test")}));
        QFile readme(QDir(repository).filePath(QStringLiteral("README.md")));
        QVERIFY(readme.open(QIODevice::WriteOnly | QIODevice::Text));
        QCOMPARE(readme.write("test\n"), 5);
        readme.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("README.md")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));
        QVERIFY(git({"branch", "base"}));
        QVERIFY(git({"update-ref", "refs/remotes/origin/base", "HEAD"}));
        QVERIFY(git({"commit", "--allow-empty", "-qm", "later"}));

        // The forms open as cards over a window, as in the app (#422).
        QWidget host;
        host.resize(900, 720);
        host.show();
        auto* dialogForm = new faifocode::AgentWorktreeDialog(repository);
        faifocode::AgentWorktreeDialog& dialog = *dialogForm;
        QPointer<faifo::Dialog> dialogCard = dialog.present(&host);
        QVERIFY(dialogCard->isOpen());
        QCOMPARE(dialogCard->parentWidget(), &host);
        QCOMPARE(dialogCard->title(), QStringLiteral("Create worktree"));
        auto* bases = dialog.findChild<QComboBox*>("worktreeBaseBranch");
        auto* name = dialog.findChild<QLineEdit*>("worktreeBranchName");
        auto* confirm =
            dialogCard->findChild<QAbstractButton*>(QStringLiteral("worktreeDialogConfirm"));
        QVERIFY(bases && name && confirm);
        QCOMPARE(host.focusWidget(), name);
        QTRY_VERIFY(bases->isEnabled());
        QCOMPARE(dialog.baseBranch(), QStringLiteral("refs/heads/develop"));
        QVERIFY(!confirm->isEnabled());
        QVERIFY(bases->findData("refs/heads/base") >= 0);
        QVERIFY(bases->findData("refs/remotes/origin/base") >= 0);
        bases->setCurrentIndex(bases->findData("refs/remotes/origin/base"));
        name->setText("feature/agent-ui");
        QVERIFY(confirm->isEnabled());
        // As the mock: a new worktree opens in Agent Workspace unless the reader says no.
        auto* startConversation =
            dialog.findChild<QAbstractButton*>(QStringLiteral("worktreeStartConversation"));
        QVERIFY(startConversation && startConversation->isChecked());
        QVERIFY(dialog.startConversation());
        startConversation->click();
        QVERIFY(!dialog.startConversation());
        startConversation->click();
        // The searchable select shows its value once: the line edit covers the kit's own.
        QCOMPARE(bases->lineEdit()->text(), QStringLiteral("origin/base"));
        const QImage field = bases->grab().toImage();
        const QPoint valueStart = bases->lineEdit()->geometry().topLeft() + QPoint(1, 1);
        QCOMPARE(field.pixelColor(valueStart),
                 static_cast<faifo::Select*>(bases)->recipe().background);
        if (const auto screenshot = qEnvironmentVariable("FAIFOCODE_WORKTREE_DIALOG_SCREENSHOT");
            !screenshot.isEmpty())
            QVERIFY(host.grab().save(screenshot));
        captureDialog(host, QStringLiteral("create-worktree"));
        const QString createdBranch = dialog.branchName();
        const QString createdBase = dialog.baseBranch();
        // Closing the card deletes it and its form.
        dialogCard->reject();
        QTRY_VERIFY(dialogCard.isNull());

        faifocode::GitWorktree current;
        current.path = repository;
        current.branch = QStringLiteral("develop");
        current.current = true;
        auto* conversationForm = new faifocode::AgentWorktreeDialog(
            repository, nullptr, faifocode::AgentWorktreeDialog::Purpose::Conversation, repository,
            {current});
        faifocode::AgentWorktreeDialog& conversation = *conversationForm;
        QPointer<faifo::Dialog> conversationCard = conversation.present(&host);
        QVERIFY(conversationCard->isOpen());
        QCOMPARE(conversationCard->title(), QStringLiteral("New conversation"));
        QCOMPARE(conversationCard->card()->width(), 560);
        QVERIFY(conversation.findChild<QCheckBox*>(QStringLiteral("createWorktreeCheck")) ==
                nullptr);
        auto* conversationBases =
            conversation.findChild<QComboBox*>(QStringLiteral("worktreeBaseWorktree"));
        auto* conversationName = conversation.findChild<QLineEdit*>("worktreeBranchName");
        auto* conversationBranches =
            conversation.findChild<QComboBox*>(QStringLiteral("worktreeBaseBranch"));
        auto* conversationCreate =
            conversation.findChild<QRadioButton*>(QStringLiteral("createNewWorktreeRadio"));
        auto* conversationExisting =
            conversation.findChild<QRadioButton*>(QStringLiteral("useExistingWorktreeRadio"));
        auto* conversationConfirm =
            conversationCard->findChild<QAbstractButton*>(QStringLiteral("worktreeDialogConfirm"));
        auto* conversationError =
            conversation.findChild<QLabel*>(QStringLiteral("worktreeDialogError"));
        QVERIFY(conversationBases && conversationName && conversationBranches &&
                conversationCreate && conversationExisting && conversationConfirm &&
                conversationError);
        // The first section is the default: run where the reader already is.
        QVERIFY(conversationExisting->isChecked());
        {
            faifocode::ThemeManager theme(*qApp);
            for (const bool dark : {true, false}) {
                theme.previewMode(dark ? faifocode::ThemeManager::Mode::Dark
                                       : faifocode::ThemeManager::Mode::Light);
                QTest::qWait(30);
                QStyleOptionButton option;
                option.initFrom(conversationExisting);
                const QRect indicator = conversationExisting->style()->subElementRect(
                    QStyle::SE_RadioButtonIndicator, &option, conversationExisting);
                const auto image = conversationExisting->grab().toImage();
                QVERIFY(!image.isNull());
                const QColor centre = image.pixelColor(
                    (QPointF(indicator.center()) * image.devicePixelRatio()).toPoint());
                QCOMPARE(centre, conversationExisting->palette().color(QPalette::Text));
                if (const auto capture = qEnvironmentVariable("FAIFOCODE_RADIO_SCREENSHOT");
                    !capture.isEmpty())
                    QVERIFY(host.grab().save(capture + (dark ? ".dark.png" : ".light.png")));
            }
            theme.cancelPreview();
        }
        QCOMPARE(conversationBases->count(), 1);
        QVERIFY(conversationBases->isEnabled());
        QVERIFY(!conversationName->isEnabled());
        QVERIFY(!conversationBranches->isEnabled());
        QCOMPARE(conversation.selectedWorktreePath(), QFileInfo(repository).canonicalFilePath());
        QVERIFY(!conversation.createWorktree());
        QVERIFY(conversationConfirm->isEnabled());
        QTRY_VERIFY(conversation.property("localBranchesReady").toBool());

        // A worktree made outside FaifoCode while the dialog is open joins the list,
        // and the one the reader picked stays picked.
        const QString elsewherePath = directory.filePath(QStringLiteral("made-elsewhere"));
        QVERIFY(QDir().mkpath(elsewherePath));
        faifocode::GitWorktree elsewhere;
        elsewhere.path = elsewherePath;
        elsewhere.branch = QStringLiteral("elsewhere");
        conversation.setWorktrees({current, elsewhere});
        QCOMPARE(conversationBases->count(), 2);
        QCOMPARE(conversation.selectedWorktreePath(), QFileInfo(repository).canonicalFilePath());
        const QString elsewhereCanonical = QFileInfo(elsewherePath).canonicalFilePath();
        conversationBases->setCurrentIndex(conversationBases->findData(elsewhereCanonical));
        conversation.setWorktrees({elsewhere, current});
        QCOMPARE(conversation.selectedWorktreePath(), elsewhereCanonical);
        QVERIFY(conversationBases->isEnabled());
        conversation.setWorktrees({current});
        QCOMPARE(conversationBases->count(), 1);
        QCOMPARE(conversation.selectedWorktreePath(), QFileInfo(repository).canonicalFilePath());
        QTRY_VERIFY(conversation.property("localBranchesReady").toBool());

        // The second section names a branch to cut, and one to cut it from.
        conversationCreate->setChecked(true);
        QVERIFY(conversation.createWorktree());
        QVERIFY(conversationName->isEnabled());
        QVERIFY(conversationBranches->isEnabled());
        // The section not chosen is inert, so only one of them can be acted on.
        QVERIFY(!conversationBases->isEnabled());
        QCOMPARE(conversationName->placeholderText(), QStringLiteral("new branch name"));
        QVERIFY(conversationBranches->findData("refs/heads/develop") >= 0);
        QVERIFY(conversationBranches->findData("refs/remotes/origin/base") >= 0);
        QCOMPARE(conversationBranches->findData(QStringLiteral("HEAD")), -1);
        QCOMPARE(conversation.baseBranch(), QStringLiteral("refs/heads/develop"));
        QVERIFY(!conversationConfirm->isEnabled());
        conversationName->setText(QStringLiteral("develop"));
        QTRY_VERIFY(conversationConfirm->isEnabled());
        if (const auto screenshot =
                qEnvironmentVariable("FAIFOCODE_CONVERSATION_DIALOG_SCREENSHOT");
            !screenshot.isEmpty())
            QVERIFY(host.grab().save(screenshot));
        captureDialog(host, QStringLiteral("new-conversation"));
        conversationConfirm->click();
        // An invalid form keeps its card open.
        QVERIFY(conversationCard->isOpen());
        QVERIFY(conversationError->isVisible());
        QVERIFY(conversationError->text().contains(QStringLiteral("already exists")));
        conversationCard->reject();
        QTRY_VERIFY(conversationCard.isNull());

        faifocode::AgentWorktreeCreator creator;
        QSignalSpy created(&creator, &faifocode::AgentWorktreeCreator::created);
        QSignalSpy failed(&creator, &faifocode::AgentWorktreeCreator::failed);
        creator.create(repository, repository, createdBranch, createdBase);
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(failed.count(), 0);

        const QString expectedPath =
            directory.filePath(QStringLiteral("faifocode-feature-agent-ui"));
        QCOMPARE(created.constFirst().at(0).toString(),
                 QFileInfo(expectedPath).canonicalFilePath());
        QVERIFY(QFileInfo::exists(QDir(expectedPath).filePath(QStringLiteral("README.md"))));

        QProcess branch;
        branch.setWorkingDirectory(expectedPath);
        branch.start(QStringLiteral("git"),
                     {QStringLiteral("branch"), QStringLiteral("--show-current")});
        QVERIFY(branch.waitForFinished(5000));
        QCOMPARE(QString::fromUtf8(branch.readAllStandardOutput()).trimmed(),
                 QStringLiteral("feature/agent-ui"));
        branch.start("git", {"log", "-1", "--format=%s"});
        QVERIFY(branch.waitForFinished(5000));
        QCOMPARE(branch.readAllStandardOutput().trimmed(), QByteArray("initial"));

        QSignalSpy removed(&creator, &faifocode::AgentWorktreeCreator::removed);
        QFile untracked(QDir(expectedPath).filePath("keep.txt"));
        QVERIFY(untracked.open(QIODevice::WriteOnly));
        untracked.write("do not delete");
        untracked.close();
        creator.remove(repository, expectedPath);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(removed.count(), 0);
        QVERIFY(untracked.exists());
        QVERIFY(untracked.remove());
        QVERIFY(git({"worktree", "lock", expectedPath}));
        creator.remove(repository, expectedPath);
        QTRY_COMPARE(failed.count(), 2);
        QVERIFY(QFileInfo::exists(expectedPath));
        QVERIFY(git({"worktree", "unlock", expectedPath}));
        creator.remove(repository, expectedPath);
        QTRY_COMPARE(removed.count(), 1);
        QVERIFY(!QFileInfo::exists(expectedPath));
        QVERIFY(git({"show-ref", "--verify", "refs/heads/feature/agent-ui"}));
        creator.remove(repository, repository);
        QTRY_COMPARE(failed.count(), 3);
        QVERIFY(failed.last().first().toString().contains("main checkout"));

        creator.create(repository, repository, QStringLiteral("feature/keep-local"),
                       QStringLiteral("HEAD"));
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 2, 5000);
        const QString localPath =
            directory.filePath(QStringLiteral("faifocode-feature-keep-local"));
        QFile dirty(QDir(localPath).filePath(QStringLiteral("dirty.txt")));
        QVERIFY(dirty.open(QIODevice::WriteOnly));
        dirty.write("keep");
        dirty.close();
        creator.remove(repository, localPath);
        QTRY_COMPARE(failed.count(), 4);
        QVERIFY(dirty.exists());
        QVERIFY(dirty.remove());
        creator.remove(repository, localPath);
        QTRY_COMPARE(failed.count(), 5);
        QVERIFY(failed.last().first().toString().contains("no remote branch"));
        QCOMPARE(removed.count(), 1);
        QVERIFY(QFileInfo::exists(localPath));
    }

    // A changed file that has since been committed has no diff. With the status bar hidden
    // in the agent workspace, clicking it used to do nothing visible; it opens instead.
    void unchangedChatFileOpensInsteadOfEmptyDiff() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString repository = directory.filePath(QStringLiteral("committed"));
        QVERIFY(QDir().mkpath(repository));
        const auto git = [&repository](const QStringList& arguments) {
            QProcess process;
            process.start(QStringLiteral("git"),
                          QStringList{QStringLiteral("-C"), repository} + arguments);
            return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
                   process.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                     QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"),
                     QStringLiteral("diff-test@example.invalid")}));
        QVERIFY(git(
            {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Diff Test")}));
        const QString filePath = QDir(repository).filePath(QStringLiteral("done.cpp"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("int done = 1;\n") > 0);
        file.close();
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("done.cpp")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("initial")}));

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1200, 800);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        QTRY_VERIFY(!window.statusBar()->isVisible());
        auto* agentWorkspace = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agentWorkspace);
        agentWorkspace->setActivePath(repository);
        auto* gitService = window.findChild<faifocode::GitService*>();
        QVERIFY(gitService);
        QTRY_VERIFY_WITH_TIMEOUT(gitService->snapshot().isRepository(), 5000);
        agentWorkspace->requestFileDiff(QStringLiteral("done.cpp"));
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QTabWidget*>("agentDetailTabs") != nullptr, 5000);
        auto* detailTabs = window.findChild<QTabWidget*>("agentDetailTabs");
        QTRY_COMPARE_WITH_TIMEOUT(detailTabs->count(), 1, 5000);
        auto* editor = qobject_cast<faifocode::EditorWidget*>(detailTabs->currentWidget());
        QVERIFY2(editor, "an unchanged file should open in an editor tab");
        QCOMPARE(QFileInfo(editor->document().filePath()).canonicalFilePath(),
                 QFileInfo(filePath).canonicalFilePath());
    }

    void opensChatFilesInClosableDetailTabs() {
        QTemporaryDir settings;
        QTemporaryDir workspace;
        QVERIFY(settings.isValid());
        QVERIFY(workspace.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

        const QString filePath = workspace.filePath(QStringLiteral("index.html"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(file.write("<!doctype html><title>Agent detail</title>") > 0);
        file.close();
        const QString secondFilePath = workspace.filePath(QStringLiteral("second.html"));
        QFile secondFile(secondFilePath);
        QVERIFY(secondFile.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(secondFile.write("<!doctype html><title>Second detail</title>") > 0);
        secondFile.close();

        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", QByteArrayLiteral("/usr/bin:/bin"));
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(workspace.path());
        window.resize(1100, 700);
        window.show();

        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agentWorkspace = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agentWorkspace);
        QTRY_VERIFY(agentWorkspace->isVisible());
        QTRY_COMPARE(agentWorkspace->repositoryName(), QFileInfo(workspace.path()).fileName());
        // A folder without Git disables Source Control; set the action instead.
        auto* sourceAction = window.findChild<QAction*>(QStringLiteral("sourceControlAction"));
        QVERIFY(sourceAction);
        sourceAction->setChecked(true);
        // Repositories are added from the persistent product sidebar, which opens a
        // folder chooser; Spotlight only searches files and Atlases. Source Control has
        // no duplicate picker in its 224 px context panel.
        auto* addRepository = window.findChild<QAbstractButton*>("productMachineAddRepository");
        QVERIFY(addRepository);
        QCOMPARE(addRepository->toolTip(),
                 QStringLiteral("Add repository on %1").arg(faifocode::remote::thisMachineName()));
        QVERIFY(!window.findChild<faifocode::SpotlightDialog*>());
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));

        QTemporaryDir externalWorkspace;
        QVERIFY(externalWorkspace.isValid());
        const QString externalFilePath = externalWorkspace.filePath(QStringLiteral("external.cpp"));
        QFile externalFile(externalFilePath);
        QVERIFY(externalFile.open(QIODevice::WriteOnly | QIODevice::Text));
        QVERIFY(externalFile.write("int external = 1;\n") > 0);
        externalFile.close();
        QSignalSpy externalFileRequested(&window, &faifocode::MainWindow::repositoryFileRequested);
        QSignalSpy externalDiffRequested(&window,
                                         &faifocode::MainWindow::repositoryFileDiffRequested);
        agentWorkspace->setActivePath(externalWorkspace.path());
        agentWorkspace->openRelativeFile(QStringLiteral("external.cpp"));
        QCOMPARE(externalFileRequested.count(), 0);
        auto* externalTabs = window.findChild<QTabWidget*>("agentDetailTabs");
        QVERIFY(externalTabs);
        QCOMPARE(externalTabs->count(), 1);
        auto* externalEditor =
            qobject_cast<faifocode::EditorWidget*>(externalTabs->currentWidget());
        QVERIFY(externalEditor);
        QCOMPARE(QFileInfo(externalEditor->document().filePath()).canonicalFilePath(),
                 QFileInfo(externalFilePath).canonicalFilePath());
        agentWorkspace->openRelativeFile(QStringLiteral("external.cpp:42"));
        QCOMPARE(externalFileRequested.count(), 0);
        QCOMPARE(externalTabs->count(), 1);
        // Non-Git files fall back to the editor in the same window, even for a diff link.
        agentWorkspace->requestFileDiff(QStringLiteral("external.cpp"));
        QCOMPARE(externalDiffRequested.count(), 0);
        QCOMPARE(externalTabs->count(), 1);
        externalTabs->tabCloseRequested(0);
        QCOMPARE(externalTabs->count(), 0);
        agentWorkspace->setActivePath(workspace.path());

        window.openFile(filePath);
        auto* detailTabs = window.findChild<QTabWidget*>("agentDetailTabs");
        auto* editorSplit = window.findChild<QSplitter*>("editorSplit");
        QVERIFY(detailTabs);
        QVERIFY(editorSplit);
        QTRY_VERIFY(detailTabs->isVisible());
        QCOMPARE(detailTabs->count(), 1);
        auto* editor = qobject_cast<faifocode::EditorWidget*>(detailTabs->currentWidget());
        QVERIFY(editor);
        QCOMPARE(QFileInfo(editor->document().filePath()).canonicalFilePath(),
                 QFileInfo(filePath).canonicalFilePath());
        QVERIFY(!editorSplit->isVisible());
        window.openFile(filePath);
        QCOMPARE(detailTabs->count(), 1);

        const auto triggerTabAction = [](QTabBar* tabBar, const int index,
                                         const QString& actionText) {
            const QPoint position = tabBar->tabRect(index).center();
            if (!QMetaObject::invokeMethod(tabBar, "customContextMenuRequested",
                                           Qt::DirectConnection, Q_ARG(QPoint, position))) {
                return false;
            }
            QCoreApplication::processEvents();
            auto* menu =
                tabBar->window()->findChild<QMenu*>(QStringLiteral("agentDetailTabContextMenu"));
            if (menu == nullptr) {
                return false;
            }
            for (QAction* action : menu->actions()) {
                if (action->text() == actionText) {
                    action->trigger();
                    QCoreApplication::processEvents();
                    return true;
                }
            }
            menu->close();
            return false;
        };

        window.openFile(secondFilePath);
        QCOMPARE(detailTabs->count(), 2);
        QVERIFY(triggerTabAction(detailTabs->tabBar(), 0, QStringLiteral("Close Other Tabs")));
        QCOMPARE(detailTabs->count(), 1);
        auto* retainedEditor = qobject_cast<faifocode::EditorWidget*>(detailTabs->currentWidget());
        QVERIFY(retainedEditor);
        QCOMPARE(QFileInfo(retainedEditor->document().filePath()).canonicalFilePath(),
                 QFileInfo(filePath).canonicalFilePath());

        window.openFile(secondFilePath);
        QCOMPARE(detailTabs->count(), 2);
        QVERIFY(triggerTabAction(detailTabs->tabBar(), 0, QStringLiteral("Close All Tabs")));
        QCOMPARE(detailTabs->count(), 0);
        QTRY_VERIFY(!detailTabs->isVisible());
        QVERIFY(agentWorkspace->isVisible());
        QTRY_VERIFY(([&window] {
            for (auto* process : window.findChildren<QProcess*>()) {
                if (process->program().endsWith(QStringLiteral("/git")) &&
                    process->state() != QProcess::NotRunning) {
                    return false;
                }
            }
            return true;
        })());

        if (oldPath.isNull()) {
            qunsetenv("PATH");
        } else {
            qputenv("PATH", oldPath);
        }
    }
};

QTEST_MAIN(AgentWorkspaceShellTest)
#include "AgentWorkspaceShellTest.moc"
