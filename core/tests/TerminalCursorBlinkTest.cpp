#include "terminal/PtyBackend.h"
#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QBackingStore>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QTimer>
#include <QtTest>

#include <functional>
#include <memory>

using namespace faifocode;

namespace {

// A shell that says only what the test makes it say.
class SilentBackend final : public PtyBackend {
  public:
    [[nodiscard]] bool isRunning() const noexcept override { return true; }
    bool start(const QString&, int, int, QString&) override { return true; }
    void write(const QByteArray&) override {}
    void resize(int, int) override {}
    void stop() override {}
};

class PaintWatcher final : public QObject {
  public:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            ++paints;
            region = static_cast<QPaintEvent*>(event)->region();
            all.append(region);
        }
        return false;
    }

    int paints{0};
    QRegion region; // Of the last paint
    QList<QRegion> all;
};

// Notes the text drawn on it, before any clipping.
class TextRecorder final : public QPaintDevice {
  public:
    explicit TextRecorder(const QSize size) : size_(size) {}
    [[nodiscard]] QPaintEngine* paintEngine() const override { return &engine_; }
    [[nodiscard]] const QStringList& texts() const { return engine_.texts; }

  protected:
    int metric(const PaintDeviceMetric metric) const override {
        switch (metric) {
        case PdmWidth:
            return size_.width();
        case PdmHeight:
            return size_.height();
        case PdmDpiX:
        case PdmDpiY:
        case PdmPhysicalDpiX:
        case PdmPhysicalDpiY:
            return 96;
        case PdmDepth:
            return 32;
        case PdmDevicePixelRatio:
            return 1;
        case PdmDevicePixelRatioScaled:
            return static_cast<int>(devicePixelRatioFScale());
        default:
            return QPaintDevice::metric(metric);
        }
    }

  private:
    class Engine final : public QPaintEngine {
      public:
        Engine() : QPaintEngine(AllFeatures) {}
        bool begin(QPaintDevice*) override { return true; }
        bool end() override { return true; }
        void updateState(const QPaintEngineState&) override {}
        void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override {}
        void drawPath(const QPainterPath&) override {}
        void drawPolygon(const QPointF*, int, PolygonDrawMode) override {}
        void drawTextItem(const QPointF&, const QTextItem& item) override {
            texts.append(item.text());
        }
        [[nodiscard]] Type type() const override { return User; }

        QStringList texts;
    };

    QSize size_;
    mutable Engine engine_;
};

// A terminal with the focus, whose cursor blinks only when the test says so.
struct Terminal final {
    Terminal() {
        auto owned = std::make_unique<SilentBackend>();
        backend = owned.get();
        session = std::make_unique<TerminalSession>(nullptr, std::move(owned));
        host.resize(700, 520);
        view = new TerminalView(*session, &host);
        view->setGeometry(0, 0, 700, 480);
        other = new QLineEdit(&host);
        other->setGeometry(0, 485, 200, 30);
        for (auto* timer : view->findChildren<QTimer*>(Qt::FindDirectChildrenOnly)) {
            if (timer->interval() == 530)
                cursorTimer = timer;
            if (timer->interval() == 16)
                renderTimer = timer;
        }
        view->viewport()->installEventFilter(&watcher);
        host.show();
        host.activateWindow();
        view->setFocus();
    }

    [[nodiscard]] bool isReady() {
        if (cursorTimer == nullptr || renderTimer == nullptr ||
            !QTest::qWaitForWindowActive(&host) || !view->hasFocus() || shown().isNull())
            return false;
        cursorTimer->setInterval(std::chrono::hours(1));
        return true;
    }

    // Until every repaint that was asked for is on screen.
    void settle() const {
        QVERIFY(QTest::qWaitFor([this] { return !renderTimer->isActive(); }));
        QTest::qWait(40);
    }

    void tick() const { QVERIFY(QMetaObject::invokeMethod(cursorTimer, "timeout")); }

    void blink() {
        QVERIFY(cursorTimer->isActive());
        const int before = watcher.paints;
        tick();
        QVERIFY(QTest::qWaitFor([this, before] { return watcher.paints > before; }));
    }

    // What the window shows, without painting anything.
    [[nodiscard]] QImage shown() const {
        const QPaintDevice* pixels = host.backingStore()->paintDevice();
        return pixels->devType() == QInternal::Image ? static_cast<const QImage*>(pixels)->copy()
                                                     : QImage();
    }

