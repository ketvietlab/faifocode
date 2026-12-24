#include "terminal/TerminalLinkPointer.h"

#include "terminal/TerminalLinkOpener.h"
#include "terminal/TerminalSession.h"

#include "FaifoHoverCard.h"

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

#include <utility>

namespace faifocode {
namespace {

// Cmd on macOS, Ctrl elsewhere, and no other modifier.
bool asksForLinks(const Qt::KeyboardModifiers modifiers) {
    return (modifiers & ~Qt::KeypadModifier) == Qt::ControlModifier;
}

} // namespace

TerminalLinkPointer::TerminalLinkPointer(const TerminalSession& session, QAbstractScrollArea* view,
                                         std::function<Grid()> grid)
    : QObject(view), session_(session), view_(view), grid_(std::move(grid)) {
    view_->installEventFilter(this);
    view_->viewport()->installEventFilter(this);
    cardTimer_.setSingleShot(true);
    cardTimer_.setInterval(0);
    connect(&cardTimer_, &QTimer::timeout, this, &TerminalLinkPointer::showCard);
    connect(&session_, &TerminalSession::contentChanged, this,
            &TerminalLinkPointer::contentChanged);
    connect(&session_, &TerminalSession::historyTrimmed, this, &TerminalLinkPointer::clear);
    connect(&session_, &TerminalSession::alternateScreenChanged, this, &TerminalLinkPointer::clear);
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            &TerminalLinkPointer::clear);
}

TerminalLinkPointer::~TerminalLinkPointer() {
    // The card belongs to the window, which can outlive the terminal.
    delete card_;
}

bool TerminalLinkPointer::eventFilter(QObject* watched, QEvent* event) {
    if (watched == view_->viewport())
        return viewportEvent(event);
    switch (event->type()) {
    case QEvent::KeyPress: {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Control && pointer_)
            moveTo(*pointer_, key->modifiers() | Qt::ControlModifier);
        else if (key->key() == Qt::Key_Shift || key->key() == Qt::Key_Alt ||
                 key->key() == Qt::Key_Meta)
            clear();
        break;
    }
    case QEvent::KeyRelease:
        if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Control)
            clear();
        break;
    case QEvent::FocusOut:
    case QEvent::WindowDeactivate:
        if (!menuOpen_)
            clear();
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

bool TerminalLinkPointer::viewportEvent(QEvent* event) {
    switch (event->type()) {
    case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        pointer_ = mouse->position().toPoint();
        // A menu may have taken the release.
        takesRelease_ = takesRelease_ && mouse->buttons() != Qt::NoButton;
        if (takesRelease_)
            return true;
        // A drag that began elsewhere is a selection, or the program's.
        if (mouse->buttons() != Qt::NoButton) {
            clear();
            return false;
        }
        return moveTo(*pointer_, mouse->modifiers());
    }
    case QEvent::MouseButtonPress:
        return press(*static_cast<QMouseEvent*>(event));
    case QEvent::MouseButtonDblClick:
        // The first click has done it all.
        if (!press(*static_cast<QMouseEvent*>(event)))
            return false;
        pressed_.reset();
        return true;
    case QEvent::MouseButtonRelease:
        return release(*static_cast<QMouseEvent*>(event));
    case QEvent::Leave:
        pointer_.reset();
        // The pointer may be on its way into the card, which closes by itself.
        if (!cardShowsLink() && !menuOpen_)
            clear();
        return false;
    default:
        return false;
    }
}

bool TerminalLinkPointer::press(const QMouseEvent& event) {
    pressed_.reset();
    takesRelease_ = false;
    if (event.button() != Qt::LeftButton && event.button() != Qt::RightButton)
        return false;
    if (!moveTo(event.position().toPoint(), event.modifiers()))
        return false;
    takesRelease_ = true;
    if (event.button() == Qt::LeftButton) {
        // A target that the text does not say opens only once the user could read it.
        if (!link_->hiddenTarget || cardShowsLink())
            pressed_ = link_;
        else
            showCard();
    }
    return true;
}

bool TerminalLinkPointer::release(const QMouseEvent& event) {
    if (!std::exchange(takesRelease_, false))
        return false;
    const std::optional<TerminalLink> link = std::exchange(pressed_, std::nullopt);
    const std::optional<QPoint> cell = cellAt(event.position().toPoint());
    if (link && event.button() == Qt::LeftButton && cell && link->covers(cell->y(), cell->x()) &&
        terminalLinkIsCurrent(session_, *link))
        open(*link);
    return true;
}

