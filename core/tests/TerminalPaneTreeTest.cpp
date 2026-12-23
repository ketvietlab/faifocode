#include "terminal_app/panes/TerminalPaneTree.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

namespace faifocode {

namespace {

using Direction = TerminalPaneTree::Direction;

constexpr QRect area{0, 0, 801, 601};
constexpr int line = 1;
constexpr QSize minimum{100, 50};

QJsonObject parsed(const char* json) { return QJsonDocument::fromJson(json).object(); }

} // namespace

class TerminalPaneTreeTest final : public QObject {
    Q_OBJECT

  private slots:
    void splitsWithTheSpecOfTheSource();
    void splittingTheSameWayAddsASibling();
    void geometryFillsTheArea();
    void removingGivesTheRoomToTheNeighbour();
    void removingJoinsSplitsOfTheSameOrientation();
    void movesFocusByPlace();
    void movesDividersWithinTheMinimum();
    void zoomShowsOnePane();
    void stopsAtTheLargestNumberOfPanes();
    void readsBackWhatItWrote();
    void repairsDamagedLayouts_data();
    void repairsDamagedLayouts();
    void refusesLayoutsItCannotRead();
};

void TerminalPaneTreeTest::splitsWithTheSpecOfTheSource() {
    const TerminalPaneSpec spec{QStringLiteral("/tmp"), QStringLiteral("review")};
    TerminalPaneTree tree(spec);
    const int first = tree.focusedPane();
    const int second = tree.split(first, Qt::Horizontal);
    QCOMPARE(tree.panes(), (QList<int>{first, second}));
    QCOMPARE(tree.focusedPane(), second);
    QCOMPARE(tree.spec(second), spec);
    QCOMPARE(tree.split(1234, Qt::Horizontal), TerminalPaneTree::noPane);
}

void TerminalPaneTreeTest::splittingTheSameWayAddsASibling() {
    TerminalPaneTree tree;
    const int first = tree.focusedPane();
    const int last = tree.split(first, Qt::Horizontal);
    const int middle = tree.split(first, Qt::Horizontal);
    QCOMPARE(tree.panes(), (QList<int>{first, middle, last}));
    const auto dividers = tree.dividers(area, line);
    QCOMPARE(dividers.size(), 2);
    QCOMPARE(dividers.at(0).split, dividers.at(1).split);
    // Only the pane that was split gave up room.
    const auto rects = tree.geometry(area, line);
    QVERIFY(qAbs(rects.value(last).width() - 400) <= 1);
    QVERIFY(qAbs(rects.value(first).width() - 200) <= 1);
}

void TerminalPaneTreeTest::geometryFillsTheArea() {
    TerminalPaneTree tree;
    const int left = tree.focusedPane();
    const int top = tree.split(left, Qt::Horizontal);
    const int bottom = tree.split(top, Qt::Vertical);
    const auto rects = tree.geometry(area, line);
    QCOMPARE(rects.value(left), QRect(0, 0, 400, 601));
    QCOMPARE(rects.value(top), QRect(401, 0, 400, 300));
    QCOMPARE(rects.value(bottom), QRect(401, 301, 400, 300));
    for (const int width : {7, 333, 1000}) {
        int covered = 0;
        const QRect odd(3, 5, width, 200);
        for (const QRect& rect : tree.geometry(odd, line)) {
            QVERIFY(rect.isEmpty() || odd.contains(rect));
            covered += rect.width() * rect.height();
        }
        for (const auto& divider : tree.dividers(odd, line))
            covered += divider.rect.width() * divider.rect.height();
        QCOMPARE(covered, odd.width() * odd.height());
    }
}

void TerminalPaneTreeTest::removingGivesTheRoomToTheNeighbour() {
    TerminalPaneTree tree;
    const int first = tree.focusedPane();
    const int second = tree.split(first, Qt::Horizontal);
    QVERIFY(tree.remove(second));
    QCOMPARE(tree.focusedPane(), first);
    QCOMPARE(tree.geometry(area, line).value(first), area);
    QVERIFY(!tree.remove(first));
    QCOMPARE(tree.panes(), QList<int>{first});

    // Closing another pane than the focused one leaves the focus alone.
    const int third = tree.split(first, Qt::Vertical);
    QVERIFY(tree.remove(first));
    QCOMPARE(tree.focusedPane(), third);
}

void TerminalPaneTreeTest::removingJoinsSplitsOfTheSameOrientation() {
    TerminalPaneTree tree;
    const int left = tree.focusedPane();
    const int top = tree.split(left, Qt::Horizontal);
    const int bottom = tree.split(top, Qt::Vertical);
    const int beside = tree.split(top, Qt::Horizontal);
    QCOMPARE(tree.panes(), (QList<int>{left, top, beside, bottom}));
    // Without the pane below, the three that remain are one row.
    QVERIFY(tree.remove(bottom));
    const auto dividers = tree.dividers(area, line);
    QCOMPARE(dividers.size(), 2);
    QCOMPARE(dividers.at(0).split, dividers.at(1).split);
    const auto rects = tree.geometry(area, line);
    QVERIFY(qAbs(rects.value(left).width() - 400) <= 1);
    QVERIFY(qAbs(rects.value(top).width() - 200) <= 1);
}

void TerminalPaneTreeTest::movesFocusByPlace() {
    TerminalPaneTree tree;
    const int left = tree.focusedPane();
    const int top = tree.split(left, Qt::Horizontal);
    const int bottom = tree.split(top, Qt::Vertical);
    const auto next = [&tree](const int pane, const Direction direction) {
        return tree.neighbour(pane, direction, area, line);
    };
    QCOMPARE(next(top, Direction::Down), bottom);
    QCOMPARE(next(bottom, Direction::Up), top);
    QCOMPARE(next(bottom, Direction::Left), left);
    QCOMPARE(next(left, Direction::Left), TerminalPaneTree::noPane);
    QCOMPARE(next(left, Direction::Up), TerminalPaneTree::noPane);
    // The longest shared edge wins.
    const auto dividers = tree.dividers(area, line);
    const auto stacked = std::find_if(dividers.begin(), dividers.end(), [](const auto& divider) {
        return divider.orientation == Qt::Vertical;
    });
    QVERIFY(stacked != dividers.end());
    tree.moveDivider(stacked->split, stacked->index, 150, area, line, minimum);
    QCOMPARE(next(left, Direction::Right), bottom);
}

void TerminalPaneTreeTest::movesDividersWithinTheMinimum() {
    TerminalPaneTree tree;
    const int first = tree.focusedPane();
    const int second = tree.split(first, Qt::Horizontal);
    const auto divider = tree.dividers(area, line).first();
    const auto widthAfter = [&](const int position) {
        tree.moveDivider(divider.split, divider.index, position, area, line, minimum);
        return tree.geometry(area, line).value(first).width();
    };
    QCOMPARE(widthAfter(250), 250);
    QCOMPARE(widthAfter(-40), minimum.width());
    QCOMPARE(widthAfter(5000), 800 - minimum.width());
    QCOMPARE(tree.geometry(area, line).value(second).width(), minimum.width());

    // Two panes side by side in the right half need twice the minimum.
    tree.moveDivider(divider.split, divider.index, 400, area, line, minimum);
    const int below = tree.split(second, Qt::Vertical);
    tree.split(below, Qt::Horizontal);
    tree.moveDivider(divider.split, divider.index, 5000, area, line, minimum);
    for (const QRect& rect : tree.geometry(area, line))
        QVERIFY(rect.width() >= minimum.width());
}

void TerminalPaneTreeTest::zoomShowsOnePane() {
    TerminalPaneTree tree;
    const int first = tree.focusedPane();
    tree.setZoomed(true);
    QVERIFY(!tree.isZoomed());
    const int second = tree.split(first, Qt::Horizontal);
    const auto before = tree.geometry(area, line);
    tree.setZoomed(true);
    QCOMPARE(tree.geometry(area, line), (QHash<int, QRect>{{second, area}}));
    QVERIFY(tree.dividers(area, line).isEmpty());
    tree.setZoomed(false);
    QCOMPARE(tree.geometry(area, line), before);
    tree.setZoomed(true);
    tree.setFocusedPane(first);
    QVERIFY(!tree.isZoomed());
}

void TerminalPaneTreeTest::stopsAtTheLargestNumberOfPanes() {
    TerminalPaneTree tree;
    for (int count = 1; count < TerminalPaneTree::maximumPanes; ++count)
        QVERIFY(tree.split(tree.focusedPane(), count % 2 == 0 ? Qt::Horizontal : Qt::Vertical) !=
                TerminalPaneTree::noPane);
    QCOMPARE(tree.split(tree.focusedPane(), Qt::Horizontal), TerminalPaneTree::noPane);
    QCOMPARE(tree.panes().size(), TerminalPaneTree::maximumPanes);
    // The deepest layout the app can make must read back.
    const auto copy = TerminalPaneTree::fromJson(tree.toJson());
    QVERIFY(copy.has_value());
    QCOMPARE(copy->toJson(), tree.toJson());
}

void TerminalPaneTreeTest::readsBackWhatItWrote() {
    TerminalPaneTree tree({QStringLiteral("/tmp"), QStringLiteral("standard")});
    const int left = tree.focusedPane();
    const int top = tree.split(left, Qt::Horizontal);
    const int bottom = tree.split(top, Qt::Vertical);
    tree.setSpec(bottom, {QStringLiteral("/usr"), QStringLiteral("dev-server")});
    const auto divider = tree.dividers(area, line).first();
    tree.moveDivider(divider.split, divider.index, 267, area, line, minimum);
    tree.setFocusedPane(top);
    tree.setZoomed(true);

    // Through text, as a settings file keeps it.
    const QByteArray text = QJsonDocument(tree.toJson()).toJson();
    auto copy = TerminalPaneTree::fromJson(QJsonDocument::fromJson(text).object());
    QVERIFY(copy.has_value());
    QCOMPARE(copy->toJson(), tree.toJson());
    QVERIFY(copy->isZoomed());
    const QList<int> panes = copy->panes();
    QCOMPARE(panes.size(), 3);
    QCOMPARE(copy->focusedPane(), panes.at(1));
    QCOMPARE(copy->spec(panes.at(2)),
             (TerminalPaneSpec{QStringLiteral("/usr"), QStringLiteral("dev-server")}));
    copy->setZoomed(false);
    tree.setZoomed(false);
    QCOMPARE(copy->geometry(area, line).value(panes.at(0)), tree.geometry(area, line).value(left));
    QCOMPARE(copy->geometry(area, line).value(panes.at(2)),
             tree.geometry(area, line).value(bottom));
}

void TerminalPaneTreeTest::repairsDamagedLayouts_data() {
    QTest::addColumn<QByteArray>("json");
    QTest::addColumn<int>("panes");
    QTest::newRow("shares missing")
        << QByteArray(R"({"version":1,"root":{"split":"right","panes":[{"directory":"/a"},)"
                      R"({"directory":"/b"}]}})")
        << 2;
    QTest::newRow("shares that do not add up")
        << QByteArray(R"({"version":1,"root":{"split":"down","panes":[)"
                      R"({"directory":"/a","share":-3},{"directory":"/b","share":9}]}})")
        << 2;
    QTest::newRow("entries that are no pane")
        << QByteArray(R"({"version":1,"focused":7,"zoomed":true,"root":{"split":"right",)"
                      R"("panes":[5,null,{"directory":"/a"},{"split":"down","panes":[]}]}})")
        << 1;
    QTest::newRow("splits nested in the same orientation")
        << QByteArray(R"({"version":1,"root":{"split":"right","panes":[{"directory":"/a"},)"
                      R"({"split":"right","panes":[{"directory":"/b"},{"directory":"/c"}]}]}})")
        << 3;
}

void TerminalPaneTreeTest::repairsDamagedLayouts() {
    QFETCH(QByteArray, json);
    QFETCH(int, panes);
    const auto tree = TerminalPaneTree::fromJson(parsed(json.constData()));
    QVERIFY(tree.has_value());
    QCOMPARE(tree->panes().size(), panes);
    QVERIFY(tree->contains(tree->focusedPane()));
    QVERIFY(panes > 1 || !tree->isZoomed());
    for (const QRect& rect : tree->geometry(area, line))
        QVERIFY(!rect.isEmpty());
    for (const auto& divider : tree->dividers(area, line))
        QCOMPARE(divider.split, tree->dividers(area, line).first().split);
}

void TerminalPaneTreeTest::refusesLayoutsItCannotRead() {
    QVERIFY(!TerminalPaneTree::fromJson({}).has_value());
    QVERIFY(!TerminalPaneTree::fromJson(parsed(R"({"version":2,"root":{"directory":"/a"}})"))
                 .has_value());
    QVERIFY(
        !TerminalPaneTree::fromJson(parsed(R"({"version":1,"root":{"panes":[]}})")).has_value());

    // More panes than the app allows: the first ones are kept.
    QJsonArray many;
    for (int index = 0; index < 100; ++index)
        many.append(QJsonObject{{QStringLiteral("directory"), QStringLiteral("/a")}});
    const auto tree = TerminalPaneTree::fromJson(
        {{QStringLiteral("version"), 1},
         {QStringLiteral("root"), QJsonObject{{QStringLiteral("split"), QStringLiteral("right")},
                                              {QStringLiteral("panes"), many}}}});
    QVERIFY(tree.has_value());
    QCOMPARE(tree->panes().size(), TerminalPaneTree::maximumPanes);
}

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::TerminalPaneTreeTest)

#include "TerminalPaneTreeTest.moc"