    [[nodiscard]] QImage repainted() const {
        view->viewport()->repaint();
        return shown();
    }

    // The cell of the shell's cursor while the view is at the bottom.
    [[nodiscard]] QRect cursorCell() const {
        return static_cast<const QWidget*>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    }

    [[nodiscard]] QPoint cell(const int row, const int column) const {
        const QRect cursor = cursorCell();
        const VTermPos at = session->cursorPosition();
        return cursor.center() +
               QPoint((column - at.col) * cursor.width(), (row - at.row) * cursor.height());
    }

    void mouse(const QEvent::Type type, const QPoint& at, const Qt::MouseButton button,
               const Qt::KeyboardModifiers modifiers = Qt::NoModifier) const {
        QWidget* viewport = view->viewport();
        QMouseEvent event(type, at, viewport->mapToGlobal(at),
                          type == QEvent::MouseMove ? Qt::NoButton : button,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : button, modifiers);
        QApplication::sendEvent(viewport, &event);
    }

    void select(const int row, const int from, const int to) const {
        mouse(QEvent::MouseButtonPress, cell(row, from), Qt::LeftButton);
        mouse(QEvent::MouseMove, cell(row, to), Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, cell(row, to), Qt::LeftButton);
    }

    void compose(const QString& text, const int cursor) const {
        QInputMethodEvent event(text, {{QInputMethodEvent::Cursor, cursor, 1, {}}});
        QApplication::sendEvent(view, &event);
    }

    void find(const QString& text) const {
        view->openSearch();
        view->findChild<QLineEdit*>(QStringLiteral("terminalSearchEdit"))->setText(text);
        QTest::qWait(150);
        view->setFocus();
    }

    SilentBackend* backend{nullptr};
    std::unique_ptr<TerminalSession> session;
    QWidget host;
    TerminalView* view{nullptr};
    QLineEdit* other{nullptr};
    QTimer* cursorTimer{nullptr};
    QTimer* renderTimer{nullptr};
    PaintWatcher watcher;
};

using Action = std::function<void(Terminal&)>;

// Row `row` holds only the letter A + row.
QByteArray letters(const int rows, const int columns) {
    QByteArray lines;
    for (int row = 0; row < rows; ++row)
        lines += (row == 0 ? "" : "\r\n") + QByteArray(columns, static_cast<char>('A' + row));
    return lines;
}

QByteArray at(const int row, const int column) {
    return "\x1b[" + QByteArray::number(row + 1) + ';' + QByteArray::number(column + 1) + 'H';
}

const QByteArray commandDone("\x1b]133;A\x07$ \x1b]133;B\x07make\r\n\x1b]133;C;cmdline_url=make\x07"
                             "one\r\ntwo\r\n\x1b]133;D;0\x07");
const QByteArray commandRunning(
    "\x1b]133;A\x07$ \x1b]133;B\x07top\r\n\x1b]133;C;cmdline_url=top\x07one\r\ntwo\r\n");

// The last columns, where the notes of a row are.
QByteArray atEnd(const int row, const int columnsBack) {
    return "\x1b[" + QByteArray::number(row + 1) + ";999H\x1b[" + QByteArray::number(columnsBack) +
           'D';
}

} // namespace

// A blink repaints the cursor's cell only. CTest runs this at several screen scales.
class TerminalCursorBlinkTest final : public QObject {
    Q_OBJECT

  private slots:
    void repaintsOnlyTheCursorCell_data();
    void repaintsOnlyTheCursorCell();
    void drawsOnlyTheTextAroundTheCursor();
    void drawsWideTextFromFarLeft_data();
    void drawsWideTextFromFarLeft();
    void looksLikeAFullRepaint_data();
    void looksLikeAFullRepaint();
    void looksLikeAFullRepaintOverDecorations_data();
    void looksLikeAFullRepaintOverDecorations();
    void leavesOutputToItsOwnRepaint();
    void waitsForOutputThatIsNotReady_data();
    void waitsForOutputThatIsNotReady();
    void doesNotRepaintForACursorOutOfView();
    void otherChangesStillRepaint_data();
    void otherChangesStillRepaint();

  private:
    static void compareBlinks(Terminal& terminal);
};