bool TerminalLinkPointer::moveTo(const QPoint& point, const Qt::KeyboardModifiers modifiers) {
    const std::optional<QPoint> cell = asksForLinks(modifiers) ? cellAt(point) : std::nullopt;
    if (!cell) {
        clear();
        return false;
    }
    if (cell == searchedCell_)
        return link_.has_value();
    if (!link_ || !link_->covers(cell->y(), cell->x()))
        setLink(findTerminalLink(session_, cell->y(), cell->x()));
    else if (searchedCell_->y() != cell->y() && cardShowsLink())
        cardTimer_.start(); // On another row of the link.
    searchedCell_ = cell;
    return link_.has_value();
}

std::optional<QPoint> TerminalLinkPointer::cellAt(const QPoint& point) const {
    const Grid grid = grid_();
    const QPoint offset = point - grid.origin;
    if (offset.x() < 0 || offset.y() < 0)
        return std::nullopt;
    const QPoint cell(offset.x() / grid.cellWidth, offset.y() / grid.cellHeight);
    if (cell.x() >= session_.columns() || cell.y() >= session_.rows())
        return std::nullopt;
    return cell + QPoint(0, grid.firstRow);
}

QRect TerminalLinkPointer::areaOf(const TerminalCellRange& range) const {
    const Grid grid = grid_();
    return {grid.origin.x() + range.firstColumn * grid.cellWidth,
            grid.origin.y() + (range.row - grid.firstRow) * grid.cellHeight,
            (range.lastColumn - range.firstColumn + 1) * grid.cellWidth, grid.cellHeight};
}

void TerminalLinkPointer::setLink(std::optional<TerminalLink> link) {
    if (!link_ && !link)
        return;
    link_ = std::move(link);
    cardTimer_.stop();
    if (card_)
        card_->dismiss();
    if (link_ && link_->decision.opens())
        view_->viewport()->setCursor(Qt::PointingHandCursor);
    else
        view_->viewport()->unsetCursor();
    if (link_ && (link_->hiddenTarget || !link_->decision.opens()))
        cardTimer_.start();
    view_->viewport()->update();
}

void TerminalLinkPointer::clear() {
    searchedCell_.reset();
    setLink(std::nullopt);
}

void TerminalLinkPointer::contentChanged() {
    // Looked for again when the pointer moves, not for each piece of output.
    if (!link_)
        searchedCell_.reset();
    else if (!terminalLinkIsCurrent(session_, *link_))
        clear();
}

void TerminalLinkPointer::paint(QPainter& painter, const QColor& color) const {
    if (!link_)
        return;
    for (const TerminalCellRange& range : link_->cells) {
        const QRect area = areaOf(range);
        painter.fillRect(area.left(), area.bottom() - 2, area.width(), 1, color);
    }
}

void TerminalLinkPointer::showCard() {
    if (!link_)
        return;
    if (!card_) {
        card_ = new faifo::HoverCard(view_);
        card_->hide();
        connect(card_, &faifo::HoverCard::closed, this, [this] {
            if (!pointer_ && !menuOpen_)
                clear();
        });
    }
    TerminalCellRange shown = link_->cells.constFirst();
    for (const TerminalCellRange& range : link_->cells)
        if (searchedCell_ && range.row == searchedCell_->y())
            shown = range;
    card_->clear();
    card_->setCode(readableTarget(*link_));
    card_->setFooter(link_->decision.opens() ? tr("Click to open")
                                             : refusalText(link_->decision.refusal));
    card_->showFor(view_->viewport(), areaOf(shown));
}

bool TerminalLinkPointer::cardShowsLink() const { return link_ && card_ && card_->isVisible(); }

void TerminalLinkPointer::addActions(QMenu& menu) {
    if (!link_)
        return;
    if (link_->hiddenTarget)
        showCard();
    menuOpen_ = true;
    connect(&menu, &QMenu::aboutToHide, this, [this] {
        menuOpen_ = false;
        clear();
    });
    QAction* openAction =
        menu.addAction(tr("Open Link"), this, [this, link = *link_] { open(link); });
    openAction->setObjectName(QStringLiteral("openLinkAction"));
    openAction->setEnabled(link_->decision.opens());
    QAction* copyAction = menu.addAction(tr("Copy Link"), this, [text = readableTarget(*link_)] {
        QApplication::clipboard()->setText(text);
    });
    copyAction->setObjectName(QStringLiteral("copyLinkAction"));
    menu.addSeparator();
}

void TerminalLinkPointer::open(const TerminalLink& link) {
    const TerminalLinkDecision decision = decideAgain(session_, link);
    clear();
    if (decision.opens())
        emit activated(decision.target);
    else
        emit refused(refusalText(decision.refusal));
}

} // namespace faifocode
