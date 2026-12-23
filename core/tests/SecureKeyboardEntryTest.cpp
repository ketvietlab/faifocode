#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/panes/TerminalPaneArea.h"
#include "terminal_app/settings/ProfilesWindow.h"

#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPointer>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

namespace faifocode {

namespace {

// Counts like macOS does, without putting the machine running the test in secure input.
struct FakeSystem final {
    int enables{0};
    int disables{0};
    int highest{0};
    int lowest{0};
    bool refuseEnable{false};
    bool refuseDisable{false};

    [[nodiscard]] int depth() const { return enables - disables; }

    [[nodiscard]] SecureEventInput calls() {
        return {[this] {
                    if (refuseEnable) {
                        return false;
                    }
                    ++enables;
                    highest = qMax(highest, depth());
                    return true;
                },
                [this] {
                    if (refuseDisable) {
                        return false;
                    }
                    ++disables;
                    lowest = qMin(lowest, depth());
                    return true;
                }};
    }
};

QAction* secureAction(const TerminalWindow& window) {
    return window.findChild<QAction*>(QStringLiteral("terminalSecureKeyboardEntry"));
}

QWidget* secureIndicator(const TerminalWindow& window) {
    return window.findChild<QWidget*>(QStringLiteral("terminalSecureIndicator"));
}

bool trigger(const TerminalWindow& window, const QString& text) {
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->text() == text) {
            action->trigger();
            return true;
        }
    }
    return false;
}

bool activate(QWidget& window) {
    window.show();
    window.activateWindow();
    return QTest::qWaitForWindowActive(&window);
}

} // namespace

class SecureKeyboardEntryTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void cleanup();
    void holdsOnlyWhileOnAndActive();
    void staysBalancedThroughAnySequence();
    void releasesOnShutDownAndDestruction();
    void retriesARefusedCall();
    void remembersTheChoice();
    void followsTheActiveTerminalWindow();
    void settingsWindowDoesNotHoldIt();
    void panesOfOneWindowShareIt();
    void indicatorSitsBesideShowAllPanes();
    void everyWindowShowsTheSameState();
    void saysWhenTheSystemRefuses();
    void hidesEverythingWithoutSystemSupport();
    void helpNamesTheToolsThatStopWorking();
};

void SecureKeyboardEntryTest::initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
    QCoreApplication::setApplicationName(QStringLiteral("SecureKeyboardEntryTest"));
    QSettings().clear();
    // Closing a test's last window must not quit the application.
    QGuiApplication::setQuitOnLastWindowClosed(false);
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifo::Style::install(*qApp);
}

void SecureKeyboardEntryTest::cleanup() { QSettings().clear(); }

void SecureKeyboardEntryTest::holdsOnlyWhileOnAndActive() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    QVERIFY(!entry.isOn());

    entry.setTerminalActive(true);
    QCOMPARE(system.enables, 0);
    entry.setOn(true);
    QCOMPARE(system.depth(), 1);
    // Moving between terminal windows reports "active" again.
    entry.setTerminalActive(true);
    entry.setOn(true);
    QCOMPARE(system.enables, 1);

    entry.setTerminalActive(false);
    QCOMPARE(system.depth(), 0);
    entry.setTerminalActive(false);
    QCOMPARE(system.disables, 1);

    entry.setTerminalActive(true);
    QCOMPARE(system.depth(), 1);
    entry.setOn(false);
    QCOMPARE(system.depth(), 0);
    entry.setTerminalActive(false);
    QCOMPARE(system.enables, 2);
    QCOMPARE(system.disables, 2);
}

void SecureKeyboardEntryTest::staysBalancedThroughAnySequence() {
    QRandomGenerator random(615);
    for (int run = 0; run < 200; ++run) {
        FakeSystem system;
        QSettings().clear();
        {
            SecureKeyboardEntry entry(system.calls());
            bool on = false;
            bool active = false;
            for (int step = 0; step < 50; ++step) {
                if (random.bounded(2) == 0) {
                    on = random.bounded(2) == 0;
                    entry.setOn(on);
                } else {
                    active = random.bounded(2) == 0;
                    entry.setTerminalActive(active);
                }
                QCOMPARE(system.depth(), on && active ? 1 : 0);
            }
        }
        QCOMPARE(system.depth(), 0);
        QVERIFY(system.highest <= 1);
        QCOMPARE(system.lowest, 0);
    }
}