void TerminalCursorBlinkTest::repaintsOnlyTheCursorCell_data() {
    QTest::addColumn<Action>("prepare");
    QTest::addColumn<QPoint>("moved"); // In cells, from the shell's cursor in an unscrolled view
    QTest::newRow("text") << Action([](Terminal&) {}) << QPoint(0, 0);
    QTest::newRow("composed text, cursor at its end")
        << Action([](Terminal& terminal) { terminal.compose(QStringLiteral("tiếng"), 5); })
        << QPoint(5, 0);
    QTest::newRow("composed text, cursor inside")
        << Action([](Terminal& terminal) { terminal.compose(QStringLiteral("tiếng"), 2); })
        << QPoint(2, 0);
    QTest::newRow("scrolled back") << Action([](Terminal& terminal) {
        QScrollBar* bar = terminal.view->verticalScrollBar();
        terminal.session->feedOutput(at(500, 0) + QByteArray("\r\n").repeated(4) + at(3, 4));
        terminal.settle(); // The scroll bar takes room, and a resize goes to the bottom.
        bar->setValue(bar->maximum() - 2);
    }) << QPoint(0, 2);
}

void TerminalCursorBlinkTest::repaintsOnlyTheCursorCell() {
    QFETCH(Action, prepare);
    QFETCH(QPoint, moved);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(letters(15, 30) + at(5, 10));
    prepare(terminal);
    terminal.settle();

    terminal.blink();
    const QRect cell = terminal.cursorCell();
    // The extra pixel is for screen scales that are not whole numbers.
    QCOMPARE(terminal.watcher.region,
             QRegion(cell.translated(moved.x() * cell.width(), moved.y() * cell.height())
                         .adjusted(-1, -1, 1, 1)));
}

void TerminalCursorBlinkTest::drawsOnlyTheTextAroundTheCursor() {
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(letters(15, 60) + at(5, 30));
    terminal.settle();
    terminal.blink();

    TextRecorder recorder(terminal.view->viewport()->size());
    terminal.view->viewport()->render(&recorder, {}, terminal.watcher.region, {});
    const QStringList& texts = recorder.texts();
    // Rows 4 to 6, the cursor's and its neighbours.
    QCOMPARE(QSet<QString>(texts.cbegin(), texts.cend()),
             QSet<QString>({QStringLiteral("E"), QStringLiteral("F"), QStringLiteral("G")}));
    // The cells the area touches, and two more on each side for text that reaches into it.
    QCOMPARE(texts.size(), 3 * 7);
}

void TerminalCursorBlinkTest::drawsWideTextFromFarLeft_data() {
    QTest::addColumn<QString>("character");
    QTest::newRow("three-em dash") << QStringLiteral("⸻");
    QTest::newRow("ligature") << QStringLiteral("﷽");
}

// How far these reach depends on the font, and a machine may have none that has them. So this looks
// at what is drawn, and the comparison of images below at the result.
void TerminalCursorBlinkTest::drawsWideTextFromFarLeft() {
    QFETCH(QString, character);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(at(5, 0) + "ab" + character.toUtf8() + at(5, 30));
    terminal.settle();
    terminal.blink();

    TextRecorder recorder(terminal.view->viewport()->size());
    terminal.view->viewport()->render(&recorder, {}, terminal.watcher.region, {});
    QCOMPARE(recorder.texts(), QStringList{character});
}

void TerminalCursorBlinkTest::compareBlinks(Terminal& terminal) {
    terminal.settle();
    const QImage on = terminal.repainted();

    terminal.blink();
    // The premise: this was a repaint of a part, so the rest is not what makes it look right.
    QVERIFY(terminal.watcher.region.boundingRect().height() <= terminal.cursorCell().height() + 2);
    const QImage blinkedOff = terminal.shown();
    QVERIFY(blinkedOff != on);
    QCOMPARE(blinkedOff, terminal.repainted());

    terminal.blink();
    const QImage blinkedOn = terminal.shown();
    QCOMPARE(blinkedOn, on);
    QCOMPARE(blinkedOn, terminal.repainted());
}

