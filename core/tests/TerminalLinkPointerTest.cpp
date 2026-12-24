#include "terminal/TerminalLinkPointer.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"

#include "FaifoHoverCard.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFile>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace faifocode;

namespace {

QByteArray hyperlink(const QByteArray& target, const QByteArray& text) {
    return "\x1b]8;;" + target + "\x1b\\" + text + "\x1b]8;;\x1b\\";
}

} // namespace

// Holding Cmd (Qt's ControlModifier; Ctrl outside macOS), hovering and clicking in the real view.
// The handlers below take every address, so no browser or mail program opens.
class TerminalLinkPointerTest final : public QObject {
    Q_OBJECT

  public slots:
    void recordOpen(const QUrl& url) { opened_.append(url); }

  private slots:
    void initTestCase();
    void init();
    void cleanup();
    void showsNothingWithoutTheKey();
    void underlinesAndOpensAnAddress();
    void followsTheKey();
    void needsAPressAndReleaseOnTheLink();
    void opensAFileAtItsLine();
    void showsAHiddenTargetBeforeOpening();
    void doesNotOpenARefusedTarget();
    void showsTheWholeCard_data();
    void showsTheWholeCard();
    void leavesTheMouseToTheProgram();
    void forgetsTheLinkWhenTheTextChanges();
    void offersTheLinkInTheMenu();
    void offersTheLinkBesideTheSelectionActions_data();
    void offersTheLinkBesideTheSelectionActions();

  private:
    [[nodiscard]] QPoint cell(int row, int column) const;
    [[nodiscard]] TerminalLinkPointer* links() const {
        return view_->findChild<TerminalLinkPointer*>();
    }
    [[nodiscard]] faifo::HoverCard* card() const {
        for (auto* found : host_->findChildren<faifo::HoverCard*>())
            if (found->isVisible())
                return found;
        return nullptr;
    }
    void mouse(QEvent::Type type, const QPoint& at, Qt::KeyboardModifiers modifiers,
               Qt::MouseButton button = Qt::NoButton);
    void move(const QPoint& at, Qt::KeyboardModifiers modifiers = Qt::ControlModifier) {
        mouse(QEvent::MouseMove, at, modifiers);
    }
    void click(const QPoint& at, Qt::KeyboardModifiers modifiers = Qt::ControlModifier) {
        mouse(QEvent::MouseButtonPress, at, modifiers, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, at, modifiers, Qt::LeftButton);
    }

    std::unique_ptr<TerminalSession> session_;
    std::unique_ptr<QWidget> host_;
    TerminalView* view_{nullptr};
    QList<QUrl> opened_;
};

void TerminalLinkPointerTest::initTestCase() {
    for (const char* scheme : {"http", "https", "mailto", "file"})
        QDesktopServices::setUrlHandler(QString::fromLatin1(scheme), this, "recordOpen");
}

void TerminalLinkPointerTest::init() {
    opened_.clear();
    session_ = std::make_unique<TerminalSession>();
    host_ = std::make_unique<QWidget>();
    host_->resize(900, 500);
    view_ = new TerminalView(*session_, host_.get());
    view_->setGeometry(host_->rect());
    host_->show();
    QVERIFY(QTest::qWaitForWindowExposed(host_.get()));
}

void TerminalLinkPointerTest::cleanup() {
    host_.reset();
    session_.reset();
}

// The middle of a cell, found through the view's own geometry: the text cursor's rectangle.
QPoint TerminalLinkPointerTest::cell(const int row, const int column) const {
    const QRect cursor =
        static_cast<const QWidget*>(view_)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    const VTermPos at = session_->cursorPosition();
    const int width = (cursor.left() - 10) / qMax(1, at.col);
    return {10 + column * width + width / 2,
            cursor.center().y() + (row - at.row) * cursor.height()};
}

void TerminalLinkPointerTest::mouse(const QEvent::Type type, const QPoint& at,
                                    const Qt::KeyboardModifiers modifiers,
                                    const Qt::MouseButton button) {
    QWidget* viewport = view_->viewport();
    // The card follows the real pointer.
    QCursor::setPos(viewport->mapToGlobal(at));
    const Qt::MouseButtons held = type == QEvent::MouseButtonPress ? button : Qt::NoButton;
    QMouseEvent event(type, at, viewport->mapToGlobal(at), button, held, modifiers);
    QApplication::sendEvent(viewport, &event);
}

