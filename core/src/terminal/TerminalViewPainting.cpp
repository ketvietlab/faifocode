#include "terminal/TerminalView.h"

#include "terminal/TerminalLinkPointer.h"
#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTextBoundaryFinder>
#include <QTimer>

#include <algorithm>
#include <iterator>
#include <utility>

namespace faifocode {

namespace {

// A font draws these scripts within their cells but for an overhang, such as an italic's. Other
// characters may come from a fallback font and be many cells wide, such as U+2E3B or U+FDFD.
bool staysNearItsCell(const VTermScreenCell& cell) {
    const uint32_t character = cell.chars[0];
    return character < 0x0590 || (character >= 0x1E00 && character < 0x2000);
}

int textBaseline(const QFontMetrics& metrics, const int cellHeight) {
    return metrics.ascent() + qMax(0, (cellHeight - metrics.height()) / 2);
}

} // namespace

void TerminalView::paintEvent(QPaintEvent* event) {
    // Qt clips the painter to the area to paint, which for a blink is the cursor's cell. So every
    // step draws as for the whole viewport and leaves out only what cannot reach that area.
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), background_);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const CellArea cells = cellsReaching(event->rect());
    paintCells(painter, cells);
    links_->paint(painter, textColors_.readable(foreground_, background_));

    const int offset = historyOffset();
    const QVector<TerminalCommand> commands =
        session_.commandsInRows(offset + cells.firstRow, offset + cells.lastRow);
    paintCommands(painter, commands);
    paintMarks(painter, cells, commands);

    paintPreedit(painter);
    if (cursorBlinkOn_ && hasFocus() && cursorInView()) {
        paintCursor(painter);
    }
}

TerminalView::CellArea TerminalView::cellsReaching(const QRect& area) const {
    // Marks stacked on a letter may enter the row above and an italic the next cells, but no text
    // reaches past a whole row.
    constexpr int overhangColumns = 2;
    const QRect reach = area.adjusted(-overhangColumns * cellWidth_, 1 - cellHeight_,
                                      overhangColumns * cellWidth_, cellHeight_ - 1)
                            .translated(-leftPadding_, -topPadding_);
    return {std::max(0, reach.top() / cellHeight_),
            std::min(session_.rows() - 1, reach.bottom() / cellHeight_),
            std::max(0, reach.left() / cellWidth_),
            std::min(session_.columns() - 1, reach.right() / cellWidth_)};
}

void TerminalView::paintCells(QPainter& painter, const CellArea& cells) const {
    const int offset = historyOffset();
    const QFont baseFont = font();
    const int baseline = textBaseline(QFontMetrics(baseFont), cellHeight_);
    for (int row = cells.firstRow; row <= cells.lastRow; ++row) {
        const int y = topPadding_ + row * cellHeight_;
        if (y >= viewport()->height()) {
            break;
        }
        const int absoluteRow = offset + row;
        int span = 1;
        // From the first column, so that the walk never starts inside a double-width character.
        for (int column = 0; column <= cells.lastColumn; column += span) {
            VTermScreenCell cell = cellAtVisiblePosition(row, column);
            // A double-width character is filled and drawn as one piece: filling its right cell
            // afterwards would cover half of it.
            span = TerminalSession::isWide(cell) ? 2 : 1;
            if (column + span <= cells.firstColumn && staysNearItsCell(cell)) {
                continue;
            }
            QColor foreground = colorFor(cell.fg, true);
            QColor background = colorFor(cell.bg, false);
            if (cell.attrs.reverse != 0U) {
                std::swap(foreground, background);
            }
            const QRect cellRect(leftPadding_ + column * cellWidth_, y, span * cellWidth_,
                                 cellHeight_);
            if (background != background_) {
                painter.fillRect(cellRect, background);
            }
            // What the text is painted on, once the translucent fills are over the background.
            QColor surface = background;
            const int matchIndex = searchMatchAt(absoluteRow, column);
            if (matchIndex >= 0) {
                const QColor& fill =
                    matchIndex == currentSearchMatch_ ? currentSearchColor_ : searchColor_;
                painter.fillRect(cellRect, fill);
                surface = blendedOver(fill, surface);
            }
            if (cellIsSelected(absoluteRow, column) ||
                (span == 2 && cellIsSelected(absoluteRow, column + 1))) {
                painter.fillRect(cellRect, selectionColor_);
                surface = blendedOver(selectionColor_, surface);
            }

            const QString text = session_.textForCell(cell);
            if (!text.isEmpty() && cell.attrs.conceal == 0U) {
                QFont drawFont = baseFont;
                drawFont.setBold(cell.attrs.bold != 0U);
                drawFont.setItalic(cell.attrs.italic != 0U);
                drawFont.setUnderline(cell.attrs.underline != 0U);
                drawFont.setStrikeOut(cell.attrs.strike != 0U);
                painter.setFont(drawFont);
                painter.setPen(TerminalTextColors::mayAdjust(cell)
                                   ? textColors_.readable(foreground, surface)
                                   : foreground);
                painter.drawText(cellRect.left(), cellRect.top() + baseline, text);
            }
        }
    }
}