void TerminalCursorBlinkTest::looksLikeAFullRepaint_data() {
    QTest::addColumn<QByteArray>("output");
    QTest::addColumn<QString>("composed");
    QTest::addColumn<int>("composedCursor");
    QTest::addColumn<TerminalCursorShape>("shape");

    const QByteArray wide = at(5, 0) + QStringLiteral("x你好y").toUtf8();
    const QString tall = QStringLiteral("ỄẪỘặỵỮẬọg");
    const auto threeRows = [](const QString& text) {
        return at(4, 0) + text.toUtf8() + at(5, 0) + text.toUtf8() + at(6, 0) + text.toUtf8();
    };
    const QByteArray vietnamese = threeRows(tall);
    const QByteArray combining = threeRows(tall.normalized(QString::NormalizationForm_D));
    const QByteArray stacked =
        threeRows(QStringLiteral("gggE\u0302\u0301\u0303\u0309\u0301gg\u0323\u0331\u0323g"));
    const QByteArray italic = at(5, 0) + "\x1b[3mfWfWfWfW\x1b[1mfWfWfWfW\x1b[0m";
    const QByteArray filled = at(4, 0) + "\x1b[41mgjgjgjgj" + at(5, 0) + "\x1b[7mgjgjgjgj" +
                              at(6, 0) + "\x1b[4;9;42mgjgjgj\x1b[0m";
    // White on the light background and its reverse, which are painted in another color.
    const QByteArray unreadable = at(4, 0) + "\x1b[97mgjgjgjgj" + at(5, 0) + "\x1b[3mfWfWfWfW" +
                                  at(6, 0) + "\x1b[7mgjgjgjgj\x1b[0m";

    const struct {
        const char* name;
        QByteArray output;
        QString composed;
        int composedCursor;
    } rows[] = {
        {"plain text", at(5, 0) + "some text" + at(5, 4), {}, 0},
        {"first column", at(5, 0) + "some text" + at(5, 0), {}, 0},
        {"last column", at(5, 0) + QByteArray(200, 'W') + atEnd(5, 0), {}, 0},
        {"left half of a wide character", wide + at(5, 1), {}, 0},
        {"right half of a wide character", wide + at(5, 2), {}, 0},
        {"after a wide character", wide + at(5, 5), {}, 0},
        {"italic", italic + at(5, 3), {}, 0},
        {"bold italic", italic + at(5, 12), {}, 0},
        {"after an italic", italic + at(5, 16), {}, 0},
        {"vietnamese", vietnamese + at(5, 1), {}, 0},
        {"vietnamese, combining marks", combining + at(5, 1), {}, 0},
        {"stacked marks", stacked + at(5, 3), {}, 0},
        {"above stacked marks", stacked + at(3, 3), {}, 0},
        {"far right of a very wide character",
         at(5, 0) + QStringLiteral("a⸻").toUtf8() + at(5, 5),
         {},
         0},
        {"far right of a ligature", at(5, 0) + QStringLiteral("a﷽").toUtf8() + at(5, 7), {}, 0},
        {"backgrounds", filled + at(5, 3), {}, 0},
        {"text too close to its background", unreadable + at(5, 3), {}, 0},
        {"composed text, cursor at its start", vietnamese + at(5, 2), QStringLiteral("tiếng"), 0},
        {"composed text, cursor inside", vietnamese + at(5, 2), QStringLiteral("tiếng"), 3},
        {"composed text, cursor at its end", vietnamese + at(5, 2), QStringLiteral("tiếng"), 5},
        {"composed wide text", vietnamese + at(5, 2), QStringLiteral("你好"), 1},
    };
    for (const auto& row : rows) {
        for (const auto& [shapeName, shape] :
             {std::pair("block", TerminalCursorShape::Block),
              std::pair("bar", TerminalCursorShape::Bar),
              std::pair("underline", TerminalCursorShape::Underline)}) {
            QTest::addRow("%s, %s", row.name, shapeName)
                << row.output << row.composed << row.composedCursor << shape;
        }
    }
}

void TerminalCursorBlinkTest::looksLikeAFullRepaint() {
    QFETCH(QByteArray, output);
    QFETCH(QString, composed);
    QFETCH(int, composedCursor);
    QFETCH(TerminalCursorShape, shape);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.view->setTypography(14, 12); // Rows as close as the font allows.
    terminal.view->setCursorStyle(shape, true);
    terminal.session->feedOutput(output);
    if (!composed.isEmpty())
        terminal.compose(composed, composedCursor);
    compareBlinks(terminal);
}

