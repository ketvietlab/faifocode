#include "terminal/TerminalView.h"

#include "terminal/TerminalLinkPointer.h"
#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QScrollBar>
#include <QTextBoundaryFinder>
#include <QTimer>

#include <algorithm>
#include <iterator>
#include <utility>

namespace faifocode {

void TerminalView::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event)
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), background_);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const int offset = historyOffset();
    const QFont baseFont = font();
    const QFontMetrics baseMetrics(baseFont);
    const int baseline = baseMetrics.ascent() + qMax(0, (cellHeight_ - baseMetrics.height()) / 2);
    for (int row = 0; row < session_.rows(); ++row) {
        const int y = topPadding_ + row * cellHeight_;
        if (y >= viewport()->height()) {
            break;
        }
        const int absoluteRow = offset + row;
        int span = 1;
        for (int column = 0; column < session_.columns(); column += span) {
            VTermScreenCell cell = cellAtVisiblePosition(row, column);
            // A double-width character is filled and drawn as one piece: filling its right cell
            // afterwards would cover half of it.
            span = TerminalSession::isWide(cell) ? 2 : 1;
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
            const int matchIndex = searchMatchAt(absoluteRow, column);
            if (matchIndex >= 0) {
                painter.fillRect(cellRect, matchIndex == currentSearchMatch_ ? currentSearchColor_
                                                                             : searchColor_);
            }
            if (cellIsSelected(absoluteRow, column) ||
                (span == 2 && cellIsSelected(absoluteRow, column + 1))) {
                painter.fillRect(cellRect, selectionColor_);
            }

            const QString text = session_.textForCell(cell);
            if (!text.isEmpty() && cell.attrs.conceal == 0U) {
                QFont drawFont = baseFont;
                drawFont.setBold(cell.attrs.bold != 0U);
                drawFont.setItalic(cell.attrs.italic != 0U);
                drawFont.setUnderline(cell.attrs.underline != 0U);
                drawFont.setStrikeOut(cell.attrs.strike != 0U);
                painter.setFont(drawFont);
                painter.setPen(foreground);
                painter.drawText(cellRect.left(), cellRect.top() + baseline, text);
            }
        }
    }
    links_->paint(painter, foreground_);

    const QVector<TerminalCommand> commands =
        session_.commandsInRows(offset, offset + session_.rows() - 1);
    paintCommands(painter, commands);
    paintMarks(painter, commands);

    const VTermPos cursor = session_.cursorPosition();
    const int cursorRow = cursorDisplayRow();
    int preeditCursorOffset = 0;
    if (!preeditText_.isEmpty() && cursorRow >= 0 && cursorRow < session_.rows()) {
        // Composing text (an IME such as Vietnamese Telex keeps the current word marked) covers
        // whatever the shell drew under the cursor, such as a zsh autosuggestion, so each
        // grapheme takes whole cells on a cleared background instead of overdrawing them.
        const int preeditY = topPadding_ + cursorRow * cellHeight_;
        QFont preeditFont = baseFont;
        preeditFont.setUnderline(true);
        painter.setFont(preeditFont);
        painter.setPen(foreground_);
        QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, preeditText_);
        int start = 0;
        int cellColumn = cursor.col;
        while (start < preeditText_.size()) {
            graphemes.setPosition(start);
            int end = static_cast<int>(graphemes.toNextBoundary());
            if (end <= start) {
                end = static_cast<int>(preeditText_.size());
            }
            const QString grapheme = preeditText_.mid(start, end - start);
            const int span =
                baseMetrics.horizontalAdvance(grapheme) > cellWidth_ + cellWidth_ / 2 ? 2 : 1;
            const QRect cellRect(leftPadding_ + cellColumn * cellWidth_, preeditY,
                                 span * cellWidth_, cellHeight_);
            painter.fillRect(cellRect, background_);
            painter.drawText(cellRect.left(), cellRect.top() + baseline, grapheme);
            if (start < preeditCursor_) {
                preeditCursorOffset += span * cellWidth_;
            }
            cellColumn += span;
            start = end;
        }
    }
    if (cursorBlinkOn_ && hasFocus() && cursorInView()) {
        paintCursor(painter, QRect(leftPadding_ + cursor.col * cellWidth_ + preeditCursorOffset,
                                   topPadding_ + cursorRow * cellHeight_, cellWidth_, cellHeight_));
    }
}

void TerminalView::paintCursor(QPainter& painter, const QRect& cell) const {
    constexpr int lineWidth = 2;
    QRect cursor = cell;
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

// paintEvent calls the functions below for every cell. They stay in this file so that the compiler
// can inline them; calls into another file show up as idle CPU on each cursor blink.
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