void TerminalLinkPointerTest::showsNothingWithoutTheKey() {
    session_->feedOutput("https://example.com/a");
    for (const Qt::KeyboardModifiers modifiers :
         {Qt::KeyboardModifiers(Qt::NoModifier), Qt::KeyboardModifiers(Qt::ShiftModifier),
          Qt::ControlModifier | Qt::ShiftModifier, Qt::ControlModifier | Qt::AltModifier}) {
        move(cell(0, 3), modifiers);
        QVERIFY(!links()->link());
        click(cell(0, 3), modifiers);
    }
    QVERIFY(opened_.isEmpty());
}

void TerminalLinkPointerTest::underlinesAndOpensAnAddress() {
    session_->feedOutput("see https://example.com/a now");
    const QImage before = view_->viewport()->grab().toImage();
    move(cell(0, 6));
    QVERIFY(links()->link());
    QCOMPARE(view_->viewport()->cursor().shape(), Qt::PointingHandCursor);
    QVERIFY(view_->viewport()->grab().toImage() != before);
    QTest::qWait(20);
    QVERIFY(!card()); // The text is the target.
    click(cell(0, 6));
    QCOMPARE(opened_, QList<QUrl>{QUrl(QStringLiteral("https://example.com/a"))});
    QVERIFY(!view_->hasSelection());

    move(cell(0, 1));
    QVERIFY(!links()->link());
    QVERIFY(view_->viewport()->cursor().shape() != Qt::PointingHandCursor);
    click(cell(0, 1));
    QCOMPARE(opened_.size(), 1);
}

void TerminalLinkPointerTest::followsTheKey() {
    session_->feedOutput("https://example.com/a");
    move(cell(0, 3), Qt::NoModifier);
    QTest::keyPress(view_, Qt::Key_Control, Qt::ControlModifier);
    QVERIFY(links()->link());
    QTest::keyRelease(view_, Qt::Key_Control);
    QVERIFY(!links()->link());
    QTest::keyPress(view_, Qt::Key_Control, Qt::ControlModifier);
    QFocusEvent leaves(QEvent::FocusOut);
    QApplication::sendEvent(view_, &leaves);
    QVERIFY(!links()->link());
}

void TerminalLinkPointerTest::needsAPressAndReleaseOnTheLink() {
    session_->feedOutput("https://example.com/a and more text");
    mouse(QEvent::MouseButtonPress, cell(0, 3), Qt::ControlModifier, Qt::LeftButton);
    QVERIFY(opened_.isEmpty());
    mouse(QEvent::MouseButtonRelease, cell(0, 28), Qt::ControlModifier, Qt::LeftButton);
    QVERIFY(opened_.isEmpty());
    // A press elsewhere is a selection, and stays one over the link.
    mouse(QEvent::MouseButtonPress, cell(0, 28), Qt::ControlModifier, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, cell(0, 3), Qt::ControlModifier, Qt::LeftButton);
    QVERIFY(opened_.isEmpty());
}