void SecureKeyboardEntryTest::releasesOnShutDownAndDestruction() {
    FakeSystem system;
    {
        SecureKeyboardEntry entry(system.calls());
        entry.setOn(true);
        entry.setTerminalActive(true);
        QCOMPARE(system.depth(), 1);
        entry.shutDown();
        QCOMPARE(system.depth(), 0);
        // A late activation while the application is quitting takes nothing.
        entry.setTerminalActive(false);
        entry.setTerminalActive(true);
        QCOMPARE(system.enables, 1);
    }
    QCOMPARE(system.disables, 1);

    {
        SecureKeyboardEntry entry(system.calls());
        entry.setTerminalActive(true);
        QCOMPARE(system.depth(), 1);
    }
    QCOMPARE(system.depth(), 0);
}

void SecureKeyboardEntryTest::retriesARefusedCall() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    QSignalSpy changed(&entry, &SecureKeyboardEntry::changed);

    system.refuseEnable = true;
    entry.setOn(true);
    entry.setTerminalActive(true);
    QVERIFY(entry.hasFailed());
    QCOMPARE(changed.count(), 2);
    // Nothing was taken, so nothing may be given back.
    entry.setTerminalActive(false);
    QCOMPARE(system.disables, 0);

    system.refuseEnable = false;
    entry.setTerminalActive(true);
    QVERIFY(!entry.hasFailed());
    QCOMPARE(system.depth(), 1);

    // A refused release is still owed, and the next change pays it.
    system.refuseDisable = true;
    entry.setTerminalActive(false);
    QCOMPARE(system.depth(), 1);
    entry.setTerminalActive(true);
    QCOMPARE(system.enables, 1);
    system.refuseDisable = false;
    entry.setTerminalActive(false);
    QCOMPARE(system.depth(), 0);
}

void SecureKeyboardEntryTest::remembersTheChoice() {
    FakeSystem system;
    {
        SecureKeyboardEntry entry(system.calls());
        entry.setOn(true);
    }
    QVERIFY(QSettings().value(QStringLiteral("terminal/secureKeyboardEntry")).toBool());
    {
        SecureKeyboardEntry entry(system.calls());
        QVERIFY(entry.isOn());
        QCOMPARE(system.enables, 0);
        entry.setOn(false);
    }
    SecureKeyboardEntry entry(system.calls());
    QVERIFY(!entry.isOn());
}

void SecureKeyboardEntryTest::followsTheActiveTerminalWindow() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    entry.setOn(true);
    followTerminalWindows(entry);
    QCOMPARE(system.depth(), 0);

    TerminalWindow first(QDir::tempPath(), {}, {}, &entry);
    TerminalWindow second(QDir::tempPath(), {}, {}, &entry);
    first.setAttribute(Qt::WA_DeleteOnClose, false);
    second.setAttribute(Qt::WA_DeleteOnClose, false);
    QVERIFY(activate(first));
    QCOMPARE(system.depth(), 1);
    QVERIFY(activate(second));
    QCOMPARE(system.depth(), 1);

    // Any other window of the app, such as a file dialog, is not the terminal.
    QWidget other;
    QVERIFY(activate(other));
    QCOMPARE(system.depth(), 0);
    QVERIFY(activate(first));
    QCOMPARE(system.depth(), 1);

    // Hiding releases at once, even where the platform leaves the focus on the hidden window.
    other.close();
    second.close();
    first.hide();
    QCOMPARE(system.depth(), 0);
    QVERIFY(activate(first));
    QCOMPARE(system.depth(), 1);

    // Quitting releases although the window still looks active.
    QVERIFY(QMetaObject::invokeMethod(qApp, "aboutToQuit"));
    QCOMPARE(system.depth(), 0);
    first.close();
    QVERIFY(system.highest <= 1);
    QCOMPARE(system.lowest, 0);
}

void SecureKeyboardEntryTest::settingsWindowDoesNotHoldIt() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    entry.setOn(true);
    followTerminalWindows(entry);
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto openSettings = [&window]() -> QPointer<ProfilesWindow> {
        window.findChild<QAction*>(QStringLiteral("settingsAction"))->trigger();
        for (QWidget* top : QApplication::topLevelWidgets()) {
            auto* settings = qobject_cast<ProfilesWindow*>(top);
            if (settings != nullptr && QTest::qWaitForWindowActive(settings)) {
                return settings;
            }
        }
        return {};
    };
    QVERIFY(activate(window));
    QCOMPARE(system.depth(), 1);

    const QPointer<ProfilesWindow> settings = openSettings();
    QVERIFY(settings);
    QVERIFY(window.isVisible());
    QCOMPARE(system.depth(), 0);

    // macOS keeps the terminal window's menus while Settings is active, so the choice can change
    // there. It takes nothing until a terminal window is active again.
    secureAction(window)->trigger();
    QVERIFY(!entry.isOn());
    secureAction(window)->trigger();
    QVERIFY(entry.isOn());
    QCOMPARE(system.enables, 1);
    QVERIFY(activate(window));
    QCOMPARE(system.depth(), 1);

    // Closing the terminal window behind Settings owes nothing either.
    QCOMPARE(openSettings(), settings);
    QCOMPARE(system.depth(), 0);
    window.close();
    QCOMPARE(system.depth(), 0);
    settings->close();
    QTRY_VERIFY(settings.isNull());
    QCOMPARE(system.enables, 2);
    QCOMPARE(system.disables, 2);
    QVERIFY(system.highest <= 1);
    QCOMPARE(system.lowest, 0);
}

