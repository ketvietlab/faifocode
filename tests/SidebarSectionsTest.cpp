// The sidebar's sections, one for each machine (specs/003): headings and their states, folds,
// order and selection per machine, and the filter and keyboard over all of them. Offscreen,
// with settings in a temporary file and synthetic data only. FAIFOCODE_SECTION_SHOTS names a
// folder to save a picture of every state in.
#include "workspace/SidebarSections.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoConversationRow.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "SidebarRepository.h"
#include "daemon/TestSettings.h"
#include "ui/InterfaceZoom.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarControls.h"
#include "workspace/SidebarMachineHeader.h"
#include "workspace/SidebarMachineSettings.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QToolTip>

#include <memory>

using namespace faifocode;

namespace {

QVariantMap conversation(const QString& id, const QString& title,
                         const QString& status = QString()) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("sessionId"), id},
            {QStringLiteral("title"), title},
            {QStringLiteral("number"), id},
            {QStringLiteral("started"), true},
            {QStringLiteral("seen"), true},
            {QStringLiteral("needsInput"), status == QStringLiteral("input")},
            {QStringLiteral("running"), status == QStringLiteral("running")},
            {QStringLiteral("path"), QStringLiteral("/work/") + id}};
}

SidebarRepository repository(const QString& path, const QVariantList& conversations) {
    SidebarRepository made{path, path.section('/', -1), false, conversations};
    made.pinnable = true;
    return made;
}

const QString kSsh = QStringLiteral("cinder-build");

QVector<SidebarSection> sections(SidebarSection::State state = SidebarSection::State::Connected) {
    return {{.id = QStringLiteral("local"), .name = QStringLiteral("This Mac")},
            {.id = kSsh,
             .name = kSsh,
             .route = SidebarSection::Route::Ssh,
             .state = state,
             .since = QDateTime(QDate::currentDate(), QTime(14, 2))}};
}

QVector<SidebarRepository> here() {
    return {repository("/work/cinder-trail", {conversation("9410", "Profile cold start", "running"),
                                              conversation("3372", "Atlas Builder")}),
            repository("/work/trail-lab", {conversation("5100", "Lab notes")})};
}

QVector<SidebarRepository> there() {
    return {repository("/work/cinder-trail",
                       {conversation("2210", "Linux package smoke test", "running"),
                        conversation("2216", "Offline tests on ARM", "input")}),
            repository("/work/trail-tiles", {conversation("2174", "Rebuild the map tiles")})};
}

QStringList titles(const SidebarRepositoryList* list) {
    QStringList shown;
    for (auto* row : list->findChildren<faifo::SidebarRow*>())
        if (row->isVisibleTo(list->window()))
            shown << row->text();
    return shown;
}

faifo::SidebarRepositoryHeader* repositoryHeader(const SidebarRepositoryList* list, int index) {
    return list->findChildren<faifo::SidebarRepositoryHeader*>().at(index);
}

QStringList repositoryOrder(const SidebarRepositoryList* list) {
    QStringList paths;
    for (auto* header : list->findChildren<faifo::SidebarRepositoryHeader*>())
        paths << header->parentWidget()->property("repositoryPath").toString();
    return paths;
}

template <class T> T* part(QWidget* owner, const char* name) {
    return owner->findChild<T*>(QLatin1String(name));
}

} // namespace

class SidebarSectionsTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<ActivityBar> bar_;

    SidebarSections* open(SidebarSection::State state = SidebarSection::State::Connected) {
        bar_ = std::make_unique<ActivityBar>();
        bar_->resize(bar_->width(), 800);
        SidebarSections* shown = bar_->sections();
        shown->setSections(sections(state));
        shown->setRepositories("local", here());
        shown->setRepositories(kSsh, there());
        bar_->show();
        bar_->activateWindow();
        QCoreApplication::processEvents();
        return shown;
    }

  private slots:
    void initTestCase() {
        isolateTestSettings(QStringLiteral("SidebarSectionsTest"));
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }

    void init() {
        QSettings().remove(QStringLiteral("sidebar"));
        faifo::Appearance::instance().setZoom(1.0);
        faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    }

    void cleanup() { bar_.reset(); }

    void thisComputerAloneHasAHeadingAndTheConnectRow() {
        ActivityBar bar;
        bar.sections()->setRepositories("local", here());
        bar.show();
        auto* header = bar.sections()->header("local");
        QVERIFY(header->isVisibleTo(&bar));
        QCOMPARE(header->detailText(), QString());
        QSignalSpy modes(&bar, &ActivityBar::modeRequested);
        auto* connectRow = part<QAbstractButton>(&bar, "productConnectMachine");
        QVERIFY(connectRow->isVisibleTo(&bar));
        connectRow->click();
        QCOMPARE(modes.size(), 1);
        QSignalSpy added(&bar, &ActivityBar::repositoryRequested);
        part<QAbstractButton>(header, "productMachineAddRepository")->click();
        QCOMPARE(added.at(0).at(0).toString(), QStringLiteral("local"));
    }

    void everySignalCarriesItsMachine() {
        SidebarSections* shown = open();
        QSignalSpy opened(bar_.get(), &ActivityBar::conversationRequested);
        for (auto* row : shown->list(kSsh)->findChildren<faifo::SidebarRow*>())
            if (row->text() == QStringLiteral("Rebuild the map tiles"))
                row->click();
        QCOMPARE(opened.at(0).at(2).toString(), kSsh);
        QSignalSpy added(bar_.get(), &ActivityBar::repositoryRequested);
        part<QAbstractButton>(shown->header(kSsh), "productMachineAddRepository")->click();
        QCOMPARE(added.at(0).at(0).toString(), kSsh);
        QSignalSpy disconnected(shown, &SidebarSections::disconnectRequested);
        std::unique_ptr<QMenu> menu(shown->header(kSsh)->createMenu(nullptr));
        menu->findChild<QAction*>("productMachineDisconnectAction")->trigger();
        QCOMPARE(disconnected.at(0).at(0).toString(), kSsh);
    }

    void theSamePathFoldsOrdersAndSelectsOnItsOwn() {
        SidebarSections* shown = open();
        auto* mine = shown->list("local");
        auto* theirs = shown->list(kSsh);
        repositoryHeader(theirs, 0)->click();
        QVERIFY(!titles(theirs).contains(QStringLiteral("Offline tests on ARM")));
        QVERIFY(titles(mine).contains(QStringLiteral("Atlas Builder")));
        QVERIFY(!QSettings().contains("sidebar/collapsedRepositories"));
        QVERIFY(QSettings().contains(sidebar_machine::settingKey(kSsh, "collapsedRepositories")));

        theirs->setRepositoryPinned("/work/trail-tiles", true);
        QCOMPARE(repositoryOrder(theirs).first(), QStringLiteral("/work/trail-tiles"));
        QCOMPARE(repositoryOrder(mine).first(), QStringLiteral("/work/cinder-trail"));
        QVERIFY(!QSettings().contains("sidebar/pinnedRepositories"));

        // Rows are picked on one machine at a time.
        const auto pick = [](SidebarRepositoryList* list, const QString& title) {
            for (auto* row : list->findChildren<faifo::SidebarRow*>())
                if (row->text() == title)
                    QTest::mouseClick(row, Qt::LeftButton, Qt::ControlModifier);
        };
        pick(mine, QStringLiteral("Atlas Builder"));
        QVERIFY(!mine->selectedKeys().isEmpty());
        QVERIFY(theirs->selectedKeys().isEmpty());
        // The other repository there is still unfolded.
        pick(theirs, QStringLiteral("Rebuild the map tiles"));
        QVERIFY(!theirs->selectedKeys().isEmpty());
        QVERIFY(mine->selectedKeys().isEmpty());
    }

    void aDragCannotLeaveItsMachine() {
        SidebarSections* shown = open();
        auto* theirs = shown->list(kSsh);
        const auto drop = [theirs](const QString& machine) {
            QMimeData data;
            data.setData(SidebarRepositoryList::kRepositoryMimeType, "/work/trail-tiles");
            if (!machine.isEmpty())
                data.setData(SidebarRepositoryList::kMachineMimeType, machine.toUtf8());
            QDragEnterEvent event(QPoint(20, 4), Qt::MoveAction, &data, Qt::LeftButton, {});
            event.ignore();
            QCoreApplication::sendEvent(theirs, &event);
            const bool accepted = event.isAccepted();
            QDragLeaveEvent leave;
            QCoreApplication::sendEvent(theirs, &leave);
            return accepted;
        };
        QVERIFY(drop(kSsh));
        QVERIFY(!drop(QString()));
        QVERIFY(!drop(QStringLiteral("local")));
    }

    void thisComputersSavedSidebarIsReadAsItIs() {
        QSettings().setValue("sidebar/collapsedRepositories", QStringList{"/work/cinder-trail"});
        SidebarSections* shown = open();
        QVERIFY(!titles(shown->list("local")).contains(QStringLiteral("Atlas Builder")));
        QVERIFY(titles(shown->list(kSsh)).contains(QStringLiteral("Offline tests on ARM")));
    }

    void settingsMoveWithTheIdAndGoWithTheMachine() {
        SidebarSections* shown = open();
        repositoryHeader(shown->list(kSsh), 0)->click();
        const QString renamed = QStringLiteral("ssh/verified:2");
        shown->changeMachineId(kSsh, renamed);
        QCOMPARE(shown->list(renamed)->machineId(), renamed);
        QVERIFY(!QSettings().contains(sidebar_machine::settingKey(kSsh, "collapsedRepositories")));
        QCOMPARE(QSettings()
                     .value(sidebar_machine::settingKey(renamed, "collapsedRepositories"))
                     .toStringList(),
                 QStringList{"/work/cinder-trail"});
        shown->removeMachine(renamed);
        QVERIFY(shown->list(renamed) == nullptr);
        QVERIFY(
            !QSettings().contains(sidebar_machine::settingKey(renamed, "collapsedRepositories")));
    }

    void theFilterShowsMatchesUnderTheirMachineAndRestoresFolds() {
        SidebarSections* shown = open();
        auto* header = shown->header(kSsh);
        part<QAbstractButton>(header, "productMachineFold")->click();
        repositoryHeader(shown->list("local"), 0)->click();
        QVERIFY(!shown->list(kSsh)->isVisibleTo(bar_.get()));

        shown->setFilterText("map tiles");
        QVERIFY(shown->list(kSsh)->isVisibleTo(bar_.get()));
        QVERIFY(header->isVisibleTo(bar_.get()));
        QVERIFY(!shown->header("local")->isVisibleTo(bar_.get()));
        QCOMPARE(titles(shown->list(kSsh)), QStringList{"Rebuild the map tiles"});
        shown->setFilterText("nothing like this");
        QVERIFY(part<QLabel>(shown, "productSectionsFilterEmpty")->isVisibleTo(bar_.get()));

        shown->setFilterText({});
        QVERIFY(!shown->list(kSsh)->isVisibleTo(bar_.get()));
        QVERIFY(!titles(shown->list("local")).contains(QStringLiteral("Atlas Builder")));
    }

    // Return on a heading while filtering leaves the fold from before the filter.
    void theFilterKeepsAnOpenMachineOpen() {
        SidebarSections* shown = open();
        auto* fold = part<QAbstractButton>(shown->header(kSsh), "productMachineFold");
        shown->setFilterText("map tiles");
        QTest::keyClick(fold, Qt::Key_Return);
        shown->setFilterText({});
        QVERIFY(shown->list(kSsh)->isVisibleTo(bar_.get()));
        QVERIFY(!QSettings().value(sidebar_machine::settingKey(kSsh, "machineFolded")).toBool());
    }

    // The status word gives way first: a name is never cut down to an ellipsis.
    void aNarrowHeadingKeepsTheNameBeforeTheStatusWord() {
        using State = SidebarSection::State;
        const QString first = QStringLiteral("build-server-behind-the-field-office-one");
        const QString second = QStringLiteral("build-server-behind-the-field-office-two");
        for (const int percent : InterfaceZoomMetrics::steps()) {
            faifo::Appearance::instance().setZoom(InterfaceZoomMetrics::factor(percent));
            SidebarSections* shown = open();
            bar_->applyZoom(percent);
            bar_->setSidebarWidth(ActivityBar::kMinWidth);
            for (const auto route : {SidebarSection::Route::Ssh, SidebarSection::Route::Relay})
                for (const State state : {State::Connected, State::Connecting, State::Reconnecting,
                                          State::Offline, State::Update}) {
                    auto changed = sections(state);
                    changed[1].route = route;
                    auto* fold = part<QAbstractButton>(shown->header(kSsh), "productMachineFold");
                    // With the focus, the machine's actions take their room as well.
                    for (const bool focused : {false, true}) {
                        if (focused)
                            fold->setFocus(Qt::TabFocusReason);
                        else
                            fold->clearFocus();
                        changed[1].name = QStringLiteral("two");
                        shown->setSections(changed);
                        QCoreApplication::processEvents();
                        QCOMPARE(shown->header(kSsh)->shownName(), QStringLiteral("two"));

                        changed[1].name = first;
                        shown->setSections(changed);
                        const QString one = shown->header(kSsh)->shownName();
                        changed[1].name = second;
                        shown->setSections(changed);
                        const QString other = shown->header(kSsh)->shownName();
                        QVERIFY2(one.size() >= 5 && one.startsWith('b') && one.endsWith('e'),
                                 qPrintable(QStringLiteral("%1% %2").arg(percent).arg(one)));
                        QVERIFY2(other.endsWith('o'), qPrintable(other));
                        QVERIFY(one != other);

                        const QString road = route == SidebarSection::Route::Ssh
                                                 ? QStringLiteral("SSH")
                                                 : QStringLiteral("Relay");
                        for (const QString& said : {fold->toolTip(), fold->accessibleName()}) {
                            QVERIFY2(said.contains(second), qPrintable(said));
                            QVERIFY2(said.contains(road), qPrintable(said));
                            if (state == State::Reconnecting)
                                QVERIFY2(said.contains(QStringLiteral("Reconnecting")),
                                         qPrintable(said));
                        }
                    }
                }
            bar_.reset();
        }
    }

    void anEmptyNoticeWaitsForAListItCanAddTo() {
        bar_ = std::make_unique<ActivityBar>();
        SidebarSections* shown = bar_->sections();
        shown->setSections(sections(SidebarSection::State::Connecting));
        shown->setRepositories("local", here());
        bar_->show();
        const auto notice = [&] {
            return part<QLabel>(shown->header(kSsh)->parentWidget(), "productMachineEmpty")
                ->isVisibleTo(bar_.get());
        };
        QVERIFY(!notice());
        // Connected, and its list not read yet.
        shown->setSections(sections());
        QVERIFY(!notice());
        shown->setRepositories(kSsh, {});
        QVERIFY(notice());
        for (const auto state :
             {SidebarSection::State::Reconnecting, SidebarSection::State::Offline,
              SidebarSection::State::Elsewhere}) {
            shown->setSections(sections(state));
            QVERIFY(!notice());
        }
        auto without = sections();
        without[1].route = SidebarSection::Route::Relay;
        without[1].canAddRepository = false;
        shown->setSections(without);
        QVERIFY(!notice());
        // The + that is off says why, and how a repository is added.
        auto* add = part<QAbstractButton>(shown->header(kSsh), "productMachineAddRepository");
        QVERIFY(add->isVisibleTo(bar_.get()));
        QVERIFY(!add->isEnabled());
        QVERIFY2(add->toolTip().contains(QStringLiteral("over SSH")), qPrintable(add->toolTip()));
        QCOMPARE(add->accessibleDescription(), add->toolTip());
    }

    void theKeyboardReadsAHeadingsFullName() {
        SidebarSections* shown = open();
        QVERIFY(QTest::qWaitForWindowActive(bar_.get()));
        auto changed = sections(SidebarSection::State::Connected);
        changed[1].name = QStringLiteral("build-server-behind-the-field-office-gateway");
        shown->setSections(changed);
        auto* fold = part<QAbstractButton>(shown->header(kSsh), "productMachineFold");
        QToolTip::hideText();
        QTRY_VERIFY(!QToolTip::isVisible());
        fold->setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(QToolTip::isVisible());
        QCOMPARE(QToolTip::text(), changed[1].name + QStringLiteral("\nSSH"));
        fold->clearFocus();
        QTRY_VERIFY(!QToolTip::isVisible());
        fold->setFocus(Qt::MouseFocusReason);
        QVERIFY(!QToolTip::isVisible());
    }

    void arrowsAndReturnGoThroughEverySection() {
        SidebarSections* shown = open();
        QVERIFY(QTest::qWaitForWindowActive(bar_.get()));
        auto* first = part<QAbstractButton>(shown->header("local"), "productMachineFold");
        auto* second = part<QAbstractButton>(shown->header(kSsh), "productMachineFold");
        first->setFocus(Qt::TabFocusReason);
        const auto pastTheEnd = [] {
            return QApplication::focusWidget()->objectName() ==
                   QStringLiteral("sidebarRepositoryFilter");
        };
        QList<QWidget*> visited;
        for (int step = 0; step < 80 && !pastTheEnd(); ++step) {
            visited << QApplication::focusWidget();
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
        }
        QVERIFY(pastTheEnd());
        // With another machine listed, the connect row is hidden and no longer a stop.
        QVERIFY(!visited.contains(part<QAbstractButton>(shown, "productConnectMachine")));
        const auto at = [&visited](QWidget* widget) { return visited.indexOf(widget); };
        QVERIFY(at(repositoryHeader(shown->list("local"), 1)) > at(first));
        QVERIFY(at(second) > at(repositoryHeader(shown->list("local"), 1)));
        QVERIFY(at(repositoryHeader(shown->list(kSsh), 1)) > at(second));

        second->setFocus(Qt::TabFocusReason);
        QTest::keyClick(second, Qt::Key_Return);
        QVERIFY(!shown->list(kSsh)->isVisibleTo(bar_.get()));
        QSignalSpy opened(bar_.get(), &ActivityBar::conversationRequested);
        auto* row = shown->list("local")->findChild<faifo::SidebarRow*>();
        row->setFocus(Qt::TabFocusReason);
        QTest::keyClick(row, Qt::Key_Return);
        QCOMPARE(opened.size(), 1);
    }

    void aHeadingSaysWhatIsWrongAndWhatToPress_data() {
        QTest::addColumn<int>("state");
        QTest::addColumn<QString>("detail");
        QTest::addColumn<QString>("line");
        QTest::addColumn<QString>("button");
        using State = SidebarSection::State;
        QTest::newRow("connecting") << int(State::Connecting) << "Connecting…" << "" << "";
        QTest::newRow("reconnecting") << int(State::Reconnecting) << "Reconnecting…" << "" << "";
        QTest::newRow("offline") << int(State::Offline) << "SSH"
                                 << "Offline since " +
                                        QLocale().toString(QTime(14, 2), QLocale::ShortFormat)
                                 << "Connect";
        QTest::newRow("update") << int(State::Update) << "SSH" << "Update needed" << "Update";
        QTest::newRow("elsewhere")
            << int(State::Elsewhere) << "SSH" << "In another window" << "Show";
    }

    void aHeadingSaysWhatIsWrongAndWhatToPress() {
        QFETCH(int, state);
        QFETCH(QString, detail);
        QFETCH(QString, line);
        QFETCH(QString, button);
        SidebarSections* shown = open(static_cast<SidebarSection::State>(state));
        auto* header = shown->header(kSsh);
        QCOMPARE(header->detailText(), detail);
        QCOMPARE(header->repairText(), line);
        auto* press = part<faifo::Button>(header, "productMachineRepair");
        QCOMPARE(press->isVisibleTo(bar_.get()), !button.isEmpty());
        QVERIFY(
            !part<QAbstractButton>(header, "productMachineAddRepository")->isVisibleTo(bar_.get()));
        if (button.isEmpty())
            return;
        QCOMPARE(press->text(), button);
        // Nothing of the line is cut at the default width.
        QCOMPARE(part<QLabel>(header, "productMachineRepairText")->text(), line);
        QVERIFY(press->width() >= press->sizeHint().width());
        QSignalSpy connected(shown, &SidebarSections::connectRequested);
        QSignalSpy updated(shown, &SidebarSections::updateRequested);
        QSignalSpy raised(shown, &SidebarSections::showWindowRequested);
        press->setFocus(Qt::TabFocusReason);
        QTest::keyClick(press, Qt::Key_Return);
        QCOMPARE(connected.size() + updated.size() + raised.size(), 1);
    }

    void aFoldedHeadingCountsWhatWaits() {
        SidebarSections* shown = open();
        auto* badge = part<QWidget>(shown->header(kSsh), "productMachineWaiting");
        QVERIFY(!badge->isVisibleTo(bar_.get()));
        part<QAbstractButton>(shown->header(kSsh), "productMachineFold")->click();
        QVERIFY(badge->isVisibleTo(bar_.get()));
        QVERIFY(part<QAbstractButton>(shown->header(kSsh), "productMachineFold")
                    ->accessibleDescription()
                    .contains("1 waiting"));
    }

    void pictures() {
        const QString folder = qEnvironmentVariable("FAIFOCODE_SECTION_SHOTS");
        if (folder.isEmpty())
            QSKIP("set FAIFOCODE_SECTION_SHOTS to save pictures");
        QVERIFY(QDir().mkpath(folder));
        using State = SidebarSection::State;
        const QList<std::pair<QString, State>> states{{"machines", State::Connected},
                                                      {"connecting", State::Connecting},
                                                      {"reconnecting", State::Reconnecting},
                                                      {"offline", State::Offline},
                                                      {"update", State::Update},
                                                      {"elsewhere", State::Elsewhere},
                                                      {"folded", State::Connected},
                                                      {"long", State::Reconnecting},
                                                      {"alone", State::Connected},
                                                      {"empty", State::Connected}};
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark})
            for (const int percent : {100, 125})
                for (const bool least : {false, true})
                    for (const auto& [name, state] : states) {
                        QSettings().remove(QStringLiteral("sidebar"));
                        faifo::Appearance::instance().setMode(mode);
                        faifo::Appearance::instance().setZoom(
                            InterfaceZoomMetrics::factor(percent));
                        SidebarSections* shown = open(state);
                        bar_->applyZoom(percent);
                        bar_->setSidebarWidth(least ? ActivityBar::kMinWidth : 180);
                        if (name == "folded")
                            part<QAbstractButton>(shown->header(kSsh), "productMachineFold")
                                ->click();
                        if (name == "long") {
                            auto changed = sections(state);
                            changed[1].name = "build-server-behind-the-field-office-gateway";
                            shown->setSections(changed);
                        }
                        if (name == "alone")
                            shown->setSections({sections().first()});
                        if (name == "empty")
                            shown->setRepositories(kSsh, {});
                        bar_->resize(bar_->width(), InterfaceZoomMetrics::geometry(720, percent));
                        QTest::qWait(20);
                        QVERIFY(bar_->grab().save(
                            QStringLiteral("%1/%2-%3-%4%5.png")
                                .arg(folder, name,
                                     mode == faifo::Appearance::Mode::Light ? "light" : "dark")
                                .arg(percent)
                                .arg(least ? "-least" : "")));
                        bar_.reset();
                    }
    }
};

QTEST_MAIN(SidebarSectionsTest)
#include "SidebarSectionsTest.moc"
