// A team's "Members (n)" line: where the leader and the others stand, what folds and unfolds
// it, and the marks a folded line, team or "Agents (n)" carries. Run with
// QT_QPA_PLATFORM=offscreen.
#include "FaifoAnimationClock.h"
#include "FaifoAppearance.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "daemon/TestSettings.h"
#include "workspace/SidebarFoldRow.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarStatusMarks.h"

#include <QDropEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap conversation(const QString& id, const QString& role = {},
                         const QVariantMap& state = {}) {
    QVariantMap map{{"id", id},        {"sessionId", "s-" + id}, {"title", "Title " + id},
                    {"path", "/repo"}, {"started", true},        {"teamRole", role}};
    map.insert(state);
    return map;
}

const QVariantMap failed{{"status", "Error"}};
const QVariantMap asks{{"needsInput", true}};
const QVariantMap replies{{"awaitingReply", true}};
const QVariantMap runs{{"running", true}};
const QVariantMap onJob{{"liveJobs", 1}};
const QVariantMap stopped{{"status", "Stopped"}};
const QVariantMap fresh{{"started", false}};

SidebarRepository repository(const QVariantList& others = {}, const QVariantMap& lead = {},
                             int decisions = 0) {
    SidebarRepository result{"/repo", "repo", true, {conversation("solo")}};
    QVariantList members{conversation("lead", "leader", lead)};
    members += others;
    result.teams.append(
        {.id = "7", .name = "Shop", .openDecisions = decisions, .members = members});
    return result;
}

SidebarRepository two(const QVariantMap& first = {}, const QVariantMap& second = {},
                      int decisions = 0) {
    return repository(
        {conversation("dev", "developer", first), conversation("rev", "reviewer", second)}, {},
        decisions);
}

QString key() { return QStringLiteral("/repo\n7"); }

faifo::SidebarRow* row(QWidget* list, const QString& id) {
    for (auto* found : list->findChildren<faifo::SidebarRow*>())
        if (found->property("conversationId").toString() == id)
            return found;
    return nullptr;
}

SidebarFoldRow* members(QWidget* list) {
    return list->findChild<SidebarFoldRow*>("productTeamMembersFold");
}

faifo::SidebarTeamBranch* branch(QWidget* list) {
    return list->findChild<faifo::SidebarTeamBranch*>("productTeamFolderHeader");
}

QWidget* teamMark(QWidget* list) { return list->findChild<QWidget*>("productTeamStatus"); }

QStringList marks(const QWidget* widget) {
    return widget->isHidden() ? QStringList{} : widget->property("marks").toStringList();
}

QStringList foldMarks(QWidget* fold) {
    return marks(fold->findChild<QWidget*>("productFoldRowMarks"));
}

void foldTeam(QWidget* list) {
    list->findChild<QAbstractButton*>("productTeamFolderFold")->click();
}

QString icon(faifo::ConversationStatus status, int count = 0) {
    return QStringLiteral("%1:%2")
        .arg(faifo::conversationStatusRecipe(status, faifo::Theme::Light).icon)
        .arg(count);
}

using Status = faifo::ConversationStatus;

void show(SidebarRepositoryList& list, const SidebarRepository& shown) {
    list.resize(280, 800);
    list.setTeamsAvailable(true);
    list.setRepositories({shown});
    list.show();
    QVERIFY(QTest::qWaitForWindowExposed(&list));
}

} // namespace

class SidebarMembersTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        isolateTestSettings(QStringLiteral("SidebarMembersTest"));
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }

    void init() { QSettings().remove(QStringLiteral("sidebar")); }

    void theOthersFoldUnderMembersAtTheLeadersLevel() {
        SidebarRepositoryList list;
        show(list, two());
        auto* fold = members(&list);
        QVERIFY(fold && fold->isVisibleTo(&list));
        QCOMPARE(fold->displayText(), QStringLiteral("Members (2)"));
        QCOMPARE(fold->level(), 1);
        QCOMPARE(row(&list, "lead")->level(), 1);
        QCOMPARE(row(&list, "dev")->level(), 2);
        QVERIFY(row(&list, "lead")->isVisibleTo(&list));
        QVERIFY(!row(&list, "dev")->isVisibleTo(&list));
        QVERIFY2(list.layoutProblems().isEmpty(), qPrintable(list.layoutProblems().join('\n')));
        // The keyboard folds and unfolds it.
        QVERIFY(fold->focusPolicy() & Qt::TabFocus);
        QTest::keyClick(fold, Qt::Key_Space);
        QVERIFY(row(&list, "dev")->isVisibleTo(&list));
        QCOMPARE(fold->accessibleName(), QStringLiteral("Hide the members of Shop"));
        QVERIFY2(list.layoutProblems().isEmpty(), qPrintable(list.layoutProblems().join('\n')));
        QTest::keyClick(fold, Qt::Key_Return);
        QVERIFY(!row(&list, "dev")->isVisibleTo(&list));

        SidebarRepositoryList alone;
        alone.setRepositories({repository()});
        QVERIFY(!members(&alone));
    }

    void theChoiceSurvivesARestartAndASelectedMemberDoesNotOverrideIt() {
        {
            SidebarRepositoryList list;
            show(list, two());
            members(&list)->click();
        }
        {
            SidebarRepositoryList list;
            show(list, two());
            QVERIFY(row(&list, "dev")->isVisibleTo(&list));
            members(&list)->click();
        }
        // The window comes up on the member's conversation: it stays folded.
        SidebarRepositoryList list;
        show(list, two({{"selected", true}}));
        list.setRepositories({two({{"selected", true}}, runs)});
        QVERIFY(!row(&list, "dev")->isVisibleTo(&list));
    }

    // Two windows are up before either unfolds: neither choice writes over the other.
    void twoWindowsKeepEachOthersChoice() {
        auto shown = two();
        shown.teams.append(
            {.id = "8",
             .name = "Docs",
             .members = {conversation("lead8", "leader"), conversation("dev8", "developer")}});
        const auto fold = [](QWidget& list, const qsizetype team) {
            return list.findChildren<SidebarFoldRow*>("productTeamMembersFold").at(team);
        };
        SidebarRepositoryList first;
        SidebarRepositoryList second;
        show(first, shown);
        show(second, shown);
        fold(first, 0)->click();
        fold(second, 1)->click();
        SidebarRepositoryList later;
        show(later, shown);
        QVERIFY(row(&later, "dev")->isVisibleTo(&later));
        QVERIFY(row(&later, "dev8")->isVisibleTo(&later));
        // Folding one in a window leaves the other team's choice alone.
        fold(first, 0)->click();
        SidebarRepositoryList last;
        show(last, shown);
        QVERIFY(!row(&last, "dev")->isVisibleTo(&last));
        QVERIFY(row(&last, "dev8")->isVisibleTo(&last));
    }

    void goingToAMemberOpensForTheSessionOnly() {
        SidebarRepositoryList list;
        auto shown = two();
        shown.conversations = {conversation("solo", {}, {{"selected", true}})};
        show(list, shown);
        foldTeam(&list);
        list.setRepositories({two({{"selected", true}})});
        QVERIFY(row(&list, "dev")->isVisibleTo(&list));
        QVERIFY(QSettings().value("sidebar/expandedTeamMembers").toStringList().isEmpty());
        QCOMPARE(QSettings().value("sidebar/collapsedTeams").toStringList(), QStringList{key()});
        // Folding it again holds while the member stays selected.
        members(&list)->click();
        list.setRepositories({two({{"selected", true}}, runs)});
        QVERIFY(!row(&list, "dev")->isVisibleTo(&list));

        // Attention, a link or a tab: reveal() opens the same way.
        foldTeam(&list);
        list.reveal({}, "s-rev");
        QVERIFY(row(&list, "rev")->isVisibleTo(&list));
        QVERIFY(QSettings().value("sidebar/expandedTeamMembers").toStringList().isEmpty());
        QCOMPARE(QSettings().value("sidebar/collapsedTeams").toStringList(), QStringList{key()});
    }

    void aFoldedLineCountsFailuresWaitingAndRunning() {
        SidebarRepositoryList list;
        show(list,
             repository(
                 {conversation("a", "developer", failed), conversation("b", "developer", asks),
                  conversation("c", "developer", replies), conversation("d", "developer", runs),
                  conversation("e", "reviewer", runs), conversation("f", "reviewer")}));
        auto* fold = members(&list);
        QCOMPARE(foldMarks(fold), (QStringList{icon(Status::Error, 1), icon(Status::NeedsInput, 2),
                                               icon(Status::Working, 2)}));
        const QString words = QStringLiteral("1 reply failed, 2 waiting for you, 2 working");
        QCOMPARE(fold->accessibleDescription(), "Members (6), " + words);
        QVERIFY(fold->toolTip().contains(words));
        fold->click();
        QCOMPARE(foldMarks(fold), QStringList{});
    }

    // Drawn, not only listed: the kit gives every state a spin period, and only Working turns.
    void onlyAWorkingMarkTurns() {
        auto& clock = faifo::AnimationClock::instance();
        for (const Status status :
             {Status::Error, Status::NeedsInput, Status::AwaitingReply, Status::WaitingOnTask,
              Status::Completed, Status::Stopped, Status::NotStarted, Status::Working}) {
            QWidget host;
            host.resize(60, 40);
            auto* mark = new SidebarStatusMarks(&host);
            host.show();
            QVERIFY(QTest::qWaitForWindowExposed(&host));
            const qsizetype before = clock.subscriberCount();
            mark->setMarks({{status, 0}}, {});
            const bool working = status == Status::Working;
            QCOMPARE(clock.subscriberCount(), before + (working ? 1 : 0));
            const QImage first = mark->grab().toImage();
            for (int step = 0; step < 7; ++step)
                clock.stepForTest();
            QCOMPARE(mark->grab().toImage() != first, working);
        }
    }

    // Scrolled out of the sidebar, a turning mark takes no more steps; back in view it turns.
    void aMarkScrolledOutOfViewLeavesTheClock() {
        auto& clock = faifo::AnimationClock::instance();
        QScrollArea area;
        auto* body = new QWidget;
        body->resize(60, 400);
        auto* mark = new SidebarStatusMarks(body);
        area.setWidget(body);
        area.resize(80, 100);
        area.show();
        QVERIFY(QTest::qWaitForWindowExposed(&area));
        const qsizetype before = clock.subscriberCount();
        mark->setMarks({{Status::Working, 1}}, {});
        QCoreApplication::processEvents();
        clock.stepForTest();
        QCOMPARE(clock.subscriberCount(), before + 1);
        area.verticalScrollBar()->setValue(area.verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        clock.stepForTest();
        QCOMPARE(clock.subscriberCount(), before);
        area.verticalScrollBar()->setValue(0);
        QTRY_COMPARE(clock.subscriberCount(), before + 1);
    }

    // At the narrowest sidebar the label stays whole: the lightest marks go first.
    void aNarrowLineKeepsItsLabelAndItsHeaviestMark() {
        auto& appearance = faifo::Appearance::instance();
        const qreal zoom = appearance.zoom();
        const auto restore = qScopeGuard([&] { appearance.setZoom(zoom); });
        const auto child = [](const QString& id, QVariantMap state) {
            state.insert("spawnedBy", QVariantMap{{"session_id", "s-dev"}});
            return conversation(id, {}, state);
        };
        for (const qreal step : {0.9, 1.25}) {
            appearance.setZoom(step);
            QVector<SidebarRepository> shown{repository({conversation("dev", "developer", failed),
                                                         conversation("b", "developer", asks),
                                                         conversation("c", "developer", runs)})};
            shown.first().conversations << child("x", failed) << child("y", asks)
                                        << child("z", runs);
            nestSidebarAgentChildren(shown);
            SidebarRepositoryList list;
            show(list, shown.first());
            const QStringList all{icon(Status::Error, 1), icon(Status::NeedsInput, 1),
                                  icon(Status::Working, 1)};
            const QString words = QStringLiteral("1 reply failed, 1 waiting for you, 1 working");
            // A nested line may be too short for its label and even one mark: then the mark
            // stays and the label is cut. Members is never that short.
            const auto check = [&](SidebarFoldRow* fold, bool alwaysFits) {
                QSet<qsizetype> counts;
                for (int width = 420; width >= qRound(180 * step); --width) {
                    list.resize(width, 800);
                    QCoreApplication::processEvents();
                    const QStringList drawn = foldMarks(fold);
                    QVERIFY(!drawn.isEmpty());
                    QCOMPARE(drawn, all.mid(0, drawn.size()));
                    QVERIFY2((!alwaysFits && drawn.size() == 1) ||
                                 fold->textRect().width() >= fold->textWidth(),
                             qPrintable(QStringLiteral("zoom %1 width %2").arg(step).arg(width)));
                    QVERIFY(fold->accessibleDescription().endsWith(words));
                    QVERIFY(fold->toolTip().endsWith(words));
                    counts.insert(drawn.size());
                }
                QVERIFY(counts.contains(3));
                QVERIFY(counts.size() > 1);
            };
            check(members(&list), true);
            if (QTest::currentTestFailed())
                return;
            list.resize(280, 800);
            members(&list)->click();
            // A running agent holds the line open until it is folded by hand.
            auto* agents = list.findChild<SidebarFoldRow*>("productAgentChildrenFold");
            QVERIFY(agents != nullptr);
            if (agents->isExpanded())
                agents->click();
            check(agents, false);
            if (QTest::currentTestFailed())
                return;
            agents->click();
            members(&list)->click();
        }
    }

    void aLineAtRestCarriesOneMarkOfTheHeaviestState() {
        SidebarRepositoryList list;
        show(list, two(onJob, {}));
        auto* fold = members(&list);
        QCOMPARE(foldMarks(fold), QStringList{icon(Status::WaitingOnTask)});
        list.setRepositories({two({}, stopped)});
        QCOMPARE(foldMarks(fold), QStringList{icon(Status::Completed)});
        list.setRepositories({two(stopped, fresh)});
        QCOMPARE(foldMarks(fold), QStringList{icon(Status::Stopped)});
        list.setRepositories({two(fresh, fresh)});
        QCOMPARE(foldMarks(fold), QStringList{icon(Status::NotStarted)});
    }

    // One mark on a folded team, with the leader counted; it follows the states while folded.
    void aFoldedTeamCarriesOneMark() {
        SidebarRepositoryList list;
        show(list, two(runs));
        auto* mark = teamMark(&list);
        QCOMPARE(marks(mark), QStringList{});
        foldTeam(&list);
        QCOMPARE(marks(mark), QStringList{icon(Status::Working)});
        // A worktree that is gone does not hide the failure.
        list.setRepositories({two(runs, {{"status", "Error"}, {"path", "/repo-gone"}})});
        QCOMPARE(marks(mark), QStringList{icon(Status::Error)});
        QCOMPARE(mark->accessibleName(), QStringLiteral("1 reply failed, 1 working"));
        list.setRepositories({repository({conversation("dev", "developer")}, asks)});
        QCOMPARE(marks(teamMark(&list)), QStringList{icon(Status::NeedsInput)});
        foldTeam(&list);
        QCOMPARE(marks(teamMark(&list)), QStringList{});
    }

    // ADR 2026-12-30: an idle leader whose next turn is held for more updates has a clock, and
    // the words say it gathers; a folded team says so too, unless something is heavier.
    void aLeaderThatGathersUpdatesHasAClock() {
        const QVariantMap gathers{{"gathering", "Gathering 3 updates"},
                                  {"gatheringNext", "next turn at 10:32"}};
        SidebarRepositoryList list;
        show(list, repository({conversation("dev", "developer")}, gathers));
        auto* lead = row(&list, "lead");
        QCOMPARE(lead->status(), Status::WaitingOnTask);
        QCOMPARE(lead->stateText(), QStringLiteral("Gathering 3 updates · next turn at 10:32"));
        QVERIFY(lead->toolTip().contains(lead->stateText()));
        QVERIFY(lead->accessibleDescription().contains("Gathering 3 updates"));
        // What it last said is still unread.
        QVERIFY(lead->isUnread());
        if (const QString folder = qEnvironmentVariable("FAIFOCODE_LEADER_UPDATES_CAPTURE");
            !folder.isEmpty())
            QVERIFY(list.grab().save(folder + "/sidebar-gathering.png"));
        foldTeam(&list);
        QCOMPARE(marks(teamMark(&list)), QStringList{icon(Status::WaitingOnTask)});
        QCOMPARE(teamMark(&list)->accessibleName(), QStringLiteral("Leader gathering updates"));
        list.setRepositories({repository({conversation("dev", "developer", runs)}, gathers)});
        QCOMPARE(marks(teamMark(&list)), QStringList{icon(Status::Working)});
        foldTeam(&list);

        // Its turn started, then ended with nothing held: the usual marks and words again.
        QVariantMap atWork = gathers;
        atWork.insert(runs);
        list.setRepositories({repository({conversation("dev", "developer")}, atWork)});
        QCOMPARE(row(&list, "lead")->status(), Status::Working);
        QVERIFY(!row(&list, "lead")->stateText().contains("Gathering"));
        list.setRepositories({repository({conversation("dev", "developer")}, onJob)});
        QVERIFY(row(&list, "lead")->stateText().startsWith("Waiting on job"));
        list.setRepositories({repository({conversation("dev", "developer")})});
        QCOMPARE(row(&list, "lead")->status(), Status::Completed);
    }

    void aDecisionAndAFailureNeverShowTwoMarks() {
        SidebarRepositoryList list;
        show(list, two(runs, {}, 1));
        foldTeam(&list);
        // Waiting for the user: the kit's decision mark alone, never "done".
        QCOMPARE(branch(&list)->decisionCount(), 1);
        QCOMPARE(marks(teamMark(&list)), QStringList{});
        list.setRepositories({two({}, {}, 1)});
        QCOMPARE(branch(&list)->decisionCount(), 1);
        QCOMPARE(marks(teamMark(&list)), QStringList{});
        // A failure is heavier: its mark alone, and the words still say the decision.
        list.setRepositories({two(failed, {}, 1)});
        QCOMPARE(branch(&list)->decisionCount(), 0);
        QCOMPARE(marks(teamMark(&list)), QStringList{icon(Status::Error)});
        auto* name = list.findChild<QWidget*>("productTeamFolderName");
        QVERIFY(name->toolTip().contains("1 reply failed, 1 decision open"));
        QCOMPARE(name->accessibleDescription(), QStringLiteral("1 reply failed, 1 decision open"));
        foldTeam(&list);
        QCOMPARE(branch(&list)->decisionCount(), 1);
    }

    void aMembersAgentsAreALevelDeeperAndReportOnTheirOwnLine() {
        QVector<SidebarRepository> shown{two()};
        shown.first().conversations.append(conversation(
            "child", {},
            {{"status", "Error"}, {"spawnedBy", QVariantMap{{"session_id", "s-dev"}}}}));
        nestSidebarAgentChildren(shown);
        SidebarRepositoryList list;
        show(list, shown.first());
        QCOMPARE(row(&list, "child")->level(), 3);
        QCOMPARE(foldMarks(members(&list)), QStringList{icon(Status::Completed)});
        members(&list)->click();
        auto* agents = list.findChild<SidebarFoldRow*>("productAgentChildrenFold");
        QVERIFY(agents && agents->isVisibleTo(&list));
        QCOMPARE(foldMarks(agents), QStringList{icon(Status::Error, 1)});
        agents->click();
        QCOMPARE(foldMarks(agents), QStringList{});
        QVERIFY(row(&list, "child")->isVisibleTo(&list));
    }

    void aFilterOpensMembersAndGivesTheFoldBack() {
        SidebarRepositoryList list;
        show(list, two());
        foldTeam(&list);
        list.setFilterText("Title dev");
        QVERIFY(row(&list, "dev")->isVisibleTo(&list));
        QVERIFY(!row(&list, "rev")->isVisibleTo(&list));
        QCOMPARE(members(&list)->count(), 1);
        members(&list)->click();
        QVERIFY(row(&list, "dev")->isVisibleTo(&list));
        list.setFilterText({});
        QVERIFY(!row(&list, "dev")->isVisibleTo(&list));
        QCOMPARE(members(&list)->count(), 2);
        QVERIFY(QSettings().value("sidebar/expandedTeamMembers").toStringList().isEmpty());
    }

    void aFoldedMemberIsNotPartOfTheSelection() {
        SidebarRepositoryList list;
        show(list, two());
        members(&list)->click();
        QTest::mouseClick(row(&list, "dev"), Qt::LeftButton, Qt::ControlModifier);
        QTest::mouseClick(row(&list, "rev"), Qt::LeftButton, Qt::ControlModifier);
        QCOMPARE(list.selectedKeys(), (QStringList{"c:dev", "c:rev"}));
        members(&list)->click();
        QCOMPARE(list.selectedKeys(), QStringList{});
    }

    void aDropOnTheMembersLineJoinsAndShowsWhoJoined() {
        SidebarRepositoryList list;
        show(list, two());
        QSignalSpy joined(&list, &SidebarRepositoryList::teamJoinRequested);
        QMimeData data;
        data.setData(
            SidebarRepositoryList::kConversationMimeType,
            QJsonDocument(QJsonObject{{"session_id", "s-solo"}, {"repository", "/repo"}}).toJson());
        auto* fold = members(&list);
        const QPoint at = fold->rect().center();
        QDragEnterEvent enter(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(fold, &enter);
        QDropEvent drop(at, Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(fold, &drop);
        QCOMPARE(joined.size(), 1);
        QVERIFY(row(&list, "dev")->isVisibleTo(&list));
        QVERIFY(QSettings().value("sidebar/expandedTeamMembers").toStringList().isEmpty());
    }

    // Folds of a team are forgotten only once the team list is complete.
    void aDeletedTeamLeavesNothingBehind() {
        {
            SidebarRepositoryList list;
            show(list, two());
            members(&list)->click();
            foldTeam(&list);
        }
        SidebarRepositoryList list;
        const SidebarRepository empty{"/repo", "repo", true, {conversation("solo")}};
        list.setRepositories({empty});
        QCOMPARE(QSettings().value("sidebar/expandedTeamMembers").toStringList(),
                 QStringList{key()});
        list.setTeamsListed(true);
        list.setRepositories({empty});
        QVERIFY(QSettings().value("sidebar/expandedTeamMembers").toStringList().isEmpty());
        QVERIFY(QSettings().value("sidebar/collapsedTeams").toStringList().isEmpty());
    }

    void aTeamSaysHowManyTasksAreDone() {
        const auto counted = [](int done, int total, const QString& name = "Shop") {
            SidebarRepository shown = two(failed);
            shown.teams[0].name = name;
            shown.teams[0].tasksDone = done;
            shown.teams[0].tasksTotal = total;
            return shown;
        };
        SidebarRepositoryList list;
        show(list, counted(0, 0));
        auto* tasks = static_cast<SidebarTaskCount*>(list.findChild<QWidget*>("productTeamTasks"));
        QVERIFY(tasks != nullptr && tasks->isHidden());
        const QPointer<QWidget> folder = list.findChild<QWidget*>("productTeamFolder");

        list.setRepositories({counted(5, 8)});
        QCOMPARE(tasks->text(), QStringLiteral("5/8"));
        QCOMPARE(tasks->accessibleName(), QStringLiteral("5 of 8 tasks done"));
        QCOMPARE(tasks->toolTip(), tasks->accessibleName());
        // A new count changes the line in place.
        list.setRepositories({counted(6, 9)});
        QCOMPARE(tasks->text(), QStringLiteral("6/9"));
        QVERIFY(!folder.isNull());
        foldTeam(&list);
        QCOMPARE(tasks->text(), QStringLiteral("6/9"));
        QVERIFY(tasks->isVisible());

        // The number stays whole beside the name and mark at every width.
        // A new name rebuilds the group, so the widgets are looked up again.
        // The default sidebar's list keeps the whole line in view, folded too.
        const auto lineFits = [&list] {
            auto* count = list.findChild<QWidget*>("productTeamTasks");
            auto* mark = teamMark(&list);
            return mark->isVisible() && !count->geometry().intersects(branch(&list)->geometry()) &&
                   !count->geometry().intersects(mark->geometry()) &&
                   mark->geometry().right() < count->parentWidget()->width();
        };
        const auto count = [&list] {
            return static_cast<SidebarTaskCount*>(list.findChild<QWidget*>("productTeamTasks"));
        };
        list.setRepositories({counted(128, 254, "A team with a very long name indeed")});
        list.resize(180, 800);
        QCoreApplication::processEvents();
        QCOMPARE(count()->text(), QStringLiteral("128/254"));
        QCOMPARE(count()->accessibleName(), QStringLiteral("128 of 254 tasks done"));
        QVERIFY(lineFits());

        const int narrowName = branch(&list)->width();

        // Room goes to the name; the count stays the bare number.
        list.resize(320, 800);
        list.setRepositories({counted(128, 254, "A team with a very long name indeed")});
        QCoreApplication::processEvents();
        QCOMPARE(count()->text(), QStringLiteral("128/254"));
        QVERIFY(branch(&list)->width() > narrowName);
        QVERIFY(lineFits());

        list.resize(160, 800);
        QCoreApplication::processEvents();
        QCOMPARE(list.width(), 160);
        QCOMPARE(count()->text(), QStringLiteral("128/254"));
        QVERIFY(lineFits());
    }
};

QTEST_MAIN(SidebarMembersTest)

#include "SidebarMembersTest.moc"
