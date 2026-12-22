#include "terminal/TerminalView.h"

#include "terminal/TerminalSession.h"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QTextBoundaryFinder>
#include <QTimer>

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

    const VTermPos cursor = session_.cursorPosition();
    const int cursorDisplayRow =
        (session_.alternateScreen() ? 0 : session_.historyLineCount()) + cursor.row - offset;
    int preeditCursorOffset = 0;
    if (!preeditText_.isEmpty() && cursorDisplayRow >= 0 && cursorDisplayRow < session_.rows()) {
        // Composing text (an IME such as Vietnamese Telex keeps the current word marked) covers
        // whatever the shell drew under the cursor, such as a zsh autosuggestion, so each
        // grapheme takes whole cells on a cleared background instead of overdrawing them.
        const int preeditY = topPadding_ + cursorDisplayRow * cellHeight_;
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
    if (session_.cursorVisible() && cursorBlinkOn_ && hasFocus() && cursorDisplayRow >= 0 &&
        cursorDisplayRow < session_.rows()) {
        const QRect cursorRect(leftPadding_ + cursor.col * cellWidth_ + preeditCursorOffset,
                               topPadding_ + cursorDisplayRow * cellHeight_, cellWidth_,
                               cellHeight_);
        QColor translucentCursor = cursorColor_;
        translucentCursor.setAlpha(150);
        painter.fillRect(cursorRect, translucentCursor);
    }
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

} // namespace faifocode