void TerminalLinkPointerTest::opensAFileAtItsLine() {
    QTemporaryDir directory;
    QFile file(directory.filePath(QStringLiteral("my file.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    QSignalSpy activated(view_, &TerminalView::fileLinkActivated);
    session_->feedOutput("\x1b]7;" + QUrl::fromLocalFile(directory.path()).toEncoded() +
                         "\x1b\\my file.txt:12:5: warning");
    click(cell(0, 4));
    QCOMPARE(activated.size(), 1);
    QCOMPARE(activated.constFirst().at(0).toString(),
             QFileInfo(file.fileName()).canonicalFilePath());
    QCOMPARE(activated.constFirst().at(1).toInt(), 12);
    QCOMPARE(activated.constFirst().at(2).toInt(), 5);
    QVERIFY(opened_.isEmpty()); // The host decides how a file opens.
}

void TerminalLinkPointerTest::showsAHiddenTargetBeforeOpening() {
    session_->feedOutput(hyperlink("https://example.com/real", "https://bank.example"));
    // A click before the card was there only shows it.
    click(cell(0, 4));
    QVERIFY(opened_.isEmpty());
    QVERIFY(card());
    QCOMPARE(card()->code(), QStringLiteral("https://example.com/real"));
    // The second click of a double click is not a new decision.
    mouse(QEvent::MouseButtonDblClick, cell(0, 4), Qt::ControlModifier, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, cell(0, 4), Qt::ControlModifier, Qt::LeftButton);
    QVERIFY(opened_.isEmpty());
    click(cell(0, 4));
    QCOMPARE(opened_, QList<QUrl>{QUrl(QStringLiteral("https://example.com/real"))});
    QVERIFY(!card());

    move(cell(0, 4));
    QTRY_VERIFY(card());
    QTest::keyRelease(view_, Qt::Key_Control);
    QVERIFY(!card());
}

void TerminalLinkPointerTest::doesNotOpenARefusedTarget() {
    QSignalSpy messages(view_, &TerminalView::statusMessageRequested);
    session_->feedOutput(hyperlink("javascript:alert(1)", "https://example.com"));
    move(cell(0, 4));
    QTRY_VERIFY(card());
    QCOMPARE(card()->code(), QStringLiteral("javascript:alert(1)"));
    QVERIFY(card()->footer().contains(QStringLiteral("does not open")));
    QVERIFY(view_->viewport()->cursor().shape() != Qt::PointingHandCursor);
    click(cell(0, 4));
    QVERIFY(opened_.isEmpty());
    QCOMPARE(messages.size(), 1);
}

void TerminalLinkPointerTest::showsTheWholeCard_data() {
    QTest::addColumn<QByteArray>("target");
    QTest::newRow("refused") << QByteArray("vscode://file/etc/hosts");
    QTest::newRow("long") << QByteArray("https://preview.example.net/login?next=%2Fpull%2F1190");
}

void TerminalLinkPointerTest::showsTheWholeCard() {
    QFETCH(QByteArray, target);
    session_->feedOutput(hyperlink(target, "https://example.com"));
    move(cell(0, 4));
    QTRY_VERIFY(card());
    QCoreApplication::processEvents();
    // The target and what a click does are in sight without scrolling.
    const auto* area = card()->findChild<QScrollArea*>();
    QVERIFY(area);
    QCOMPARE(area->widget()->height(), area->viewport()->height());
    QCOMPARE(area->viewport()->width(), area->width());
}

void TerminalLinkPointerTest::leavesTheMouseToTheProgram() {
    QByteArray sent;
    connect(session_.get(), &TerminalSession::inputGenerated, this,
            [&sent](const QByteArray& bytes) { sent += bytes; });
    session_->feedOutput("\x1b[?1049h\x1b[H\x1b[?1000h\x1b[?1006hhttps://example.com/a and text");
    QVERIFY(session_->mouseTrackingEnabled());
    click(cell(0, 3), Qt::NoModifier);
    QVERIFY(!sent.isEmpty());
    QVERIFY(opened_.isEmpty());
    sent.clear();
    click(cell(0, 3));
    QVERIFY(sent.isEmpty());
    QCOMPARE(opened_.size(), 1);
    // Cmd where there is no link still reaches the program.
    click(cell(0, 25));
    QVERIFY(!sent.isEmpty());
    QCOMPARE(opened_.size(), 1);
}

void TerminalLinkPointerTest::forgetsTheLinkWhenTheTextChanges() {
    session_->feedOutput("https://example.com/a");
    move(cell(0, 3));
    QVERIFY(links()->link());
    session_->feedOutput("\r\nmore");
    QVERIFY(links()->link());
    mouse(QEvent::MouseButtonPress, cell(0, 3), Qt::ControlModifier, Qt::LeftButton);
    session_->feedOutput("\x1b[Hhttps://evil.example/b");
    QVERIFY(!links()->link());
    mouse(QEvent::MouseButtonRelease, cell(0, 3), Qt::ControlModifier, Qt::LeftButton);
    QVERIFY(opened_.isEmpty());
}

void TerminalLinkPointerTest::offersTheLinkInTheMenu() {
    session_->feedOutput(hyperlink("https://example.com/real", "text") + " and more");
    const auto openMenu = [this](const QPoint& at, const Qt::KeyboardModifiers modifiers,
                                 const QString& choose) {
        bool found = false;
        QTimer::singleShot(0, this, [&found, &choose] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr)
                return;
            auto* action = menu->findChild<QAction*>(choose);
            found = action != nullptr && action->isEnabled();
            menu->close();
            if (found)
                action->trigger();
        });
        QContextMenuEvent event(QContextMenuEvent::Mouse, at, view_->viewport()->mapToGlobal(at),
                                modifiers);
        QApplication::sendEvent(view_->viewport(), &event);
        return found;
    };
    const QString open = QStringLiteral("openLinkAction");
    QVERIFY(!openMenu(cell(0, 1), Qt::NoModifier, open));
    QVERIFY(!openMenu(cell(0, 7), Qt::ControlModifier, open));
    QVERIFY(openMenu(cell(0, 1), Qt::ControlModifier, QStringLiteral("copyLinkAction")));
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("https://example.com/real"));
    QVERIFY(opened_.isEmpty());
    QVERIFY(openMenu(cell(0, 1), Qt::ControlModifier, open));
    QCOMPARE(opened_, QList<QUrl>{QUrl(QStringLiteral("https://example.com/real"))});
    QVERIFY(!links()->link());
}

