// Several conversations and teams selected together in the sidebar: ⌘-click, Shift-click,
// Escape, the selection's context menu, what Archive and Delete do to each, and removing a
// worktree with changes only when the user says so. Run with QT_QPA_PLATFORM=offscreen.
#include "FaifoDialog.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "LinkedWorktreeRemoval.h"
#include "daemon/TestSettings.h"
#include "teams/SidebarBulkActions.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QApplication>
#include <QJsonArray>
#include <QLabel>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap conversation(const QString& id, const QString& role = {}, bool selected = false) {
    QVariantMap row{{"id", id},        {"sessionId", "s-" + id}, {"title", id},
                    {"path", "/repo"}, {"started", true},        {"selected", selected}};
    if (!role.isEmpty())
        row.insert("teamRole", role);
    return row;
}

SidebarRepository repository() {
    SidebarRepository result{"/repo", "repo", true,
                             QVariantList{conversation("a", {}, true), conversation("b"),
                                          conversation("c"), conversation("d")}};
    result.teams.append(
        {.id = "7",
         .name = "Shop",
         .members = {conversation("lead", "leader"), conversation("dev", "developer")}});
    return result;
}

faifo::SidebarRow* row(QWidget* list, const QString& id) {
    for (auto* candidate : list->findChildren<faifo::SidebarRow*>())
        if (candidate->property("conversationId").toString() == id)
            return candidate;
    return nullptr;
}

faifo::SidebarTeamBranch* branch(QWidget* list) {
    return list->findChild<faifo::SidebarTeamBranch*>();
}

QJsonObject team() {
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", "/repo"},
            {"members", QJsonArray{QJsonObject{{"session_id", "s-lead"}, {"role", "leader"}},
                                   QJsonObject{{"session_id", "s-dev"}, {"role", "developer"}}}},
            {"tasks", QJsonArray{QJsonObject{{"state", "done"}, {"worktree", "/repo-t1"}}}}};
}

QHash<QString, QVariantList> listed(bool devRunning = false) {
    QVariantMap dev{{"id", "dev"}, {"sessionId", "s-dev"}, {"running", devRunning}};
    return {{"/repo",
             {QVariantMap{{"id", "a"}, {"sessionId", "s-a"}},
              QVariantMap{{"id", "b"}, {"sessionId", "s-b"}},
              QVariantMap{{"id", "lead"}, {"sessionId", "s-lead"}}, dev}}};
}

QVariantList selected(const QStringList& ids) {
    QVariantList result;
    for (const QString& id : ids)
        result.append(QVariantMap{{"path", "/repo"},
                                  {"id", id},
                                  {"sessionId", "s-" + id},
                                  {"teamRole", id == "lead" ? "leader" : QString()}});
    return result;
}

bool runGit(const QString& directory, const QStringList& arguments) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("git"), arguments);
    return process.waitForFinished(30000) && process.exitCode() == 0;
}

} // namespace

class SidebarMultiSelectTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        isolateTestSettings(QStringLiteral("SidebarMultiSelectTest"));
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }

    // ⌘-click adds to what is open and toggles; Shift-click takes every row shown between the
    // last one clicked and this one; neither opens a conversation. A plain click clears.
    void modifierClicksSelectWithoutOpening() {
        QWidget window;
        auto* list = new SidebarRepositoryList(&window);
        // The team's developer is among the rows a Shift-click takes.
        QSettings().setValue("sidebar/expandedTeamMembers", QStringList{"/repo\n7"});
        list->setRepositories({repository()});
        QSettings().remove("sidebar/expandedTeamMembers");
        window.resize(280, 600);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QSignalSpy opened(list, &SidebarRepositoryList::conversationRequested);

        QTest::mouseClick(row(list, "c"), Qt::LeftButton, Qt::ControlModifier);
        QCOMPARE(list->selectedKeys(), (QStringList{"c:a", "c:c"}));
        QVERIFY(row(list, "c")->isChecked());
        QTest::mouseClick(row(list, "a"), Qt::LeftButton, Qt::ControlModifier);
        QCOMPARE(list->selectedKeys(), QStringList{"c:c"});
        QVERIFY(row(list, "a")->isChecked()); // still the open conversation

        // From the last row ⌘-clicked, "a", whatever it did to it.
        QTest::mouseClick(row(list, "d"), Qt::LeftButton, Qt::ShiftModifier);
        QCOMPARE(list->selectedKeys(), (QStringList{"c:a", "c:b", "c:c", "c:d"}));
        // The team is shown above the repository's own conversations; the anchor stays.
        QTest::mouseClick(branch(list)->nameButton(), Qt::LeftButton, Qt::ShiftModifier);
        QCOMPARE(list->selectedKeys(), (QStringList{"t:7", "c:lead", "c:dev", "c:a"}));
        QVERIFY(branch(list)->isSelected());
        QCOMPARE(opened.count(), 0);

        QTest::mouseClick(row(list, "b"), Qt::LeftButton);
        QVERIFY(list->selectedKeys().isEmpty());
        QVERIFY(!branch(list)->isSelected());
        QCOMPARE(opened.count(), 1);
    }

    void escapeClearsTheSelection() {
        QWidget window;
        auto* list = new SidebarRepositoryList(&window);
        list->setRepositories({repository()});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::mouseClick(row(list, "b"), Qt::LeftButton, Qt::ControlModifier);
        QCOMPARE(list->selectedKeys().size(), 2);
        QTest::keyClick(row(list, "b"), Qt::Key_Escape);
        QVERIFY(list->selectedKeys().isEmpty());
        QVERIFY(!row(list, "b")->isChecked());
    }

    // A context menu on a selected row is the selection's; on any other row it is that row's,
    // and the selection goes.
    void theSelectionsMenuCoversEveryItem() {
        QWidget window;
        auto* list = new SidebarRepositoryList(&window);
        list->setRepositories({repository()});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QSignalSpy selectionMenu(list, &SidebarRepositoryList::selectionContextMenuRequested);
        QSignalSpy rowMenu(list, &SidebarRepositoryList::conversationContextMenuRequested);
        QTest::mouseClick(row(list, "b"), Qt::LeftButton, Qt::ControlModifier);
        QTest::mouseClick(branch(list)->nameButton(), Qt::LeftButton, Qt::ControlModifier);

        emit branch(list)->nameButton()->customContextMenuRequested({});
        QCOMPARE(selectionMenu.count(), 1);
        const QVariantList conversations = selectionMenu.at(0).at(0).toList();
        QCOMPARE(conversations.size(), 2);
        QCOMPARE(conversations.at(0).toMap().value("id").toString(), QStringLiteral("a"));
        QCOMPARE(conversations.at(1).toMap().value("path").toString(), QStringLiteral("/repo"));
        QCOMPARE(selectionMenu.at(0).at(1).toStringList(), QStringList{"7"});
        QCOMPARE(rowMenu.count(), 0);

        emit row(list, "d")->customContextMenuRequested({});
        QCOMPARE(rowMenu.count(), 1);
        QVERIFY(list->selectedKeys().isEmpty());
    }

    // Delete leaves every leader; a selected team's conversations are counted once.
    void deleteKeepsLeaders() {
        const BulkSelection selection =
            bulkSelection(selected({"a", "lead", "dev"}), {team()}, listed());
        QCOMPARE(selection.conversations.size(), 1); // lead and dev are the team's
        QCOMPARE(selection.teams.first().taskWorktrees, QStringList{"/repo-t1"});
        const BulkPlan plan = bulkPlan(selection, BulkAction::Delete);
        QCOMPARE(plan.remove, (QList<QPair<QString, QString>>{{"/repo", "a"}, {"/repo", "dev"}}));
        QCOMPARE(plan.leadersKept, 1);
        QVERIFY(plan.deletedTeams.isEmpty());

        const BulkPlan alone =
            bulkPlan(bulkSelection(selected({"lead", "b"}), {}, listed()), BulkAction::Delete);
        QCOMPARE(alone.remove, (QList<QPair<QString, QString>>{{"/repo", "b"}}));
        QCOMPARE(alone.leadersKept, 1);
    }

    // Archive archives a loose conversation and deletes a team with all its conversations.
    void archiveDeletesTeamsWithTheirLeaders() {
        const BulkPlan plan =
            bulkPlan(bulkSelection(selected({"b"}), {team()}, listed()), BulkAction::Archive);
        QCOMPARE(plan.archive, (QList<QPair<QString, QString>>{{"/repo", "b"}}));
        QCOMPARE(plan.deletedTeams, QStringList{"7"});
        QCOMPARE(plan.remove,
                 (QList<QPair<QString, QString>>{{"/repo", "lead"}, {"/repo", "dev"}}));
        QCOMPARE(plan.running, 0);
    }

    void theConfirmationOffersForceOnlyForTeams() {
        QWidget anchor;
        const BulkPlan teams = bulkPlan(bulkSelection({}, {team()}, listed()), BulkAction::Archive);
        std::unique_ptr<faifo::Dialog> archive(
            bulkActionConfirmation(&anchor, BulkAction::Archive, teams));
        auto* force = archive->findChild<QAbstractButton*>("bulkForceWorktrees");
        QVERIFY(force != nullptr && !force->isChecked());
        QVERIFY(!discardsWorktreeChanges(archive.get()));
        force->setChecked(true);
        QVERIFY(discardsWorktreeChanges(archive.get()));
        QVERIFY(archive->findChild<QAbstractButton*>("sidebarBulkActionAccept"));

        QVERIFY(archive->findChild<QLabel*>("sidebarBulkActionText")
                    ->text()
                    .contains("included, and its worktrees."));

        // T-12: a Linux machine's daemon removes only the worktrees of done tasks, so a team with
        // an open task and a done one is told which stay.
        QJsonObject mixed = team();
        QJsonArray tasks = mixed.value("tasks").toArray();
        tasks.append(QJsonObject{{"state", "in_progress"}, {"worktree", "/repo-t2"}});
        mixed.insert("tasks", tasks);
        std::unique_ptr<faifo::Dialog> machine(bulkActionConfirmation(
            &anchor, BulkAction::Archive,
            bulkPlan(bulkSelection({}, {mixed}, listed()), BulkAction::Archive), true));
        QVERIFY(!machine->findChild<QAbstractButton*>("bulkForceWorktrees"));
        const QString text = machine->findChild<QLabel*>("sidebarBulkActionText")->text();
        QVERIFY2(text.contains("the worktrees of its done tasks."), qPrintable(text));
        QVERIFY2(text.contains("Every other worktree stays on the machine: those of tasks that "
                               "are not done, the members' own,"),
                 qPrintable(text));

        std::unique_ptr<faifo::Dialog> remove(bulkActionConfirmation(
            &anchor, BulkAction::Delete,
            bulkPlan(bulkSelection(selected({"a", "b"}), {}, listed()), BulkAction::Delete)));
        QVERIFY(!remove->findChild<QAbstractButton*>("bulkForceWorktrees"));

        // A running member blocks the action: nothing to accept.
        const BulkPlan running =
            bulkPlan(bulkSelection({}, {team()}, listed(true)), BulkAction::Archive);
        QCOMPARE(running.running, 1);
        std::unique_ptr<faifo::Dialog> blocked(
            bulkActionConfirmation(&anchor, BulkAction::Archive, running));
        QVERIFY(!blocked->findChild<QAbstractButton*>("sidebarBulkActionAccept"));
    }

    // A worktree with changes stays unless the removal discards them; a main checkout always.
    void aDirtyWorktreeIsRemovedOnlyWhenDiscarding() {
        QTemporaryDir temp(QDir::tempPath() + "/kp-ms-XXXXXX");
        QVERIFY(temp.isValid());
        const QString repo = QDir(temp.path()).filePath("repo");
        const QString worktree = QDir(temp.path()).filePath("wt");
        QVERIFY(QDir().mkpath(repo));
        QVERIFY(runGit(repo, {"init", "-q", "-b", "main"}));
        QVERIFY(runGit(repo, {"-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q",
                              "--allow-empty", "-m", "init"}));
        QVERIFY(runGit(repo, {"worktree", "add", "-q", "-b", "feature", worktree}));
        QFile dirty(QDir(worktree).filePath("change.txt"));
        QVERIFY(dirty.open(QIODevice::WriteOnly));
        dirty.write("x");
        dirty.close();

        QVERIFY(!git::removeLinkedWorktree(repo, worktree).isEmpty());
        QVERIFY(QFileInfo::exists(worktree));
        QVERIFY(!git::removeLinkedWorktree(repo, repo, {}, git::IgnoredFiles::Keep, {},
                                           git::LocalChanges::Discard)
                     .isEmpty());
        QCOMPARE(git::removeLinkedWorktree(repo, worktree, {}, git::IgnoredFiles::Keep, {},
                                           git::LocalChanges::Discard),
                 QString());
        QVERIFY(!QFileInfo::exists(worktree));
    }
};

QTEST_MAIN(SidebarMultiSelectTest)
#include "SidebarMultiSelectTest.moc"
