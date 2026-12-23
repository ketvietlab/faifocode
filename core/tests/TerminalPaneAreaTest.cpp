#include "terminal_app/panes/TerminalPaneArea.h"

#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QApplication>
#include <QDir>
#include <QSignalSpy>
#include <QtTest>

#include <memory>

namespace faifocode {

namespace {

// Counts what a widget paints.
class PaintCounter final : public QObject {
  public:
    explicit PaintCounter(QWidget* widget) : QObject(widget) { widget->installEventFilter(this); }
    int count{0};

  protected:
    bool eventFilter(QObject*, QEvent* event) override {
        count += event->type() == QEvent::Paint ? 1 : 0;
        return false;
    }
};

TerminalPaneArea::Hooks hooks() {
    return {[](const TerminalPaneSpec& spec, QWidget* parent) {
                auto* tab = new TerminalTab(spec.directory, {}, parent);
                tab->setProperty("profileId", spec.profileId);
                return tab;
            },
            [](const TerminalTab& pane) {
                return TerminalPaneSpec{pane.workingDirectory(),
                                        pane.property("profileId").toString()};
            }};
}

std::unique_ptr<TerminalPaneArea> shownArea() {
    auto area = std::make_unique<TerminalPaneArea>(
        hooks(), TerminalPaneSpec{QDir::rootPath(), QStringLiteral("review")});
    area->resize(900, 600);
    area->show();
    area->activateWindow();
    area->start();
    return area;
}

TerminalSession* sessionOf(TerminalTab* pane) { return pane->findChild<TerminalSession*>(); }

} // namespace

class TerminalPaneAreaTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void aSinglePaneFillsTheTab();
    void splittingStartsItsOwnSession();
    void refusesToSplitWithoutRoom();
    void focusFollowsClicksAndDirections();
    void draggingTheDividerResizesBothSides();
    void closingFocusesTheNeighbour();
    void hiddenPanesDoNotRepaint();
    void zoomKeepsTheSizeOfHiddenSessions();
    void sessionsStartingBehindAZoomedPaneKeepTheZoom();
    void rebuildsASavedLayout();
};

void TerminalPaneAreaTest::initTestCase() {
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifo::Style::install(*qApp);
}

void TerminalPaneAreaTest::aSinglePaneFillsTheTab() {
    const auto area = shownArea();
    QCOMPARE(area->panes().size(), 1);
    QCOMPARE(area->focusedPane()->geometry(), area->rect());
    QVERIFY(!area->closePane(area->focusedPane()));
    QCOMPARE(area->panes().size(), 1);
}

void TerminalPaneAreaTest::splittingStartsItsOwnSession() {
    const auto area = shownArea();
    TerminalTab* first = area->focusedPane();
    QSignalSpy focused(area.get(), &TerminalPaneArea::focusedPaneChanged);
    TerminalTab* second = area->split(Qt::Horizontal);
    QVERIFY(second != nullptr);
    QCOMPARE(focused.size(), 1);
    QCOMPARE(area->focusedPane(), second);
    QCOMPARE(second->workingDirectory(), first->workingDirectory());
    QCOMPARE(second->property("profileId").toString(), QStringLiteral("review"));
    QVERIFY(sessionOf(first) != sessionOf(second));
    QTRY_VERIFY(first->isRunning() && second->isRunning());
    QVERIFY(first->geometry().right() < second->geometry().left());

    TerminalTab* third = area->split(Qt::Vertical);
    QVERIFY(third != nullptr);
    QVERIFY(second->geometry().bottom() < third->geometry().top());
    QCOMPARE(area->panes(), (QList<TerminalTab*>{first, second, third}));
}

void TerminalPaneAreaTest::refusesToSplitWithoutRoom() {
    const auto area = shownArea();
    area->resize(150, 90);
    QCOMPARE(area->split(Qt::Horizontal), nullptr);
    QCOMPARE(area->split(Qt::Vertical), nullptr);
    QCOMPARE(area->panes().size(), 1);
}

void TerminalPaneAreaTest::focusFollowsClicksAndDirections() {
    const auto area = shownArea();
    QVERIFY(QTest::qWaitForWindowActive(area.get()));
    TerminalTab* left = area->focusedPane();
    TerminalTab* right = area->split(Qt::Horizontal);
    // A starting terminal takes the focus; let both settle first.
    QTRY_VERIFY(left->isRunning() && right->isRunning());
    QTRY_VERIFY(right->view()->hasFocus());

    area->focusNeighbour(TerminalPaneTree::Direction::Left);
    QCOMPARE(area->focusedPane(), left);
    QVERIFY(left->view()->hasFocus());
    area->focusNeighbour(TerminalPaneTree::Direction::Left);
    QCOMPARE(area->focusedPane(), left);

    QTest::mouseClick(right->view()->viewport(), Qt::LeftButton);
    QCOMPARE(area->focusedPane(), right);
    // The search field of a pane belongs to it.
    left->view()->openSearch();
    QCOMPARE(area->focusedPane(), left);
}