void TerminalCursorBlinkTest::looksLikeAFullRepaintOverDecorations_data() {
    QTest::addColumn<QByteArray>("output");
    QTest::addColumn<Action>("decorate");
    const Action nothing = [](Terminal&) {};
    const auto mark = [](const TerminalMarkKind kind, const QString& name) {
        return Action([kind, name](Terminal& terminal) {
            const TerminalSession& session = *terminal.session;
            terminal.session->marks().add({session.currentLine().value(), kind, {}, name});
        });
    };

    QTest::newRow("selection") << at(5, 0) + "some words here" + at(5, 6)
                               << Action([](Terminal& terminal) { terminal.select(5, 2, 9); });
    QTest::newRow("selection over a wide character")
        << at(5, 0) + QStringLiteral("a你好b").toUtf8() + at(5, 2)
        << Action([](Terminal& terminal) { terminal.select(5, 2, 3); });
    QTest::newRow("search result")
        << at(5, 0) + "some words here" + at(5, 6)
        << Action([](Terminal& terminal) { terminal.find(QStringLiteral("words")); });
    QTest::newRow("link") << at(5, 0) + "see https://example.com/a" + at(5, 8)
                          << Action([](Terminal& terminal) {
                                 terminal.mouse(QEvent::MouseMove, terminal.cell(5, 12),
                                                Qt::NoButton, Qt::ControlModifier);
                             });
    QTest::newRow("prompt of a finished command") << commandDone + at(0, 0) << nothing;
    QTest::newRow("rail of a finished command") << commandDone + at(1, 0) << nothing;
    QTest::newRow("duration of a finished command") << commandDone + atEnd(0, 1) << nothing;
    QTest::newRow("prompt of a running command") << commandRunning + at(0, 0) << nothing;
    QTest::newRow("label of a running command") << commandRunning + atEnd(0, 3) << nothing;
    QTest::newRow("mark") << at(5, 0) + "some text" + at(5, 0) << mark(TerminalMarkKind::Mark, {});
    QTest::newRow("bookmark") << at(5, 0) + "some text" + at(5, 0)
                              << mark(TerminalMarkKind::Bookmark, {});
    QTest::newRow("name of a bookmark") << at(5, 0) + "some text" + atEnd(5, 3)
                                        << mark(TerminalMarkKind::Bookmark, QStringLiteral("here"));
    QTest::newRow("scrolled back")
        << QByteArray("line gjy\r\n").repeated(60) + at(3, 4) << Action([](Terminal& terminal) {
               QScrollBar* bar = terminal.view->verticalScrollBar();
               bar->setValue(bar->maximum() - 5);
           });
}

void TerminalCursorBlinkTest::looksLikeAFullRepaintOverDecorations() {
    QFETCH(QByteArray, output);
    QFETCH(Action, decorate);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(output);
    terminal.settle();
    const QImage before = terminal.shown();
    decorate(terminal);
    terminal.settle();
    if (QByteArray(QTest::currentDataTag()).contains("command"))
        QVERIFY(!terminal.session->commandsInRows(0, 0).isEmpty());
    else
        QVERIFY(terminal.shown() != before); // The premise: there is a decoration.
    compareBlinks(terminal);
}

// The blink comes between output and the repaint it asked for. Were the cursor drawn alone, it
// would stand at its new place beside the old text and the old cursor.
void TerminalCursorBlinkTest::leavesOutputToItsOwnRepaint() {
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(letters(5, 10));
    terminal.settle();
    const QRegion everything = terminal.view->viewport()->rect();

    // Long enough for a repaint of the cursor alone to show before the next frame.
    terminal.renderTimer->setInterval(300);
    terminal.watcher.all.clear();
    terminal.session->feedOutput("one"); // Repaints at once, and the next output a frame later.
    QTRY_VERIFY(!terminal.watcher.all.isEmpty());
    terminal.session->feedOutput("\r\ntwo");
    QVERIFY(terminal.renderTimer->isActive());
    terminal.watcher.all.clear();
    terminal.tick();
    terminal.settle();
    QVERIFY(!terminal.watcher.all.isEmpty());
    for (const QRegion& region : std::as_const(terminal.watcher.all))
        QCOMPARE(region, everything);
    const QImage shown = terminal.shown();
    QCOMPARE(shown, terminal.repainted());
}

void TerminalCursorBlinkTest::waitsForOutputThatIsNotReady_data() {
    QTest::addColumn<Action>("begin");
    QTest::addColumn<Action>("end");
    QTest::newRow("synchronized output") << Action([](Terminal& terminal) {
        terminal.session->feedOutput("\x1b[?2026h" + at(8, 3) + "new");
    }) << Action([](Terminal& terminal) { terminal.session->feedOutput("\x1b[?2026l"); });
    QTest::newRow("output read after a reconnection") << Action([](Terminal& terminal) {
        emit terminal.backend->replayReceived(at(8, 3) + "new", {});
    }) << Action([](Terminal& terminal) { emit terminal.backend->replayEnded(); });
}