void SecureKeyboardEntryTest::panesOfOneWindowShareIt() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    entry.setOn(true);
    followTerminalWindows(entry);
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    QVERIFY(activate(window));
    QCOMPARE(system.depth(), 1);

    // Nothing inside the window may release it and take it again: a key typed in between would
    // be readable. So the calls are counted, not only their balance.
    const auto untouched = [&system] {
        QCoreApplication::processEvents();
        return system.enables == 1 && system.disables == 0;
    };
    const TerminalTab* left = window.currentTab();
    QVERIFY(trigger(window, QStringLiteral("Split Right")));
    const TerminalTab* right = window.currentTab();
    QVERIFY(right != left);
    QVERIFY(untouched());
    QVERIFY(trigger(window, QStringLiteral("Split Down")));
    QCOMPARE(window.currentPanes()->panes().size(), 3);
    QVERIFY(untouched());
    QVERIFY(trigger(window, QStringLiteral("Left")));
    QCOMPARE(window.currentTab(), left);
    QVERIFY(untouched());
    QVERIFY(trigger(window, QStringLiteral("Zoom Pane")));
    QVERIFY(window.currentPanes()->isZoomed());
    QVERIFY(untouched());
    QVERIFY(trigger(window, QStringLiteral("Zoom Pane")));
    QVERIFY(!window.currentPanes()->isZoomed());
    QVERIFY(untouched());
    QVERIFY(trigger(window, QStringLiteral("Close Pane")));
    QCOMPARE(window.currentPanes()->panes().size(), 2);
    QVERIFY(untouched());

    // A split window lets go like any other: to another window, on hide and on close.
    QWidget other;
    QVERIFY(activate(other));
    QCOMPARE(system.depth(), 0);
    // Panes that come and go meanwhile take nothing. The menu's Close Pane would close `other`.
    QVERIFY(trigger(window, QStringLiteral("Split Down")));
    QCOMPARE(window.currentPanes()->panes().size(), 3);
    QVERIFY(window.currentPanes()->closePane(window.currentTab()));
    QCOMPARE(window.currentPanes()->panes().size(), 2);
    QCoreApplication::processEvents();
    QCOMPARE(system.enables, 1);
    QVERIFY(activate(window));
    QCOMPARE(system.depth(), 1);
    other.close();
    window.hide();
    QCOMPARE(system.depth(), 0);
    QVERIFY(activate(window));
    QCOMPARE(system.depth(), 1);

    QVERIFY(trigger(window, QStringLiteral("Close Pane")));
    QCOMPARE(window.currentPanes()->panes().size(), 1);
    QCoreApplication::processEvents();
    QCOMPARE(system.depth(), 1);
    // The last pane closes its tab, and the last tab its window.
    QVERIFY(trigger(window, QStringLiteral("Close Pane")));
    QVERIFY(!window.isVisible());
    QCOMPARE(system.depth(), 0);
    QCOMPARE(system.enables, 3);
    QVERIFY(system.highest <= 1);
    QCOMPARE(system.lowest, 0);
}

void SecureKeyboardEntryTest::indicatorSitsBesideShowAllPanes() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    entry.setOn(true);
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    QVERIFY(activate(window));
    QVERIFY(trigger(window, QStringLiteral("Split Right")));
    QVERIFY(trigger(window, QStringLiteral("Zoom Pane")));
    window.resize(window.minimumSize());
    const auto* showAll = window.findChild<QWidget*>(QStringLiteral("showAllPanesButton"));
    const QWidget* indicator = secureIndicator(window);
    QVERIFY(showAll != nullptr && showAll->isVisible() && indicator->isVisible());
    // Both keep their full label, one after the other, inside the tab strip's actions.
    QTRY_COMPARE(showAll->width(), showAll->sizeHint().width());
    QTRY_COMPARE(indicator->width(), indicator->sizeHint().width());
    QTRY_VERIFY(showAll->geometry().right() < indicator->geometry().left());
    const QWidget* actions = indicator->parentWidget();
    QCOMPARE(showAll->parentWidget(), actions);
    QVERIFY(actions->rect().contains(showAll->geometry() | indicator->geometry()));
    QVERIFY(window.rect().contains(QRect(actions->mapTo(&window, QPoint()), actions->size())));

    // The lock stays where it is when the button beside it goes.
    const int lock = indicator->mapTo(&window, QPoint()).x();
    QVERIFY(trigger(window, QStringLiteral("Zoom Pane")));
    QVERIFY(!showAll->isVisible());
    QTRY_COMPARE(indicator->mapTo(&window, QPoint()).x(), lock);
}

