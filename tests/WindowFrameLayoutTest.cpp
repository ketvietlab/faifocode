#include "ui/WindowFrameLayout.h"

#include <QTest>

using namespace faifocode;
using Kind = CaptionButton::Kind;

// What a window that draws its own frame works out without asking any platform.
class WindowFrameLayoutTest final : public QObject {
    Q_OBJECT

    // "IA|X": the buttons at the left, a bar, the buttons at the right.
    static QString spelled(const WindowButtonLayout& layout) {
        const auto letters = [](const QList<Kind>& kinds) {
            QString text;
            for (const Kind kind : kinds)
                text += kind == Kind::Minimize ? u'I' : kind == Kind::Maximize ? u'A' : u'X';
            return text;
        };
        return letters(layout.left) + u'|' + letters(layout.right);
    }

  private slots:
    void gnomeSettingsPlaceTheButtons_data() {
        QTest::addColumn<QString>("setting");
        QTest::addColumn<QString>("expected");
        QTest::newRow("GNOME's default") << "appmenu:close" << "|X";
        QTest::newRow("Ubuntu") << ":minimize,maximize,close" << "|IAX";
        QTest::newRow("left") << "close,minimize,maximize:" << "XIA|";
        QTest::newRow("both ends") << "close:minimize,maximize" << "X|IA";
        QTest::newRow("spacers and spaces") << "menu, close:spacer, maximize" << "X|A";
        QTest::newRow("no colon") << "close" << "X|";
        QTest::newRow("twice") << "close:close,maximize,maximize" << "X|A";
        QTest::newRow("none") << ":" << "|";
        QTest::newRow("empty") << "" << "|";
    }
    void gnomeSettingsPlaceTheButtons() {
        QFETCH(QString, setting);
        QFETCH(QString, expected);
        QCOMPARE(spelled(WindowButtonLayout::fromGnome(setting)), expected);
    }

    void kwinSettingsPlaceTheButtons_data() {
        QTest::addColumn<QByteArrayList>("files");
        QTest::addColumn<QString>("expected");
        const QByteArray group = "[org.kde.kdecoration2]\n";
        QTest::newRow("no file") << QByteArrayList{} << "|IAX";
        QTest::newRow("says nothing") << QByteArrayList{"[Windows]\nButtonsOnRight=X\n"} << "|IAX";
        QTest::newRow("left") << QByteArrayList{group + "ButtonsOnLeft=XIA\nButtonsOnRight=HM\n"}
                              << "XIA|";
        QTest::newRow("no minimize") << QByteArrayList{group + "ButtonsOnRight=_AX\n"} << "|AX";
        QTest::newRow("nothing at the right")
            << QByteArrayList{group + "ButtonsOnLeft=X\nButtonsOnRight=\n"} << "X|";
        QTest::newRow("moved, default right")
            << QByteArrayList{group + "ButtonsOnLeft=X\n"} << "X|IA";
        QTest::newRow("the user's file first")
            << QByteArrayList{group + "ButtonsOnRight=X\n",
                              group + "ButtonsOnLeft=I\nButtonsOnRight=AX\n"}
            << "I|X";
        QTest::newRow("another group after")
            << QByteArrayList{group + "theme=Breeze\n[Other]\nButtonsOnRight=X\n"} << "|IAX";
    }
    void kwinSettingsPlaceTheButtons() {
        QFETCH(QByteArrayList, files);
        QFETCH(QString, expected);
        QCOMPARE(spelled(WindowButtonLayout::fromKWin(files)), expected);
    }

    void everyEdgeAndCornerResizes_data() {
        QTest::addColumn<QPoint>("point");
        QTest::addColumn<bool>("emptyBand");
        QTest::addColumn<Qt::Edges>("edges");
        const Qt::Edges none;
        const Qt::Edges topLeft = Qt::TopEdge | Qt::LeftEdge;
        const Qt::Edges topRight = Qt::TopEdge | Qt::RightEdge;
        const Qt::Edges bottomLeft = Qt::BottomEdge | Qt::LeftEdge;
        const Qt::Edges bottomRight = Qt::BottomEdge | Qt::RightEdge;
        QTest::newRow("left") << QPoint(0, 300) << false << Qt::Edges(Qt::LeftEdge);
        QTest::newRow("right") << QPoint(799, 300) << false << Qt::Edges(Qt::RightEdge);
        QTest::newRow("bottom") << QPoint(400, 599) << false << Qt::Edges(Qt::BottomEdge);
        QTest::newRow("top over empty band") << QPoint(400, 0) << true << Qt::Edges(Qt::TopEdge);
        QTest::newRow("top over a control") << QPoint(400, 0) << false << none;
        QTest::newRow("top left") << QPoint(0, 0) << true << topLeft;
        QTest::newRow("top left, along the top") << QPoint(10, 1) << true << topLeft;
        QTest::newRow("top left, down the side") << QPoint(1, 10) << true << topLeft;
        QTest::newRow("top right") << QPoint(799, 0) << true << topRight;
        QTest::newRow("top right over close") << QPoint(797, 3) << false << topRight;
        QTest::newRow("the rest of close") << QPoint(790, 3) << false << none;
        QTest::newRow("bottom left") << QPoint(0, 599) << false << bottomLeft;
        QTest::newRow("bottom right") << QPoint(799, 599) << false << bottomRight;
        QTest::newRow("bottom right, along the bottom") << QPoint(788, 598) << false << bottomRight;
        QTest::newRow("last pixel of the edge")
            << QPoint(4, 300) << false << Qt::Edges(Qt::LeftEdge);
        QTest::newRow("just inside") << QPoint(5, 300) << true << none;
        QTest::newRow("near a corner, off the edges") << QPoint(8, 8) << true << none;
        QTest::newRow("middle") << QPoint(400, 300) << true << none;
        QTest::newRow("outside") << QPoint(-1, 300) << true << none;
    }
    void everyEdgeAndCornerResizes() {
        QFETCH(QPoint, point);
        QFETCH(bool, emptyBand);
        QFETCH(Qt::Edges, edges);
        QCOMPARE(resizeEdgesAt(point, {800, 600}, emptyBand), edges);
    }

    void aThinnerEdgeStillHasItsCorners() {
        const auto at = [](const QPoint& point) {
            return resizeEdgesAt(point, {800, 600}, false, kResizeEdgeOnScrollBar);
        };
        QCOMPARE(at({798, 300}), Qt::Edges(Qt::RightEdge));
        QCOMPARE(at({797, 300}), Qt::Edges());
        QCOMPARE(at({799, 590}), Qt::RightEdge | Qt::BottomEdge);
        QCOMPARE(at({797, 590}), Qt::Edges());
    }
};

QTEST_MAIN(WindowFrameLayoutTest)
#include "WindowFrameLayoutTest.moc"