void TerminalCursorBlinkTest::waitsForOutputThatIsNotReady() {
    QFETCH(Action, begin);
    QFETCH(Action, end);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(letters(5, 10));
    terminal.settle();
    const QImage before = terminal.shown();

    begin(terminal);
    const int paints = terminal.watcher.paints;
    terminal.tick();
    QTest::qWait(40);
    QCOMPARE(terminal.watcher.paints, paints);
    QCOMPARE(terminal.shown(), before);

    end(terminal);
    terminal.settle();
    const QImage after = terminal.shown();
    QVERIFY(after != before);
    QCOMPARE(after, terminal.repainted());
    compareBlinks(terminal);
}

void TerminalCursorBlinkTest::doesNotRepaintForACursorOutOfView() {
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(QByteArray("line\r\n").repeated(100));
    QVERIFY(terminal.cursorTimer->isActive());
    terminal.view->verticalScrollBar()->setValue(0);
    QVERIFY(!terminal.cursorTimer->isActive());
}

// A blink used to repaint everything, which would have hidden a change that asks for no
// repaint of its own.
void TerminalCursorBlinkTest::otherChangesStillRepaint_data() {
    QTest::addColumn<Action>("change");
    QTest::newRow("output") << Action(
        [](Terminal& terminal) { terminal.session->feedOutput("new" + at(9, 9)); });
    QTest::newRow("cursor moved") << Action(
        [](Terminal& terminal) { terminal.session->feedOutput(at(9, 9)); });
    QTest::newRow("cursor hidden")
        << Action([](Terminal& terminal) { terminal.session->feedOutput("\x1b[?25l"); });
    QTest::newRow("alternate screen")
        << Action([](Terminal& terminal) { terminal.session->feedOutput("\x1b[?1049h"); });
    QTest::newRow("scroll") << Action(
        [](Terminal& terminal) { terminal.view->verticalScrollBar()->setValue(3); });
    QTest::newRow("clear scrollback")
        << Action([](Terminal& terminal) { terminal.view->clearScrollback(); });
    QTest::newRow("selection") << Action([](Terminal& terminal) { terminal.select(3, 1, 4); });
    QTest::newRow("select all") << Action([](Terminal& terminal) { terminal.view->selectAll(); });
    QTest::newRow("search") << Action(
        [](Terminal& terminal) { terminal.find(QStringLiteral("line")); });
    QTest::newRow("colours") << Action([](Terminal& terminal) {
        ThemePalette palette;
        palette.panelSubtle = QStringLiteral("#123456");
        palette.textMain = QStringLiteral("#fedcba");
        terminal.view->applyTheme(palette);
    });
    QTest::newRow("typography") << Action(
        [](Terminal& terminal) { terminal.view->setTypography(18, 30); });
    QTest::newRow("cursor shape") << Action([](Terminal& terminal) {
        terminal.view->setCursorStyle(TerminalCursorShape::Underline, true);
    });
    QTest::newRow("focus lost") << Action([](Terminal& terminal) { terminal.other->setFocus(); });
    QTest::newRow("composed text")
        << Action([](Terminal& terminal) { terminal.compose(QStringLiteral("tiếng"), 5); });
    QTest::newRow("mark") << Action([](Terminal& terminal) { terminal.view->markLine(); });
    QTest::newRow("jump to a line") << Action([](Terminal& terminal) {
        terminal.view->markLine();
        terminal.view->jumpToLine(terminal.session->currentLine().value());
    });
    QTest::newRow("command") << Action(
        [](Terminal& terminal) { terminal.session->feedOutput(commandRunning); });
}

void TerminalCursorBlinkTest::otherChangesStillRepaint() {
    QFETCH(Action, change);
    Terminal terminal;
    QVERIFY(terminal.isReady());
    terminal.session->feedOutput(QByteArray("line\r\n").repeated(60));
    terminal.settle();
    const QImage before = terminal.shown();

    change(terminal);
    terminal.settle();
    const QImage after = terminal.shown();
    QVERIFY(after != before);
    QCOMPARE(after, terminal.repainted());

    // A key takes the highlight from the line last jumped to, also when the shell prints nothing.
    QTest::keyClick(terminal.view, Qt::Key_Left);
    terminal.settle();
    const QImage afterKey = terminal.shown();
    QCOMPARE(afterKey, terminal.repainted());
}

QTEST_MAIN(TerminalCursorBlinkTest)

#include "TerminalCursorBlinkTest.moc"
