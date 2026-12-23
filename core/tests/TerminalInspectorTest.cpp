// The Inspector of a FaifoTerm window: titles, the processes of the tab's terminal, when they are
// read, and what a signal is allowed to reach.
#include "terminal_app/inspector/TerminalInspector.h"
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/inspector/ProcessListView.h"
#include "terminal_app/inspector/TerminalProcesses.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <cerrno>
#include <csignal>

Q_DECLARE_METATYPE(faifocode::TerminalProcess)

namespace faifocode {
namespace {

class FakeSystem final : public TerminalProcessSystem {
  public:
    QList<TerminalProcess> onTerminal(const QString& device) override {
        reads.append(device);
        sinceStart.append(clock.elapsed());
        return processes;
    }
    int sendSignal(const qint64 pid, const int signal) override {
        sent.append({pid, signal});
        return refusal;
    }

    FakeSystem() { clock.start(); }
    QElapsedTimer clock;
    QList<TerminalProcess> processes{{.pid = 501,
                                      .startedMicroseconds = 10,
                                      .name = QStringLiteral("zsh"),
                                      .sessionLeader = true},
                                     {.pid = 502,
                                      .startedMicroseconds = 20,
                                      .name = QStringLiteral("node"),
                                      .foreground = true}};
    QStringList reads;
    QList<qint64> sinceStart;
    QList<std::pair<qint64, int>> sent;
    int refusal{0};
};

template <typename Widget> Widget* named(const QWidget& parent, const char* name) {
    return parent.findChild<Widget*>(QString::fromLatin1(name));
}

faifo::Checkbox* part(const QWidget& inspector, const QString& label) {
    for (auto* box : inspector.findChildren<faifo::Checkbox*>())
        if (box->text() == label)
            return box;
    return nullptr;
}

QLabel* value(const QWidget& inspector, const QString& label) {
    for (auto* candidate : inspector.findChildren<QLabel*>())
        if (candidate->accessibleName() == label)
            return candidate;
    return nullptr;
}

void type(faifo::TextField* field, const QString& text) {
    field->setText(text);
    emit field->textEdited(text);
}

// What the shell prints when it starts a command.
void feed(TerminalTab* tab, const QByteArray& output) {
    const_cast<TerminalSession&>(tab->session()).feedOutput(output);
}
constexpr auto npmStarts = "\x1b]133;A\x07$ \x1b]133;B\x07npm run dev\r\n"
                           "\x1b]133;C;cmdline_url=npm%20run%20dev\x07";
constexpr auto commandEnds = "\x1b]133;D;0\x07";

void answer(const QWidget& inspector, const QString& button) {
    auto* dialog = inspector.findChild<faifo::Dialog*>();
    QVERIFY(dialog != nullptr);
    for (auto* candidate : dialog->findChildren<faifo::Button*>()) {
        if (candidate->text() == button) {
            candidate->click();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return;
        }
    }
    QFAIL("The dialog has no such button.");
}

} // namespace

class TerminalInspectorTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
        QCoreApplication::setApplicationName(QStringLiteral("TerminalInspectorTest"));
        QSettings().clear();
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
        faifo::Style::install(*qApp);
    }

    void cleanup() {
        faifo::Appearance::instance().setZoom(1);
        QSettings().clear();
        TerminalProfileStore::shared().reload();
    }

    void aCustomTitleSurvivesTheProgramsOwn() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning());
        const auto* tabs = window.findChild<QTabWidget*>();
        auto* title = named<faifo::TextField>(inspector, "inspectorTabTitle");
        const auto setByProgram = [tab](const QByteArray& text) {
            feed(tab, "\x1b]0;" + text + "\x07");
        };

        setByProgram("first");
        QTRY_COMPARE(tabs->tabText(0), QStringLiteral("first"));
        QCOMPARE(title->placeholderText(), QStringLiteral("first"));
        type(title, QStringLiteral("API server"));
        QCOMPARE(tabs->tabText(0), QStringLiteral("API server"));
        QCOMPARE(window.windowTitle(), QStringLiteral("API server — FaifoTerm"));
        QSignalSpy changed(tab->view(), &TerminalView::titleChanged);
        setByProgram("second");
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(tabs->tabText(0), QStringLiteral("API server"));

        auto* windowTitle = named<faifo::TextField>(inspector, "inspectorWindowTitle");
        type(windowTitle, QStringLiteral("Work"));
        QCOMPARE(window.windowTitle(), QStringLiteral("Work"));
        type(windowTitle, {});
        QCOMPARE(window.windowTitle(), QStringLiteral("API server — FaifoTerm"));

        type(title, {});
        QCOMPARE(tabs->tabText(0), QStringLiteral("second"));
    }

    void choosesWhatTheTitleShows() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(tab->isRunning());
        feed(tab, npmStarts);
        QCOMPARE(tab->session().commands().size(), 1);
        QVERIFY(!part(inspector, QStringLiteral("Active process"))->isChecked());
        part(inspector, QStringLiteral("Program's title"))->setChecked(false);
        part(inspector, QStringLiteral("Active process"))->setChecked(true);
        QCOMPARE(tab->title(), QStringLiteral("npm"));
        part(inspector, QStringLiteral("Arguments"))->setChecked(true);
        QCOMPARE(tab->title(), QStringLiteral("npm run dev"));
        feed(tab, commandEnds);
        QCOMPARE(tab->title(), QFileInfo(tab->workingDirectory()).fileName());
        feed(tab, npmStarts);
        QCOMPARE(tab->title(), QStringLiteral("npm run dev"));
        feed(tab, commandEnds);
        // The folder follows the shell.
        feed(tab, "\x1b]7;file:///usr/share\x07");
        QCOMPARE(tab->title(), QStringLiteral("share"));

        part(inspector, QStringLiteral("Dimensions"))->setChecked(true);
        const QString before = tab->title();
        window.resize(window.width() + 200, window.height());
        QTRY_VERIFY(tab->title() != before);
    }

    void followsTheCurrentTab() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        auto* title = named<faifo::TextField>(inspector, "inspectorTabTitle");
        type(title, QStringLiteral("One"));
        window.addTab(QDir::tempPath());
        QVERIFY(title->text().isEmpty());
        type(title, QStringLiteral("Two"));
        auto* tabs = window.findChild<QTabWidget*>();
        tabs->setCurrentIndex(0);
        QCOMPARE(title->text(), QStringLiteral("One"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Two"));
    }

    // The title is the tab's; the processes and the information are the focused pane's.
    void followsTheFocusedPane() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        TerminalTab* first = window.currentTab();
        QTRY_VERIFY(!first->session().terminalDevice().isEmpty());
        auto* title = named<faifo::TextField>(inspector, "inspectorTabTitle");
        const auto* tabs = window.findChild<QTabWidget*>();
        const auto* device = value(inspector, QStringLiteral("TTY"));
        type(title, QStringLiteral("API server"));

        TerminalTab* second = window.currentPanes()->split(Qt::Horizontal);
        QVERIFY(second != nullptr);
        QCOMPARE(window.currentTab(), second);
        QTRY_VERIFY(!second->session().terminalDevice().isEmpty());
        QVERIFY(first->session().terminalDevice() != second->session().terminalDevice());
        QTRY_COMPARE(device->text(), second->session().terminalDevice());
        QTRY_COMPARE(system.reads.constLast(), second->session().terminalDevice());
        QCOMPARE(tabs->tabText(0), QStringLiteral("API server"));
        QCOMPARE(title->text(), QStringLiteral("API server"));

        // Renamed from one pane, the tab keeps the name in the other and after one closes.
        type(title, QStringLiteral("Web"));
        feed(second, "\x1b]0;by a program\x07");
        window.currentPanes()->focusPane(first);
        QCOMPARE(device->text(), first->session().terminalDevice());
        QTRY_COMPARE(system.reads.constLast(), first->session().terminalDevice());
        QCOMPARE(tabs->tabText(0), QStringLiteral("Web"));
        QVERIFY(window.currentPanes()->closePane(first));
        QCOMPARE(window.currentTab(), second);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Web"));
        QCOMPARE(device->text(), second->session().terminalDevice());
        type(title, {});
        QCOMPARE(tabs->tabText(0), QStringLiteral("by a program"));
    }

    // Going back and forth never reads more often, and never shows another pane's processes.
    void changingPanesKeepsTheReadLimit() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        TerminalTab* first = window.currentTab();
        TerminalTab* second = window.currentPanes()->split(Qt::Horizontal);
        QVERIFY(second != nullptr);
        QTRY_VERIFY(!first->session().terminalDevice().isEmpty() &&
                    !second->session().terminalDevice().isEmpty());
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        const auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        QTRY_COMPARE(list->count(), 2);

        for (int change = 0; change < 25; ++change) {
            window.currentPanes()->focusPane(change % 2 == 0 ? first : second);
            QCOMPARE(list->count(), 0);
            QTest::qWait(100);
        }
        QCOMPARE(window.currentTab(), first);
        QTRY_COMPARE(system.reads.constLast(), first->session().terminalDevice());
        QTRY_COMPARE(list->count(), 2);
        QVERIFY(system.reads.size() >= 3); // Changing panes does not put the reads off either.
        for (qsizetype index = 1; index < system.sinceStart.size(); ++index)
            QVERIFY(system.sinceStart.at(index) - system.sinceStart.at(index - 1) >=
                    999); // Both are rounded down.
    }

    void showsAProcessNameAsPlainText() {
        ProcessListView list;
        const QString name = QStringLiteral("no\u001bde\u202e\ntxt");
        list.setProcesses({{.pid = 502, .startedMicroseconds = 20, .name = name}});
        const QString shown = list.item(0)->text();
        for (const QChar character : {QChar(0x1b), QChar(0x202e), QChar(u'\n')}) {
            QVERIFY(!shown.contains(character));
            QVERIFY(!list.item(0)->data(Qt::AccessibleTextRole).toString().contains(character));
        }
        // What a signal is checked against stays the real name.
        list.setCurrentRow(0);
        QCOMPARE(list.selected().name, name);
    }

    void aDeselectedProcessCannotBeSignalled() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        QTRY_COMPARE(list->count(), 2);
        const auto* kill = named<faifo::Button>(inspector, "inspectorKill");
        const QPoint second = list->visualItemRect(list->item(1)).center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, second);
        QCOMPARE(list->selected().pid, 502);
        QVERIFY(kill->isEnabled());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ControlModifier, second);
        QCOMPARE(list->currentRow(), 1);
        QCOMPARE(list->selected().pid, 0);
        QVERIFY(!kill->isEnabled());
    }

    // A pane closed under its question leaves nothing to signal.
    void sendsNothingToAClosedPane() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        TerminalTab* asked = window.currentPanes()->split(Qt::Horizontal);
        QVERIFY(asked != nullptr);
        auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        QTRY_COMPARE(list->count(), 2);
        list->setCurrentRow(1);
        named<faifo::Button>(inspector, "inspectorKill")->click();
        QVERIFY(window.currentPanes()->closePane(asked));
        answer(inspector, QStringLiteral("Kill"));
        QVERIFY(system.sent.isEmpty());
    }

    void readsProcessesOnlyWhileItIsShown() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        QTRY_VERIFY(!window.currentTab()->session().terminalDevice().isEmpty());
        // The parts that name the running command read the shell's report, not the system.
        window.currentPanes()->setTitleSettings(
            {.customTitle = {},
             .parts = TerminalTitlePart::ActiveProcess | TerminalTitlePart::Arguments});
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        QTest::qWait(1200);
        QCOMPARE(system.reads.size(), 0);

        inspector.show();
        QTRY_COMPARE_WITH_TIMEOUT(system.reads.size(), 3, 5000);
        for (qsizetype index = 1; index < system.sinceStart.size(); ++index)
            QVERIFY(system.sinceStart.at(index) - system.sinceStart.at(index - 1) >=
                    999); // Both are rounded down.
        QCOMPARE(system.reads.constFirst(), window.currentTab()->session().terminalDevice());
        QCOMPARE(named<ProcessListView>(inspector, "inspectorProcesses")->count(), 2);

        // Opening it again at once does not read the same tab again within the second.
        inspector.close();
        inspector.show();
        QTest::qWait(300);
        QCOMPARE(system.reads.size(), 3);

        inspector.close();
        feed(window.currentTab(), npmStarts);
        QCOMPARE(window.currentTab()->title(), QStringLiteral("npm run dev"));
        QTest::qWait(2300);
        QCOMPARE(system.reads.size(), 3);
        for (const QTimer* timer : inspector.findChildren<QTimer*>())
            QVERIFY(!timer->isActive());
    }

    void saysWhenThereIsNoProcessList() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        const auto* none = named<QLabel>(inspector, "inspectorNoProcesses");
        QTRY_COMPARE(list->count(), 2);
        QVERIFY(none->isHidden());
        list->setCurrentRow(1);

        window.currentTab()->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!none->isHidden() && list->count() == 0, 3000);
        QVERIFY(list->isHidden());
        QVERIFY(!named<faifo::Button>(inspector, "inspectorKill")->isEnabled());
        QCOMPARE(value(inspector, QStringLiteral("TTY"))->text(),
                 QStringLiteral("None, the shell has ended"));
        const qsizetype reads = system.reads.size();
        QTest::qWait(1200);
        QCOMPARE(system.reads.size(), reads);

        QVERIFY(window.currentTab()->restart());
        QTRY_VERIFY_WITH_TIMEOUT(none->isHidden() && list->count() == 2, 5000);
    }

    void signalsOnlyAfterConfirmation_data() {
        QTest::addColumn<QByteArray>("button");
        QTest::addColumn<int>("signal");
        QTest::newRow("interrupt") << QByteArray("Interrupt") << SIGINT;
        QTest::newRow("terminate") << QByteArray("Terminate") << SIGTERM;
        QTest::newRow("kill") << QByteArray("Kill") << SIGKILL;
    }
    void signalsOnlyAfterConfirmation() {
        QFETCH(QByteArray, button);
        QFETCH(int, signal);
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        QTRY_COMPARE(list->count(), 2);
        auto* action = named<faifo::Button>(inspector, ("inspector" + button).constData());
        QVERIFY(!action->isEnabled());
        list->setCurrentRow(1);
        QVERIFY(action->isEnabled());

        action->click();
        answer(inspector, QStringLiteral("Cancel"));
        QVERIFY(system.sent.isEmpty());
        action->click();
        QVERIFY(system.sent.isEmpty());
        answer(inspector, QString::fromLatin1(button));
        QCOMPARE(system.sent, (QList<std::pair<qint64, int>>{{502, signal}}));
    }

    void neverSignalsAProcessThatTookThePid_data() {
        QTest::addColumn<TerminalProcess>("now");
        const TerminalProcess chosen{.pid = 502,
                                     .startedMicroseconds = 20,
                                     .name = QStringLiteral("node"),
                                     .foreground = true};
        TerminalProcess later = chosen;
        later.startedMicroseconds = 21;
        QTest::newRow("a later process") << later;
        TerminalProcess renamed = chosen;
        renamed.name = QStringLiteral("vim");
        QTest::newRow("another program") << renamed;
        QTest::newRow("not on this terminal") << TerminalProcess{};
    }
    void neverSignalsAProcessThatTookThePid() {
        QFETCH(TerminalProcess, now);
        TerminalWindow window(QDir::tempPath());
        window.show();
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        auto* list = named<ProcessListView>(inspector, "inspectorProcesses");
        QTRY_COMPARE(list->count(), 2);
        list->setCurrentRow(1);
        named<faifo::Button>(inspector, "inspectorKill")->click();
        system.processes[1] = now;
        answer(inspector, QStringLiteral("Kill"));
        QVERIFY(system.sent.isEmpty());
        // The new process is not left selected in the old one's place either.
        QTRY_VERIFY_WITH_TIMEOUT(list->processes() == system.processes, 3000);
        QCOMPARE(list->selected().pid, 0);
    }

    void sendsNothingWithoutATerminal() {
        FakeSystem system;
        QCOMPARE(signalTerminalProcess(system, {}, system.processes.at(1), SIGKILL),
                 TerminalSignalResult::Gone);
        for (const qint64 pid : {-1, 0, 1}) {
            system.processes = {{.pid = pid, .name = QStringLiteral("x")}};
            QCOMPARE(signalTerminalProcess(system, QStringLiteral("/dev/ttys000"),
                                           system.processes.constFirst(), SIGKILL),
                     TerminalSignalResult::Gone);
        }
        QVERIFY(system.sent.isEmpty());
        system.processes = {{.pid = 502, .name = QStringLiteral("x")}};
        system.refusal = EPERM;
        QCOMPARE(signalTerminalProcess(system, QStringLiteral("/dev/ttys000"),
                                       system.processes.constFirst(), SIGKILL),
                 TerminalSignalResult::NotPermitted);
    }

    // The real process table, with a real shell and its child.
    void listsAndEndsAProcessOfTheTab() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        TerminalTab* tab = window.currentTab();
        QTRY_VERIFY(!tab->session().terminalDevice().isEmpty());
        window.addTab(QDir::tempPath());
        TerminalTab* other = window.currentTab();
        QTRY_VERIFY(!other->session().terminalDevice().isEmpty());
        QVERIFY(tab->session().terminalDevice() != other->session().terminalDevice());

        auto& system = TerminalProcessSystem::instance();
        const auto find = [&system](const TerminalTab* owner, const QString& name) {
            for (const auto& process : system.onTerminal(owner->session().terminalDevice()))
                if (process.name == name)
                    return process;
            return TerminalProcess();
        };
        tab->typeText(QStringLiteral("sleep 97"));
        QTest::qWait(400); // Typed once the shell is ready.
        const_cast<TerminalSession&>(tab->session()).sendBytes("\r");
        QTRY_VERIFY_WITH_TIMEOUT(find(tab, QStringLiteral("sleep")).pid > 1, 10000);
        const TerminalProcess sleeping = find(tab, QStringLiteral("sleep"));
        QVERIFY(sleeping.foreground);
        QVERIFY(!sleeping.sessionLeader);
        QVERIFY(sleeping.startedMicroseconds > 0);
        const auto all = system.onTerminal(tab->session().terminalDevice());
        QVERIFY(all.constFirst().sessionLeader);
        QVERIFY(!all.constFirst().foreground);
        QCOMPARE(find(other, QStringLiteral("sleep")).pid, 0);

        // The other tab's terminal is not a way to reach it.
        QCOMPARE(
            signalTerminalProcess(system, other->session().terminalDevice(), sleeping, SIGTERM),
            TerminalSignalResult::Gone);
        QCOMPARE(find(tab, QStringLiteral("sleep")).pid, sleeping.pid);
        QCOMPARE(signalTerminalProcess(system, tab->session().terminalDevice(), sleeping, SIGTERM),
                 TerminalSignalResult::Sent);
        QTRY_COMPARE_WITH_TIMEOUT(find(tab, QStringLiteral("sleep")).pid, 0, 5000);
        QVERIFY(tab->isRunning());
        tab->stop();
        QVERIFY(tab->session().terminalDevice().isEmpty());
    }

    void showsAndChangesTheProfile() {
        auto& store = TerminalProfileStore::shared();
        TerminalProfile server = store.profile(store.add());
        server.name = QStringLiteral("Server");
        server.scrollbackLines = 10000;
        store.update(server);
        TerminalWindow window(QDir::tempPath());
        window.show();
        QTRY_VERIFY(!window.currentTab()->session().terminalDevice().isEmpty());
        FakeSystem system;
        TerminalInspector inspector(&window, system);
        inspector.show();
        const TerminalSession& session = window.currentTab()->session();
        QTRY_COMPARE(value(inspector, QStringLiteral("TTY"))->text(), session.terminalDevice());
        QCOMPARE(value(inspector, QStringLiteral("Shell"))->text(), session.shellPath());
        QCOMPARE(value(inspector, QStringLiteral("Dimensions"))->text(),
                 QStringLiteral("%1 columns × %2 rows").arg(session.columns()).arg(session.rows()));
        auto* profiles = named<QComboBox>(inspector, "inspectorProfile");
        QCOMPARE(profiles->currentData().toString(), store.defaultId());
        const int row = profiles->findData(server.id);
        profiles->setCurrentIndex(row);
        emit profiles->activated(row);
        QCOMPARE(window.currentTab()->profileId(), server.id);
        QVERIFY(value(inspector, QStringLiteral("Scrollback"))
                    ->text()
                    .endsWith(QStringLiteral("%1 lines").arg(QLocale().toString(10000))));
    }

    void theMenuOpensAndClosesIt() {
        TerminalWindow window(QDir::tempPath());
        window.show();
        auto* action = window.findChild<QAction*>(QStringLiteral("inspectorAction"));
        QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+I")));
        QVERIFY(!window.inspectorVisible());
        action->trigger();
        QVERIFY(window.inspectorVisible());
        faifo::Appearance::instance().setZoom(1.5);
        QVERIFY(window.findChild<TerminalInspector*>()->findChild<ProcessListView*>() != nullptr);
        QTest::keyClick(window.findChild<TerminalInspector*>(), Qt::Key_Escape);
        QVERIFY(!window.inspectorVisible());
        action->trigger();
        action->trigger();
        QVERIFY(!window.inspectorVisible());
    }
};

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalInspectorTest)
#include "TerminalInspectorTest.moc"
