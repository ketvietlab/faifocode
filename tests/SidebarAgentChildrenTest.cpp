// ADR 0143 §6: a conversation an agent job started is listed under the conversation that started
// it, two levels deep at most, with a fold that follows its live children. Run with
// QT_QPA_PLATFORM=offscreen.
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoSidebarTree.h"
#include "FaifoStyle.h"
#include "daemon/TestSettings.h"
#include "workspace/SidebarRepositoryList.h"

#include <QApplication>
#include <QLayout>
#include <QSettings>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode;

namespace {

QVariantMap conversation(const QString& id, const QString& owner = {}, const qint64 started = 0) {
    QVariantMap row{{"id", id},
                    {"sessionId", "s-" + id},
                    {"title", "Title " + id},
                    {"number", id.mid(1)},
                    {"path", "/repo"},
                    {"started", true},
                    {"lastTurnStartedAt", started}};
    if (!owner.isEmpty())
        row.insert("spawnedBy", QVariantMap{{"session_id", "s-" + owner}, {"context", "fresh"}});
    return row;
}

QStringList ids(const QVariantList& conversations) {
    QStringList result;
    for (const QVariant& value : conversations)
        result << value.toMap().value("id").toString();
    return result;
}

QVariantList childrenOf(const QVariantMap& owner) { return owner.value("agentChildren").toList(); }

// Owner c1 started c2, which started c3, which started c4; c5's owner is gone.
SidebarRepository family(const bool running) {
    QVariantMap child = conversation("c2", "c1", 30);
    child.insert("running", running);
    QVariantMap owner = conversation("c1", {}, 10);
    owner.insert("liveChildren", running ? 1 : 0);
    return {"/repo",
            "repo",
            true,
            {owner, child, conversation("c3", "c2", 20), conversation("c4", "c3", 40),
             conversation("c5", "gone", 5)}};
}

faifo::SidebarRow* row(QWidget* list, const QString& id) {
    for (auto* candidate : list->findChildren<faifo::SidebarRow*>("productConversationButton"))
        if (candidate->property("conversationId") == id)
            return candidate;
    return nullptr;
}

QWidget* blockOf(QWidget* list, const QString& ownerId) {
    for (auto* block : list->findChildren<QWidget*>("productAgentChildren"))
        if (block->property("ownerId") == ownerId)
            return block;
    return nullptr;
}

faifo::SidebarSectionLabel* labelOf(QWidget* block) {
    return block->findChild<faifo::SidebarSectionLabel*>("productAgentChildrenLabel",
                                                         Qt::FindDirectChildrenOnly);
}

QWidget* rowsOf(QWidget* block) {
    return block->findChild<QWidget*>("productAgentChildrenRows", Qt::FindDirectChildrenOnly);
}

} // namespace

class SidebarAgentChildrenTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        isolateTestSettings(QStringLiteral("SidebarAgentChildrenTest"));
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
    }

    void init() {
        QSettings().remove(QStringLiteral("sidebar"));
        faifo::Appearance::instance().setZoom(1.0);
    }

    void childrenNestUnderTheirOwnerTwoLevelsDeep() {
        QVector<SidebarRepository> repositories{family(true)};
        SidebarRepository& repository = repositories.first();
        repository.teams.append(
            {.id = "7",
             .name = "Shop",
             .members = {
                 QVariantMap{{"id", "c-lead"}, {"sessionId", "s-lead"}, {"title", "Lead"}}}});
        repository.conversations.append(conversation("c6", "lead", 50));
        // Owners that are each other's children: the one listed first is at the top.
        repository.conversations.append(conversation("c7", "c8", 1));
        repository.conversations.append(conversation("c8", "c7", 2));
        nestSidebarAgentChildren(repositories);
        // The top level keeps the order of turns started; a child is not listed there.
        QCOMPARE(ids(repositories.first().conversations), (QStringList{"c1", "c5", "c8"}));
        QCOMPARE(ids(childrenOf(repositories.first().conversations.last().toMap())),
                 QStringList{"c7"});
        const QVariantMap owner = repositories.first().conversations.first().toMap();
        QCOMPARE(ids(childrenOf(owner)), QStringList{"c2"});
        // Below the second level, descendants are listed at the second level.
        const QVariantMap child = childrenOf(owner).first().toMap();
        QCOMPARE(ids(childrenOf(child)), (QStringList{"c3", "c4"}));
        QVERIFY(childrenOf(childrenOf(child).first().toMap()).isEmpty());
        // A team member's children are under it, one level down.
        const QVariantMap lead = repositories.first().teams.first().members.first().toMap();
        QCOMPARE(ids(childrenOf(lead)), QStringList{"c6"});

        // Nesting what is nested gives the same tree.
        const auto once = repositories;
        nestSidebarAgentChildren(repositories);
        QVERIFY(repositories == once);
    }

    void aRunningChildIsShownUnderItsOwner() {
        SidebarRepositoryList list;
        list.resize(280, 800);
        list.setRepositories({family(true)});
        auto* owner = row(&list, "c1");
        QVERIFY(owner);
        QCOMPARE(owner->level(), 0);
        QCOMPARE(row(&list, "c2")->level(), 1);
        QCOMPARE(row(&list, "c3")->level(), 2);
        QCOMPARE(row(&list, "c4")->level(), 2);
        QCOMPARE(row(&list, "c5")->level(), 0);
        auto* held = list.findChild<faifo::SidebarTreeGuide*>("productRepositoryHeld");
        auto* block = blockOf(&list, "c1");
        QVERIFY(block);
        // Right under its owner's row.
        QCOMPARE(held->partsLayout()->indexOf(block), held->partsLayout()->indexOf(owner) + 1);
        auto* label = labelOf(block);
        QCOMPARE(label->text(), QStringLiteral("Running agents"));
        QCOMPARE(label->count(), 1);
        QCOMPARE(label->level(), 1);
        QVERIFY(rowsOf(block)->isVisibleTo(&list));
        QVERIFY(row(&list, "c2")->isVisibleTo(&list));
        // The running child's own children have ended: folded, with their count.
        auto* nested = blockOf(&list, "c2");
        QVERIFY(nested);
        QCOMPARE(labelOf(nested)->text(), QStringLiteral("Agents"));
        QCOMPARE(labelOf(nested)->count(), 2);
        QCOMPARE(labelOf(nested)->level(), 2);
        QVERIFY(!row(&list, "c4")->isVisibleTo(&list));
        labelOf(nested)->action()->click();
        QVERIFY(row(&list, "c4")->isVisibleTo(&list));
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        QVERIFY2(list.layoutProblems().isEmpty(), qPrintable(list.layoutProblems().join('\n')));
    }

    void endedChildrenFoldAndTheChosenFoldIsKept() {
        {
            SidebarRepositoryList list;
            list.resize(280, 800);
            list.setRepositories({family(false)});
            auto* block = blockOf(&list, "c1");
            QVERIFY(block);
            auto* label = labelOf(block);
            QCOMPARE(label->text(), QStringLiteral("Agents"));
            QCOMPARE(label->count(), 3);
            // All have ended: folded until the user opens them.
            QVERIFY(block->isVisibleTo(&list));
            QVERIFY(!rowsOf(block)->isVisibleTo(&list));
            auto* fold = label->action();
            QCOMPARE(fold->objectName(), QStringLiteral("productAgentChildrenFold"));
            QCOMPARE(fold->label(), QStringLiteral("Show the agents of #1"));
            fold->click();
            QVERIFY(rowsOf(block)->isVisibleTo(&list));
            QCOMPARE(fold->label(), QStringLiteral("Hide the agents of #1"));
        }
        // The choice is the user's from then on, also when a child runs again.
        SidebarRepositoryList list;
        list.resize(280, 800);
        list.setRepositories({family(false)});
        QVERIFY(rowsOf(blockOf(&list, "c1"))->isVisibleTo(&list));
        labelOf(blockOf(&list, "c1"))->action()->click();
        list.setRepositories({family(true)});
        QVERIFY(!rowsOf(blockOf(&list, "c1"))->isVisibleTo(&list));
    }

    void aFilterShowsAMatchingChildWithItsOwners() {
        SidebarRepositoryList list;
        list.resize(280, 800);
        list.setRepositories({family(false)});
        list.setFilterText(QStringLiteral("Title c3"));
        QVERIFY(row(&list, "c3")->isVisibleTo(&list));
        QVERIFY(row(&list, "c2")->isVisibleTo(&list));
        QVERIFY(row(&list, "c1")->isVisibleTo(&list));
        QVERIFY(!row(&list, "c4")->isVisibleTo(&list));
        // Only what matches is built while filtering.
        QVERIFY(row(&list, "c5") == nullptr || !row(&list, "c5")->isVisibleTo(&list));
        list.setFilterText({});
        QVERIFY(row(&list, "c5")->isVisibleTo(&list));
        QVERIFY(!rowsOf(blockOf(&list, "c1"))->isVisibleTo(&list));
    }
};

QTEST_MAIN(SidebarAgentChildrenTest)
#include "SidebarAgentChildrenTest.moc"