QVector<TerminalView::PreeditCell> TerminalView::preeditCells() const {
    QVector<PreeditCell> cells;
    if (preeditText_.isEmpty()) {
        return cells;
    }
    const QFontMetrics metrics(font());
    const int y = topPadding_ + cursorDisplayRow() * cellHeight_;
    int x = leftPadding_ + session_.cursorPosition().col * cellWidth_;
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, preeditText_);
    int start = 0;
    while (start < preeditText_.size()) {
        graphemes.setPosition(start);
        int end = static_cast<int>(graphemes.toNextBoundary());
        if (end <= start) {
            end = static_cast<int>(preeditText_.size());
        }
        const QString grapheme = preeditText_.mid(start, end - start);
        const int span = metrics.horizontalAdvance(grapheme) > cellWidth_ + cellWidth_ / 2 ? 2 : 1;
        cells.append({start, grapheme, QRect(x, y, span * cellWidth_, cellHeight_)});
        x += span * cellWidth_;
        start = end;
    }
    return cells;
}

void TerminalView::paintPreedit(QPainter& painter) const {
    const int cursorRow = cursorDisplayRow();
    if (preeditText_.isEmpty() || cursorRow < 0 || cursorRow >= session_.rows()) {
        return;
    }
    // Composing text (an IME such as Vietnamese Telex keeps the current word marked) covers
    // whatever the shell drew under the cursor, such as a zsh autosuggestion, so each
    // grapheme takes whole cells on a cleared background instead of overdrawing them.
    const int baseline = textBaseline(QFontMetrics(font()), cellHeight_);
    QFont preeditFont = font();
    preeditFont.setUnderline(true);
    painter.setFont(preeditFont);
    painter.setPen(textColors_.readable(foreground_, background_));
    for (const PreeditCell& cell : preeditCells()) {
        painter.fillRect(cell.rect, background_);
        painter.drawText(cell.rect.left(), cell.rect.top() + baseline, cell.text);
    }
}

QRect TerminalView::cursorRect() const {
    QRect rect(leftPadding_ + session_.cursorPosition().col * cellWidth_,
               topPadding_ + cursorDisplayRow() * cellHeight_, cellWidth_, cellHeight_);
    for (const PreeditCell& cell : preeditCells()) {
        if (cell.start < preeditCursor_) {
            rect.translate(cell.rect.width(), 0);
        }
    }
    return rect;
}

void TerminalView::paintCursor(QPainter& painter) const {
    constexpr int lineWidth = 2;
    QRect cursor = cursorRect();
    QColor color = cursorColor_;
    switch (cursorShape_) {
    case TerminalCursorShape::Block:
        color.setAlpha(150); // The character under it stays readable.
        break;
    case TerminalCursorShape::Bar:
        cursor.setWidth(lineWidth);
        break;
    case TerminalCursorShape::Underline:
        cursor.setTop(cursor.bottom() - lineWidth + 1);
        break;
    }
    painter.fillRect(cursor, color);
}

