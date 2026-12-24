// Profiles in FaifoTerm's windows: menus, tabs that differ, the shell's exit and Settings.
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/settings/ProfileListView.h"
#include "terminal_app/settings/ProfilesWindow.h"
#include "ui/theme/ColorScheme.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoTokens.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QMenu>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

TerminalProfileStore& store() { return TerminalProfileStore::shared(); }

template <typename Change> QString addProfile(const QString& name, Change change) {
    TerminalProfile profile = store().profile(store().add());
    profile.name = name;
    change(profile);
    store().update(profile);
    return profile.id;
}

QColor background(TerminalTab* tab) {
    const QImage image = tab->view()->viewport()->grab().toImage();
    return image.pixelColor(image.width() - 4, image.height() - 4);
}

QStringList names(const QMenu* menu) {
    QStringList texts;
    for (const QAction* action : menu->actions())
        texts.append(action->text());
    return texts;
}

QAction* entry(const QMenu* menu, const QString& profileId) {
    for (QAction* action : menu->actions())
        if (action->data().toString() == profileId)
            return action;
    return nullptr;
}

template <typename Widget> Widget* named(const QWidget& parent, const QString& accessibleName) {
    for (Widget* widget : parent.findChildren<Widget*>())
        if (widget->accessibleName() == accessibleName && widget->isVisibleTo(&parent))
            return widget;
    return nullptr;
}

} // namespace

class TerminalProfileAppTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(folder_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalProfileAppTest"));
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void cleanup() {
        faifo::Appearance::instance().setZoom(1);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        QSettings().clear();
        store().reload();
    }

    void menusOpenEachProfile() {
        const QString server = addProfile(QStringLiteral("Build & run"), [this](auto& profile) {
            profile.startFolder = TerminalStartFolder::Custom;
            profile.customFolder = folder_.path();
        });
        TerminalWindow window(QDir::tempPath());
        auto* newTab = window.findChild<QMenu*>(QStringLiteral("newTabMenu"));
        auto* newWindow = window.findChild<QMenu*>(QStringLiteral("newWindowMenu"));
        QVERIFY(newTab != nullptr && newWindow != nullptr);
        QCOMPARE(names(newTab),
                 QStringList({QStringLiteral("New Tab with Default Profile (Standard)"), QString(),
                              QStringLiteral("Standard"), QStringLiteral("Build && run")}));

        const auto* tabs = window.findChild<QTabWidget*>();
        entry(newTab, server)->trigger();
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(window.currentTab()->profileId(), server);
        QCOMPARE(window.currentTab()->workingDirectory(), QDir::cleanPath(folder_.path()));
        window.findChild<QAction*>(QStringLiteral("newTabAction"))->trigger();
        QCOMPARE(window.currentTab()->profileId(), store().defaultId());
        // The Standard profile opens where the current tab is.
        QCOMPARE(window.currentTab()->workingDirectory(), QDir::cleanPath(folder_.path()));

        QSignalSpy requested(&window, &TerminalWindow::newWindowRequested);
        entry(newWindow, server)->trigger();
        QCOMPARE(requested.takeFirst(), QVariantList({QDir::cleanPath(folder_.path()), server}));

        // The menus follow the store, and the shortcut follows the default profile.
        store().move(server, 0);
        store().setDefault(server);
        QCOMPARE(
            names(newTab),
            QStringList({QStringLiteral("New Tab with Default Profile (Build && run)"), QString(),
                         QStringLiteral("Build && run"), QStringLiteral("Standard")}));
        window.findChild<QAction*>(QStringLiteral("newTabAction"))->trigger();
        QCOMPARE(window.currentTab()->profileId(), server);
    }

    void tabsWithDifferentProfilesDrawOnTheirOwn() {
        const QString red = addProfile(QStringLiteral("Red"), [](auto& profile) {
            profile.colors.insert(QStringLiteral("bg"), QStringLiteral("#401010"));
            profile.fontSizePixels = 20;
            profile.lineHeightPixels = 30;
        });
        const QString dark = addProfile(QStringLiteral("Dark"), [](auto& profile) {
            profile.colorSchemeId = QStringLiteral("builtin-dark");
        });
        TerminalWindow window(QDir::tempPath());
        window.resize(640, 400);
        window.show();
        TerminalTab* standard = window.currentTab();
        window.addTab({}, {}, red);
        TerminalTab* redTab = window.currentTab();
        window.addTab({}, {}, dark);
        TerminalTab* darkTab = window.currentTab();

        const QColor lightPage = faifo::Tokens::color(u"page-bg", faifo::Theme::Light);
        const QColor darkPage = faifo::Tokens::color(u"page-bg", faifo::Theme::Dark);
        QTRY_COMPARE(background(standard), lightPage);
        QCOMPARE(background(redTab), QColor(0x40, 0x10, 0x10));
        QCOMPARE(background(darkTab), darkPage);
        QCOMPARE(standard->view()->font().pixelSize(), 14);
        QCOMPARE(redTab->view()->font().pixelSize(), 20);

        // The built-in profile follows the app; a scheme or color of a profile's own stays.
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
        QTRY_COMPARE(background(standard), darkPage);
        QCOMPARE(background(redTab), QColor(0x40, 0x10, 0x10));
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        QTRY_COMPARE(background(standard), lightPage);
        QCOMPARE(background(darkTab), darkPage);

        // An edit reaches the tabs that use the profile, and removal moves them to the default.
        TerminalProfile edited = store().profile(red);
        edited.name = QStringLiteral("Green");
        edited.colors[QStringLiteral("bg")] = QStringLiteral("#104010");
        store().update(edited);
        QCOMPARE(background(redTab), QColor(0x10, 0x40, 0x10));
        QCOMPARE(background(standard), lightPage);
        store().remove(red);
        QCOMPARE(redTab->profileId(), store().defaultId());
        QCOMPARE(background(redTab), lightPage);
        QCOMPARE(redTab->view()->font().pixelSize(), 14);
    }

    void aRunningTabKeepsItsTextReadable() {
        // White text is lost on the light page and right on a dark one.
        const auto whiteText = [](TerminalTab* tab) {
            const QImage image = tab->view()->viewport()->grab().toImage();
            const QColor page = image.pixelColor(image.width() - 4, image.height() - 4);
            QColor furthest = page;
            const auto distance = [&page](const QColor& color) {
                return qAbs(color.lightness() - page.lightness());
            };
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (const QColor pixel = image.pixelColor(x, y);
                        distance(pixel) > distance(furthest))
                        furthest = pixel;
            return furthest;
        };
        const QString id = addProfile(QStringLiteral("White"), [](auto& profile) {
            profile.launch.command =
                QStringLiteral("printf '\\033[?25l\\033[2J\\033[H\\033[97mMMMM'; sleep 60");
            profile.fontSizePixels = 40;
            profile.lineHeightPixels = 56;
        });
        TerminalWindow window(QDir::tempPath(), {}, id);
        window.resize(640, 400);
        window.show();
        TerminalTab* tab = window.currentTab();
        const auto schemeWhite = [](const SchemeKind kind) {
            return builtinColorScheme(kind).terminal.value(QStringLiteral("ansi15"));
        };
        QTRY_VERIFY(tab->view()->visibleText().contains(QStringLiteral("MMMM")));
        QTRY_VERIFY(whiteText(tab).lightness() < 128);

        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
        QTRY_COMPARE(whiteText(tab), schemeWhite(SchemeKind::Dark));
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
        QTRY_VERIFY(whiteText(tab).lightness() < 128);

        TerminalProfile edited = store().profile(id);
        edited.colors.insert(QStringLiteral("bg"), QStringLiteral("#104010"));
        store().update(edited);
        QCOMPARE(whiteText(tab), schemeWhite(SchemeKind::Light));
        edited.colors.remove(QStringLiteral("bg"));
        store().update(edited);
        QVERIFY(whiteText(tab).lightness() < 128);
        QVERIFY(tab->isRunning());
    }

    void aRunningTabTakesItsProfilesCursor() {
        const QColor magenta(0xff, 0x00, 0xff);
        const QString id = addProfile(QStringLiteral("Bar"), [&magenta](auto& profile) {
            profile.colors.insert(QStringLiteral("cursor"), magenta.name());
            profile.cursorShape = TerminalCursorShape::Bar;
            profile.cursorBlink = false;
        });
        TerminalWindow window(QDir::tempPath());
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning() && tab->view()->hasFocus());
        // A line is drawn in the cursor's own color; a block lets the text under it show.
        const auto cursorLine = [tab, &magenta] {
            const QImage image = tab->view()->viewport()->grab().toImage();
            QRect line;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) == magenta)
                        line |= QRect(x, y, 1, 1);
            return line.size();
        };
        QVERIFY(cursorLine().isEmpty());

        window.setTabProfile(tab, id);
        QTRY_COMPARE(cursorLine(), QSize(2, 22));
        TerminalProfile edited = store().profile(id);
        edited.cursorShape = TerminalCursorShape::Underline;
        store().update(edited);
        QTRY_COMPARE(cursorLine().height(), 2);
        QVERIFY(cursorLine().width() > 2);
    }

    void aRunningTabKeepsItsShellUntilItsNextStart() {
        const QString other = addProfile(QStringLiteral("Other"), [](auto& profile) {
            profile.colors.insert(QStringLiteral("bg"), QStringLiteral("#101040"));
            profile.launch.command = QStringLiteral("echo \"[$KP_NAME]\"; exec sleep 60");
            profile.launch.environment = {QStringLiteral("KP_NAME=from-profile")};
        });
        TerminalWindow window(QDir::tempPath());
        window.show();
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning());
        QSignalSpy exited(tab, &TerminalTab::exited);

        auto* menu = window.findChild<QMenu*>(QStringLiteral("tabProfileMenu"));
        entry(menu, other)->trigger();
        QCOMPARE(tab->profileId(), other);
        QCOMPARE(background(tab), QColor(0x10, 0x10, 0x40));
        emit menu->aboutToShow();
        QVERIFY(entry(menu, other)->isChecked());
        QVERIFY(!entry(menu, store().defaultId())->isChecked());
        QTest::qWait(300);
        QVERIFY(tab->isRunning());
        QCOMPARE(exited.count(), 0);
        QVERIFY(!tab->view()->visibleText().contains(QStringLiteral("[from-profile]")));

        QVERIFY(tab->restart());
        QTRY_VERIFY2_WITH_TIMEOUT(
            tab->view()->visibleText().contains(QStringLiteral("[from-profile]")),
            qPrintable(tab->view()->visibleText()), 10000);
    }

    void aFileRunsInTheShellNotInTheProfilesCommand() {
        const QString busy = addProfile(QStringLiteral("Busy"), [](auto& profile) {
            profile.launch.command = QStringLiteral("exec cat");
        });
        store().setDefault(busy);
        const QString path = folder_.filePath(QStringLiteral("hello.sh"));
        QFile script(path);
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("echo ran-$((40 + 2))\n");
        script.close();
        TerminalWindow window(folder_.path(), path);
        window.show();
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY2_WITH_TIMEOUT(tab->view()->visibleText().contains(QStringLiteral("ran-42")),
                                  qPrintable(tab->view()->visibleText()), 10000);
    }

    void theShellsExitFollowsTheProfile_data() {
        QTest::addColumn<TerminalExitBehavior>("behavior");
        QTest::addColumn<int>("exitCode");
        QTest::addColumn<bool>("closes");
        QTest::newRow("close") << TerminalExitBehavior::Close << 1 << true;
        QTest::newRow("keep") << TerminalExitBehavior::Keep << 0 << false;
        QTest::newRow("keep on failure, success")
            << TerminalExitBehavior::KeepOnFailure << 0 << true;
        QTest::newRow("keep on failure, failure")
            << TerminalExitBehavior::KeepOnFailure << 3 << false;
    }

    void theShellsExitFollowsTheProfile() {
        QFETCH(TerminalExitBehavior, behavior);
        QFETCH(int, exitCode);
        QFETCH(bool, closes);
        const QString id = addProfile(QStringLiteral("Exit"), [&](auto& profile) {
            profile.exitBehavior = behavior;
            profile.launch.command = QStringLiteral("exit %1").arg(exitCode);
        });
        TerminalWindow window(QDir::tempPath());
        const auto* tabs = window.findChild<QTabWidget*>();
        window.addTab({}, {}, id);
        const QPointer<TerminalTab> tab = window.currentTab();
        QSignalSpy exited(tab.data(), &TerminalTab::exited);
        QTRY_COMPARE_WITH_TIMEOUT(exited.count(), 1, 10000);
        QCOMPARE(exited.first().first().toInt(), exitCode);
        QCoreApplication::processEvents();
        QCOMPARE(tab.isNull(), closes);
        QCOMPARE(tabs->count(), closes ? 1 : 2);
        if (!closes)
            QCOMPARE(tab->title(), QStringLiteral("Exited (%1)").arg(exitCode));
    }

    void closingTheLastTabClosesItsWindow() {
        const QString id = addProfile(QStringLiteral("Once"), [](auto& profile) {
            profile.exitBehavior = TerminalExitBehavior::Close;
            profile.launch.command = QStringLiteral("true");
        });
        const QPointer<TerminalWindow> window = new TerminalWindow(QDir::tempPath(), {}, id);
        window->show();
        QTRY_VERIFY_WITH_TIMEOUT(window.isNull(), 10000);
    }

    void textSizeIsKeptOverEachProfilesSize() {
        const QString large =
            addProfile(QStringLiteral("Large"), [](auto& profile) { profile.fontSizePixels = 30; });
        TerminalWindow window(QDir::tempPath());
        TerminalTab* standard = window.currentTab();
        window.addTab({}, {}, large);
        QAction* bigger = nullptr;
        QAction* actual = nullptr;
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Bigger Text"))
                bigger = action;
            else if (action->text() == QStringLiteral("Actual Size"))
                actual = action;
        }
        QVERIFY(bigger != nullptr && actual != nullptr);
        bigger->trigger();
        bigger->trigger();
        QCOMPARE(window.currentTab()->view()->font().pixelSize(), 32);
        QCOMPARE(standard->view()->font().pixelSize(), 16);
        actual->trigger();
        QCOMPARE(window.currentTab()->view()->font().pixelSize(), 30);
        QCOMPARE(standard->view()->font().pixelSize(), 14);
    }

    void settingsManageTheProfiles() {
        ProfilesWindow settings;
        settings.show();
        auto* list = settings.findChild<ProfileListView*>();
        QCOMPARE(list->count(), 1);
        auto* remove = named<faifo::IconButton>(settings, QStringLiteral("Delete profile"));
        QVERIFY(!remove->isEnabled()); // The last profile stays.

        named<faifo::IconButton>(settings, QStringLiteral("New profile"))->click();
        const QString added = list->currentId();
        QCOMPARE(store().indexOf(added), 1);
        auto* name = named<faifo::TextField>(settings, QStringLiteral("Name"));
        QCOMPARE(name->text(), QStringLiteral("New profile"));
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, QStringLiteral("Server"));
        QTest::keyClick(name, Qt::Key_Return);
        QCOMPARE(store().profile(added).name, QStringLiteral("Server"));
        QCOMPARE(list->currentItem()->text(), QStringLiteral("Server"));
        // A profile keeps its name when the field is cleared.
        name->clear();
        QTest::keyClick(name, Qt::Key_Return);
        QCOMPARE(store().profile(added).name, QStringLiteral("Server"));
        QCOMPARE(name->text(), QStringLiteral("Server"));

        named<faifo::IconButton>(settings, QStringLiteral("Duplicate profile"))->click();
        const QString copy = list->currentId();
        QCOMPARE(store().profile(copy).name, QStringLiteral("Server copy"));
        QCOMPARE(store().indexOf(copy), 2);
        named<faifo::IconButton>(settings, QStringLiteral("Move up"))->click();
        QCOMPARE(store().indexOf(copy), 1);
        QCOMPARE(list->currentId(), copy);
        // Dropping a row moves it in the model; the order is saved after the drop.
        QVERIFY(list->model()->moveRow({}, 1, {}, 0));
        QTRY_COMPARE(store().indexOf(copy), 0);
        QCOMPARE(list->currentId(), copy);

        remove->click();
        auto* dialog = settings.findChild<faifo::Dialog*>();
        QVERIFY(dialog != nullptr);
        dialog->accept();
        QCOMPARE(store().indexOf(copy), -1);
        QCOMPARE(store().profiles().size(), 2);
        QCOMPARE(list->currentId(), store().profiles().constFirst().id);
    }

    void settingsFitTheFormAtEachWidthAndZoom() {
        ProfilesWindow settings;
        settings.show();
        const auto stackedAndFits = [&settings]() -> std::pair<bool, bool> {
            QCoreApplication::processEvents();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            const auto* scroll =
                settings.findChild<QScrollArea*>(QStringLiteral("profileFormScroll"));
            return {scroll->widget()->findChild<faifo::FieldRow*>()->isStacked(),
                    scroll->horizontalScrollBar()->maximum() == 0};
        };
        settings.resize(1100, 600);
        QTRY_COMPARE(stackedAndFits(), std::pair(false, true));
        // Less than the screen, so the minimum is the form's own.
        QVERIFY(settings.minimumWidth() < settings.screen()->availableSize().width());
        settings.resize(settings.minimumSize());
        QTRY_COMPARE(stackedAndFits(), std::pair(true, true));
        // The window's content is made again for the zoom and keeps the window's size.
        settings.resize(1100, 600);
        faifo::Appearance::instance().setZoom(1.5);
        QTRY_COMPARE(stackedAndFits(), std::pair(true, true));
        faifo::Appearance::instance().setZoom(0.75);
        QTRY_COMPARE(stackedAndFits(), std::pair(false, true));
        QCOMPARE(settings.width(), 1100);
    }

    void settingsApplyAsTheyAreMade() {
        const QString id = addProfile(QStringLiteral("Edited"), [](auto&) {});
        TerminalWindow window(QDir::tempPath(), {}, id);
        ProfilesWindow settings;
        settings.select(id);
        settings.show();
        auto* size = named<QComboBox>(settings, QStringLiteral("Font size"));
        size->setCurrentIndex(size->findData(24));
        QCOMPARE(window.currentTab()->view()->font().pixelSize(), 24);
        QVERIFY(store().profile(id).lineHeightPixels >= 24);

        // Half a line is neither saved nor taken away from the person typing it.
        auto* environment = named<faifo::TextArea>(settings, QStringLiteral("Environment"));
        environment->setText(QStringLiteral("PORT"));
        QVERIFY(store().profile(id).launch.environment.isEmpty());
        QCOMPARE(environment->text(), QStringLiteral("PORT"));
        environment->setText(QStringLiteral("PORT=8080\nDEB"));
        QCOMPARE(store().profile(id).launch.environment, QStringList{QStringLiteral("PORT=8080")});
        QCOMPARE(environment->text(), QStringLiteral("PORT=8080\nDEB"));

        // A field still being edited is saved when the window closes or the zoom changes.
        auto* command = named<faifo::TextField>(settings, QStringLiteral("Shell or command"));
        command->setText(QStringLiteral("top"));
        faifo::Appearance::instance().setZoom(1.25);
        QCOMPARE(store().profile(id).launch.command, QStringLiteral("top"));
        QCOMPARE(settings.findChildren<ProfileListView*>().constLast()->currentId(), id);
        // The layout shows the rebuilt content from the event loop.
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        command = named<faifo::TextField>(settings, QStringLiteral("Shell or command"));
        QCOMPARE(command->text(), QStringLiteral("top"));
        command->setText(QStringLiteral("htop"));
        settings.close();
        QCOMPARE(store().profile(id).launch.command, QStringLiteral("htop"));
    }

  private:
    QTemporaryDir folder_;
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalProfileAppTest)
#include "TerminalProfileAppTest.moc"