void TerminalPaneAreaTest::draggingTheDividerResizesBothSides() {
    const auto area = shownArea();
    TerminalTab* left = area->focusedPane();
    TerminalTab* right = area->split(Qt::Horizontal);
    auto* handle = area->findChild<QWidget*>(QStringLiteral("terminalPaneDivider"));
    QVERIFY(handle != nullptr && handle->isVisible());
    const int before = left->width();
    const int total = left->width() + right->width();
    const int columns = sessionOf(left)->columns();

    const QPoint grip = handle->rect().center();
    QTest::mousePress(handle, Qt::LeftButton, {}, grip);
    QMouseEvent move(QEvent::MouseMove, grip + QPoint(-120, 0),
                     handle->mapToGlobal(grip + QPoint(-120, 0)), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(handle, &move);
    QTest::mouseRelease(handle, Qt::LeftButton);

    QCOMPARE(left->width(), before - 120);
    QCOMPARE(left->width() + right->width(), total);
    QVERIFY(sessionOf(left)->columns() < columns);
}

void TerminalPaneAreaTest::closingFocusesTheNeighbour() {
    const auto area = shownArea();
    TerminalTab* first = area->focusedPane();
    TerminalTab* second = area->split(Qt::Horizontal);
    QSignalSpy focused(area.get(), &TerminalPaneArea::focusedPaneChanged);
    QVERIFY(area->closePane(second));
    QCOMPARE(focused.size(), 1);
    QCOMPARE(area->focusedPane(), first);
    QCOMPARE(first->geometry(), area->rect());
    QVERIFY(!area->closePane(first));
}

void TerminalPaneAreaTest::hiddenPanesDoNotRepaint() {
    const auto area = shownArea();
    TerminalTab* hidden = area->focusedPane();
    TerminalTab* shown = area->split(Qt::Horizontal);
    QTRY_VERIFY(hidden->isRunning() && shown->isRunning());
    area->setZoomed(true);
    QVERIFY(!hidden->isVisible());
    QCOMPARE(shown->geometry(), area->rect());

    PaintCounter hiddenPaints(hidden->view()->viewport());
    PaintCounter shownPaints(shown->view()->viewport());
    for (int step = 0; step < 10; ++step) {
        sessionOf(hidden)->feedOutput("output\r\n");
        sessionOf(shown)->feedOutput("output\r\n");
        QTest::qWait(20);
    }
    QTRY_VERIFY(shownPaints.count > 0);
    QCOMPARE(hiddenPaints.count, 0);

    // What it received meanwhile is there once it shows again.
    area->setZoomed(false);
    QTRY_VERIFY(hiddenPaints.count > 0);
    QVERIFY(hidden->view()->visibleText().contains(QStringLiteral("output")));
}

void TerminalPaneAreaTest::zoomKeepsTheSizeOfHiddenSessions() {
    const auto area = shownArea();
    TerminalTab* hidden = area->focusedPane();
    TerminalTab* shown = area->split(Qt::Horizontal);
    const QRect place = shown->geometry();
    const int columns = sessionOf(hidden)->columns();
    QSignalSpy arranged(area.get(), &TerminalPaneArea::arrangementChanged);
    area->setZoomed(true);
    area->setZoomed(true);
    QCOMPARE(arranged.size(), 1);
    QVERIFY(sessionOf(shown)->columns() > columns);
    QCOMPARE(sessionOf(hidden)->columns(), columns);
    area->setZoomed(false);
    QCOMPARE(shown->geometry(), place);

    // Moving to a hidden neighbour shows all panes again.
    area->setZoomed(true);
    area->focusNeighbour(TerminalPaneTree::Direction::Left);
    QVERIFY(!area->isZoomed());
    QCOMPARE(area->focusedPane(), hidden);
    QVERIFY(hidden->isVisible());
}

void TerminalPaneAreaTest::sessionsStartingBehindAZoomedPaneKeepTheZoom() {
    const auto area = shownArea();
    QVERIFY(QTest::qWaitForWindowActive(area.get()));
    TerminalTab* hidden = area->split(Qt::Horizontal);
    TerminalTab* zoomed = area->split(Qt::Vertical);
    // None of the shells runs yet, and each takes the focus when it starts.
    area->setZoomed(true);
    QTRY_VERIFY(hidden->isRunning() && zoomed->isRunning());
    QVERIFY(area->isZoomed());
    QCOMPARE(area->focusedPane(), zoomed);
    QVERIFY(zoomed->view()->hasFocus());
}

void TerminalPaneAreaTest::rebuildsASavedLayout() {
    const auto area = shownArea();
    area->split(Qt::Horizontal);
    area->split(Qt::Vertical);
    area->focusNeighbour(TerminalPaneTree::Direction::Up);
    area->panes().at(2)->setProperty("profileId", QStringLiteral("dev-server"));
    const QJsonObject saved = area->layout().toJson();

    const auto tree = TerminalPaneTree::fromJson(saved);
    QVERIFY(tree.has_value());
    TerminalPaneArea copy(hooks(), *tree);
    copy.resize(area->size());
    copy.show();
    copy.start();
    QCOMPARE(copy.layout().toJson(), saved);
    QCOMPARE(copy.panes().size(), 3);
    QCOMPARE(copy.focusedPane(), copy.panes().at(1));
    for (qsizetype index = 0; index < 3; ++index) {
        QCOMPARE(copy.panes().at(index)->geometry(), area->panes().at(index)->geometry());
        QTRY_VERIFY(copy.panes().at(index)->isRunning());
    }
    QCOMPARE(copy.focusedPane(), copy.panes().at(1));
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalPaneAreaTest)

#include "TerminalPaneAreaTest.moc"