int TerminalView::cursorDisplayRow() const {
    const int firstScreenRow = session_.alternateScreen() ? 0 : session_.historyLineCount();
    return firstScreenRow + session_.cursorPosition().row - historyOffset();
}

bool TerminalView::cursorInView() const {
    const int row = cursorDisplayRow();
    return session_.cursorVisible() && row >= 0 && row < session_.rows();
}

void TerminalView::setCursorStyle(const TerminalCursorShape shape, const bool blink) {
    if (shape == cursorShape_ && blink == cursorBlink_) {
        return;
    }
    cursorShape_ = shape;
    cursorBlink_ = blink;
    updateCursorBlink();
    requestRender();
}

void TerminalView::updateCursorBlink() {
    if (cursorBlink_ && hasFocus() && cursorInView()) {
        if (!cursorTimer_->isActive()) {
            cursorTimer_->start();
        }
        return;
    }
    cursorTimer_->stop();
    cursorBlinkOn_ = true;
}

void TerminalView::blinkCursor() {
    // The cursor may already be elsewhere than on screen, where it would show a second time.
    if (session_.synchronizedOutput() || session_.hasUnannouncedOutput()) {
        return;
    }
    cursorBlinkOn_ = !cursorBlinkOn_;
    if (renderPending_) {
        return; // The next frame paints everything, this phase too.
    }
    // One pixel more on each side covers the rounding of a fractional screen scale.
    viewport()->update(cursorRect().adjusted(-1, -1, 1, 1));
}

void TerminalView::requestRender() {
    renderPending_ = true;
    if (!renderTimer_->isActive()) {
        renderPending_ = false;
        viewport()->update();
        renderTimer_->start();
    }
}

QColor TerminalView::colorFor(VTermColor color, const bool foreground) const {
    if ((foreground && VTERM_COLOR_IS_DEFAULT_FG(&color)) ||
        (!foreground && VTERM_COLOR_IS_DEFAULT_BG(&color))) {
        return foreground ? foreground_ : background_;
    }
    session_.convertColorToRgb(color);
    return QColor(color.rgb.red, color.rgb.green, color.rgb.blue);
}

VTermScreenCell TerminalView::cellAtVisiblePosition(const int displayRow, const int column) const {
    return session_.cellAt(historyOffset() + displayRow, column);
}

// paintCells calls the functions below for every cell. They stay in this file so that the compiler
// can inline them.
int TerminalView::historyOffset() const {
    return session_.alternateScreen() ? 0 : verticalScrollBar()->value();
}

bool TerminalView::cellIsSelected(const int absoluteRow, const int column) const {
    if (!selectionActive_) {
        return false;
    }
    CellPosition first = selectionAnchor_;
    CellPosition last = selectionHead_;
    if (positionLess(last, first)) {
        std::swap(first, last);
    }
    const CellPosition cell{absoluteRow, column};
    return !positionLess(cell, first) && !positionLess(last, cell);
}

int TerminalView::searchMatchAt(const int absoluteRow, const int column) const {
    auto match = std::lower_bound(
        searchMatches_.cbegin(), searchMatches_.cend(), absoluteRow,
        [](const SearchMatch& candidate, const int row) { return candidate.row < row; });
    for (; match != searchMatches_.cend() && match->row == absoluteRow; ++match) {
        if (column >= match->firstColumn && column <= match->lastColumn) {
            return static_cast<int>(std::distance(searchMatches_.cbegin(), match));
        }
    }
    return -1;
}

bool TerminalView::positionLess(const CellPosition left, const CellPosition right) noexcept {
    return left.row < right.row || (left.row == right.row && left.column < right.column);
}

} // namespace faifocode