void TerminalLinkPointerTest::offersTheLinkBesideTheSelectionActions_data() {
    QTest::addColumn<bool>("onLink");
    QTest::addColumn<bool>("selected");
    QTest::newRow("link and selection") << true << true;
    QTest::newRow("link") << true << false;
    QTest::newRow("selection") << false << true;
    QTest::newRow("neither") << false << false;
}

void TerminalLinkPointerTest::offersTheLinkBesideTheSelectionActions() {
    QFETCH(bool, onLink);
    QFETCH(bool, selected);
    QStringList sent;
    view_->setSelectionActions({{QStringLiteral("Send Selection to Agent…"),
                                 [&sent](const auto& each) { sent.append(each.text); }}});
    session_->feedOutput("https://example.com/a and more");
    if (selected)
        view_->selectAll();
    const QPoint at = cell(0, onLink ? 3 : 24);
    // Each item with "-" when it is disabled, up to the items that follow the selection's.
    QStringList items;
    QTimer::singleShot(0, this, [&items] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr)
            return;
        QAction* send = nullptr;
        for (QAction* action : menu->actions()) {
            const QString name = action->objectName();
            if (name == QLatin1String("terminalHostSelectionAction"))
                send = action;
            if (send == action || action->text() == QLatin1String("Copy") ||
                name == QLatin1String("openLinkAction") || name == QLatin1String("copyLinkAction"))
                items.append(action->text() + QLatin1String(action->isEnabled() ? "" : " -"));
        }
        menu->close();
        if (send != nullptr)
            send->trigger();
    });
    // The press comes first, as from a mouse, and must leave the selection alone.
    mouse(QEvent::MouseButtonPress, at, Qt::ControlModifier, Qt::RightButton);
    QContextMenuEvent event(QContextMenuEvent::Mouse, at, view_->viewport()->mapToGlobal(at),
                            Qt::ControlModifier);
    QApplication::sendEvent(view_->viewport(), &event);

    QStringList expected;
    if (onLink)
        expected << QStringLiteral("Open Link") << QStringLiteral("Copy Link");
    const QString state = selected ? QString() : QStringLiteral(" -");
    expected << QStringLiteral("Copy") + state
             << QStringLiteral("Send Selection to Agent…") + state;
    QCOMPARE(items, expected);
    QCOMPARE(sent.size(), selected ? 1 : 0);
    if (selected)
        QVERIFY(sent.constFirst().contains(QStringLiteral("https://example.com/a and more")));
    QVERIFY(opened_.isEmpty());
}

QTEST_MAIN(TerminalLinkPointerTest)
#include "TerminalLinkPointerTest.moc"
