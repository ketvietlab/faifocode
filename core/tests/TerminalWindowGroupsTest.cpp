// Window groups in FaifoTerm (#612): the Window menu, saving, opening, and the groups' own window.
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/groups/WindowGroupsWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoSelect.h"
#include "FaifoStyle.h"

#include <QAction>
#include <QApplication>
#include <QFileOpenEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace faifocode {
namespace {

int launches = 0; // How often the app said that it had started.

QAction* entry(const QWidget* window, const QString& menu, const QString& text) {
    const auto* found = window->findChild<QMenu*>(menu);
    if (found != nullptr)
        for (QAction* action : found->actions())
            if (action->text() == text)
                return action;
    return nullptr;
}

bool allRun(const TerminalWindow* window) {
    const auto panes = window->findChildren<TerminalTab*>();
    return std::all_of(panes.begin(), panes.end(),
                       [](const TerminalTab* pane) { return pane->isRunning(); });
}

template <typename Widget> Widget* visibleChild(const QWidget* parent, const QString& name) {
    for (auto* widget : parent->findChildren<Widget*>(name))
        if (widget->isVisible())
            return widget;
    return nullptr;
}

} // namespace

class TerminalWindowGroupsTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalWindowGroupsTest"));
        QApplication::setQuitOnLastWindowClosed(false);
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void init() {
        folder_ = std::make_unique<QTemporaryDir>();
        QVERIFY(folder_->isValid());
        store_ = std::make_unique<WindowGroupStore>(
            folder_->filePath(QStringLiteral("window-groups.json")));
        windows_ = std::make_unique<TerminalWindows>(*store_, nullptr);
    }

    void cleanup() {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (window->isVisible())
                window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        windows_.reset();
        store_.reset();
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    void opensWhatWasSaved() {
        const QString server = TerminalProfileStore::shared().add();
        const QString api = makeFolder(QStringLiteral("api"));
        TerminalWindow* first = windows_->open(api);
        first->setGeometry(40, 50, 600, 400);
        TerminalWindow* second = windows_->open(api);
        second->setGeometry(90, 100, 640, 420);
        second->setCustomTitle(QStringLiteral("On call"));
        second->addTab(api, {}, server);
        QTRY_VERIFY(allRun(second));
        QVERIFY(second->currentPanes()->split(Qt::Horizontal) != nullptr);
        second->currentPanes()->setZoomed(true);
        const TerminalTitleSettings title{QStringLiteral("Servers"),
                                          TerminalTitlePart::WorkingFolder};
        second->currentPanes()->setTitleSettings(title);
        second->addTab(folder_->path());
        second->findChild<QTabWidget*>()->setCurrentIndex(1);
        second->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(second));

        QCOMPARE(store_->save(QStringLiteral("Work"), windows_->arrangement(), false), QString());
        closeAll();
        QVERIFY(windows_->windows().isEmpty());

        QVERIFY(windows_->openGroup(store_->groups().constFirst().id));
        const QList<TerminalWindow*> opened = windows_->windows();
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened.at(0)->geometry(), QRect(40, 50, 600, 400));
        QCOMPARE(opened.at(1)->geometry(), QRect(90, 100, 640, 420));
        QVERIFY(QTest::qWaitForWindowActive(opened.at(1)));
        QCOMPARE(opened.at(1)->windowTitle(), QStringLiteral("On call"));
        auto* tabs = opened.at(1)->findChild<QTabWidget*>();
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->currentIndex(), 1);
        const TerminalPaneArea* panes = opened.at(1)->currentPanes();
        QCOMPARE(panes->panes().size(), 2);
        QVERIFY(panes->isZoomed());
        QCOMPARE(panes->titleSettings(), title);
        QCOMPARE(tabs->tabText(1), panes->focusedPane()->title());
        QVERIFY(tabs->tabText(1).startsWith(QStringLiteral("Servers")));
        QCOMPARE(panes->focusedPane()->profileId(), server);
        QCOMPARE(panes->focusedPane()->workingDirectory(), api);
        QTRY_VERIFY(allRun(opened.at(0)) && allRun(opened.at(1)));
        QTRY_VERIFY(opened.at(1)->currentTab()->view()->hasFocus());
        QVERIFY(visibleChild<QWidget>(opened.at(1), QStringLiteral("lostFolderNotice")) == nullptr);
    }

    void savesTheFolderTheShellIsIn() {
        const QString api = QFileInfo(makeFolder(QStringLiteral("api"))).canonicalFilePath();
        TerminalWindow* window = windows_->open(folder_->path());
        QTRY_VERIFY(window->currentTab()->isRunning());
        window->currentTab()->findChild<TerminalSession*>()->sendBytes(
            QStringLiteral("printf '\\033]7;file://%1\\007'\r").arg(api).toUtf8());
        QTRY_COMPARE(window->currentTab()->session().currentDirectory(), api);
        const TerminalPaneTree panes = window->savedLayout().tabs.constFirst().panes;
        QCOMPARE(panes.spec(panes.focusedPane()).directory, api);
    }

    void saysWhenAFolderIsGone() {
        const QString gone = makeFolder(QStringLiteral("gone"));
        TerminalWindow* window = windows_->open(gone);
        window->resize(900, 500);
        QTRY_VERIFY(allRun(window));
        QCOMPARE(store_->save(QStringLiteral("Work"), windows_->arrangement(), false), QString());
        closeAll();
        QVERIFY(QDir(gone).removeRecursively());

        QVERIFY(windows_->openGroup(store_->groups().constFirst().id));
        window = windows_->windows().constFirst();
        QTRY_VERIFY(allRun(window));
        TerminalTab* pane = window->currentTab();
        QCOMPARE(pane->workingDirectory(), QDir::cleanPath(QDir::homePath()));
        auto* notice = visibleChild<QWidget>(pane, QStringLiteral("lostFolderNotice"));
        QVERIFY(notice != nullptr);
        auto* banner = notice->findChild<faifo::Banner*>();
        QVERIFY(banner->message().contains(QStringLiteral("gone")));
        banner->action()->click();
        QVERIFY(visibleChild<QWidget>(pane, QStringLiteral("lostFolderNotice")) == nullptr);
        QTRY_VERIFY(pane->view()->hasFocus());
    }

    void usesTheDefaultProfileForADeletedOne() {
        auto& profiles = TerminalProfileStore::shared();
        const QString server = profiles.add();
        windows_->open(folder_->path(), {}, server);
        const TerminalArrangement saved = windows_->arrangement();
        QCOMPARE(store_->save(QStringLiteral("Work"), saved, false), QString());
        closeAll();
        QVERIFY(profiles.remove(server));
        QVERIFY(windows_->openGroup(store_->groups().constFirst().id));
        QCOMPARE(windows_->windows().constFirst()->currentTab()->profileId(), profiles.defaultId());
    }

    void movesWindowsOntoTheScreen() {
        TerminalWindow* window = windows_->open(folder_->path());
        TerminalArrangement saved = windows_->arrangement();
        saved.windows[0].screen = {QStringLiteral("Unplugged"), QRect(9000, 0, 3000, 2000)};
        saved.windows[0].geometry = QRect(11000, 1500, 900, 480);
        QCOMPARE(store_->save(QStringLiteral("Desk"), saved, false), QString());
        window->close();
        QVERIFY(windows_->openGroup(store_->groups().constFirst().id));
        window = windows_->windows().constFirst();
        QVERIFY(QGuiApplication::primaryScreen()->availableGeometry().contains(
            window->frameGeometry()));
    }

    void saysOnceThatItHasStarted() {
        QTRY_COMPARE(launches, 1);
        QTest::qWait(20);
        QCOMPARE(launches, 1);
    }

    // A script may call before the app's own mark, or after it.
    void finishesTheLaunchOnce() {
        auto* app = static_cast<TerminalApplication*>(qApp);
        int finished = 0;
        app->setLaunchedHandler([&finished, app] {
            ++finished;
            app->finishLaunch(); // Opening windows may let the next event in.
        });
        app->finishLaunch();
        app->finishLaunch();
        QCOMPARE(finished, 1);
    }

    void opensTheStartupGroup() {
        saveStartupGroupOfTwo();
        windows_->openAtLaunch();
        QCOMPARE(windows_->windows().size(), 2);
        closeAll();

        QCOMPARE(store_->remove(store_->startupId()), QString());
        windows_->openAtLaunch();
        QCOMPARE(windows_->windows().size(), 1);
    }

    // Finder's file or folder comes as an event, before the launch is finished.
    void opensOnlyTheFolderItWasStartedWith() {
        saveStartupGroupOfTwo();
        const QString api = makeFolder(QStringLiteral("api"));
        auto* app = static_cast<TerminalApplication*>(qApp);
        app->setOpenPathHandler([this](const QString& path) { windows_->openPath(path); });
        QFileOpenEvent event(api);
        QCoreApplication::sendEvent(app, &event);
        app->setOpenPathHandler({});
        windows_->openAtLaunch();
        QCOMPARE(windows_->windows().size(), 1);
        QCOMPARE(windows_->windows().constFirst()->currentTab()->workingDirectory(), api);
    }

    void givesEveryWindowSecureKeyboardEntry() {
        SecureKeyboardEntry secure({[] { return true; }, [] { return true; }});
        TerminalWindows windows(*store_, &secure);
        const QString item = QStringLiteral("terminalSecureKeyboardEntry");
        QVERIFY(windows.open(folder_->path())->findChild<QAction*>(item) != nullptr);
        QCOMPARE(store_->save(QStringLiteral("Work"), windows.arrangement(), false), QString());
        QVERIFY(windows.openGroup(store_->groups().constFirst().id));
        TerminalWindow* opened = windows.windows().constLast();
        QVERIFY(opened->findChild<QAction*>(item) != nullptr);
        secure.setOn(true);
        QVERIFY(opened->findChild<QAction*>(item)->isChecked());
        closeAll(); // Before the object they use.
    }

    void listsTheGroupsInTheMenu() {
        TerminalWindow* window = windows_->open(folder_->path());
        const QString menu = QStringLiteral("openGroupMenu");
        QAction* none = entry(window, menu, QStringLiteral("No Window Groups"));
        QVERIFY(none != nullptr && !none->isEnabled());
        const auto bar = window->menuBar()->actions();
        QCOMPARE(bar.at(bar.size() - 2)->text(), QStringLiteral("&Window"));
        QCOMPARE(store_->save(QStringLiteral("R&D"), windows_->arrangement(), false), QString());
        QAction* open = entry(window, menu, QStringLiteral("R&&D"));
        QVERIFY(open != nullptr);
        QCOMPARE(open->menuRole(), QAction::NoRole);
        open->trigger();
        QCOMPARE(windows_->windows().size(), 2);
    }

    void asksBeforeReplacingAGroup() {
        TerminalWindow* window = windows_->open(folder_->path());
        window->resize(900, 600);
        QCOMPARE(store_->save(QStringLiteral("Work"), windows_->arrangement(), false), QString());
        windows_->open(folder_->path());
        QAction* saveAs =
            entry(window, QStringLiteral("windowMenu"), QStringLiteral("Save Windows as Group…"));
        QVERIFY(saveAs != nullptr);
        saveAs->trigger();
        saveAs->trigger(); // It is already asking.
        const QString name = QStringLiteral("saveGroupDialog");
        QCOMPARE(window->findChildren<faifo::Dialog*>(name).size(), 1);
        auto* dialog = window->findChild<faifo::Dialog*>(name);
        auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("groupName"));
        auto* save = dialog->findChild<faifo::Button*>(QStringLiteral("saveGroup"));
        const auto saved = [this] {
            return store_->groupNamed(QStringLiteral("work"))->arrangement.windows.size();
        };
        QVERIFY(!save->isEnabled());
        field->setText(QStringLiteral("work"));
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(save->text(), QStringLiteral("Replace"));
        QTest::keyClick(field, Qt::Key_Return); // Return does not answer the question.
        QCOMPARE(saved(), 1);
        field->setText(QStringLiteral("works"));
        QCOMPARE(save->text(), QStringLiteral("Save"));
        field->setText(QStringLiteral("work"));
        save->click();
        QVERIFY(dialog->isOpen());
        QCOMPARE(saved(), 1);
        dialog->findChild<QAbstractButton*>(QStringLiteral("openGroupAtStartup"))->click();
        save->click();
        QVERIFY(!dialog->isOpen());
        QCOMPARE(saved(), 2);
        QCOMPARE(store_->groups().size(), 1);
        QCOMPARE(store_->startupId(), store_->groups().constFirst().id);
    }

    void editsTheGroups() {
        TerminalWindow* window = windows_->open(folder_->path());
        for (const auto& name : {QStringLiteral("Work"), QStringLiteral("Home")})
            QCOMPARE(store_->save(name, windows_->arrangement(), false), QString());
        const QString work = store_->groupNamed(QStringLiteral("Work"))->id;
        entry(window, QStringLiteral("windowMenu"), QStringLiteral("Edit Window Groups…"))
            ->trigger();
        WindowGroupsWindow* groups = WindowGroupsWindow::showWindow(*store_);
        QVERIFY(QTest::qWaitForWindowExposed(groups));

        auto* startup = visibleChild<faifo::Select>(groups, QStringLiteral("startupGroup"));
        startup->setCurrentIndex(startup->findData(work));
        emit startup->activated(startup->currentIndex());
        QCOMPARE(store_->startupId(), work);
        QCoreApplication::processEvents();

        visibleChild<faifo::IconButton>(groups, QStringLiteral("renameGroup"))->click();
        const QString editor = QStringLiteral("groupNewName");
        QTRY_VERIFY(visibleChild<QLineEdit>(groups, editor) != nullptr);
        auto* field = visibleChild<QLineEdit>(groups, editor);
        QCOMPARE(field->text(), QStringLiteral("Work"));
        field->setText(QStringLiteral("home"));
        QTest::keyClick(field, Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(visibleChild<QLineEdit>(groups, editor), field); // Taken: it stays open.
        field->setText(QStringLiteral("Office"));
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(store_->group(work)->name, QStringLiteral("Office"));
        QTRY_VERIFY(visibleChild<QLineEdit>(groups, editor) == nullptr);

        const auto ask = [groups] {
            visibleChild<faifo::IconButton>(groups, QStringLiteral("deleteGroup"))->click();
            return visibleChild<faifo::Dialog>(groups, {});
        };
        ask()->reject();
        QCOMPARE(store_->groups().size(), 2);
        ask()->accept();
        QCOMPARE(store_->groups().size(), 1);
        QVERIFY(store_->group(work) == nullptr);
        QVERIFY(store_->startupId().isEmpty());
        QCOMPARE(windows_->windows().size(), 1);
    }

  private:
    QString makeFolder(const QString& name) const {
        QDir(folder_->path()).mkpath(name);
        return folder_->filePath(name);
    }

    void saveStartupGroupOfTwo() {
        windows_->open(folder_->path());
        windows_->open(folder_->path());
        QCOMPARE(store_->save(QStringLiteral("Work"), windows_->arrangement(), true), QString());
        closeAll();
    }

    void closeAll() const {
        for (QWidget* window : QApplication::topLevelWidgets())
            if (qobject_cast<TerminalWindow*>(window) != nullptr)
                window->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    std::unique_ptr<QTemporaryDir> folder_;
    std::unique_ptr<WindowGroupStore> store_;
    std::unique_ptr<TerminalWindows> windows_;
};

} // namespace faifocode

int main(int argc, char* argv[]) {
    faifocode::TerminalApplication app(argc, argv);
    app.setLaunchedHandler([] { ++faifocode::launches; });
    faifocode::TerminalWindowGroupsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "TerminalWindowGroupsTest.moc"