void SecureKeyboardEntryTest::everyWindowShowsTheSameState() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    TerminalWindow first(QDir::tempPath(), {}, {}, &entry);
    TerminalWindow second(QDir::tempPath(), {}, {}, &entry);
    first.show();
    second.show();
    QVERIFY(secureAction(first) && secureAction(second));
    QCOMPARE(secureAction(first)->menuRole(), QAction::ApplicationSpecificRole);
    QVERIFY(secureIndicator(first) && secureIndicator(second));
    QVERIFY(!secureIndicator(first)->isVisible());

    secureAction(first)->trigger();
    QVERIFY(entry.isOn());
    for (const TerminalWindow* window : {&first, &second}) {
        QVERIFY(secureAction(*window)->isChecked());
        QWidget* indicator = secureIndicator(*window);
        QVERIFY(indicator->isVisible());
        // The tab strip makes room for it instead of clipping it.
        QTRY_COMPARE(indicator->width(), indicator->sizeHint().width());
        const QWidget* actions = indicator->parentWidget();
        QTRY_VERIFY(actions->width() >= actions->sizeHint().width());
    }

    secureAction(second)->trigger();
    QVERIFY(!entry.isOn());
    QVERIFY(!secureAction(first)->isChecked());
    QVERIFY(!secureIndicator(first)->isVisible());
}

void SecureKeyboardEntryTest::saysWhenTheSystemRefuses() {
    FakeSystem system;
    system.refuseEnable = true;
    SecureKeyboardEntry entry(system.calls());
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    entry.setOn(true);
    QVERIFY(secureIndicator(window)->isVisibleTo(&window));
    entry.setTerminalActive(true);
    QVERIFY(!secureIndicator(window)->isVisibleTo(&window));
    QVERIFY(secureAction(window)->isChecked());
}

void SecureKeyboardEntryTest::hidesEverythingWithoutSystemSupport() {
    // The shape of a Linux build: no system call, so main.cpp creates no entry.
    TerminalWindow window(QDir::tempPath());
    QVERIFY(secureAction(window) == nullptr);
    QVERIFY(secureIndicator(window) == nullptr);
    for (const QAction* action : window.findChildren<QAction*>()) {
        QVERIFY(!action->text().contains(QStringLiteral("Secure")));
    }
#ifdef Q_OS_MACOS
    QVERIFY(SecureEventInput::forThisSystem().has_value());
#else
    QVERIFY(!SecureEventInput::forThisSystem().has_value());
#endif
}

void SecureKeyboardEntryTest::helpNamesTheToolsThatStopWorking() {
    FakeSystem system;
    SecureKeyboardEntry entry(system.calls());
    entry.setOn(true);
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    window.show();
    const auto helpFrom = [&window](const auto& open) {
        QString body;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<faifo::Dialog*>();
            if (dialog == nullptr) {
                return;
            }
            if (auto* label = qobject_cast<QLabel*>(dialog->body())) {
                body = label->text();
            }
            QTest::keyClick(dialog, Qt::Key_Escape);
        });
        open();
        return body;
    };
    auto* help = window.findChild<QAction*>(QStringLiteral("terminalSecureKeyboardEntryHelp"));
    QVERIFY(help != nullptr);
    const QString fromMenu = helpFrom([help] { help->trigger(); });
    QVERIFY2(fromMenu.contains(QStringLiteral("Screen-control and text-expansion tools cannot "
                                              "type into the terminal")),
             qPrintable(fromMenu));
    auto* indicator = qobject_cast<QAbstractButton*>(secureIndicator(window));
    QVERIFY(indicator != nullptr);
    QCOMPARE(helpFrom([indicator] { indicator->click(); }), fromMenu);
}

} // namespace faifocode

QTEST_MAIN(faifocode::SecureKeyboardEntryTest)

#include "SecureKeyboardEntryTest.moc"
