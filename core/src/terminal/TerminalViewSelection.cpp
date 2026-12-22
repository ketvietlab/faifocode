#include "terminal/TerminalView.h"

#include "FaifoDialog.h"
#include "terminal/PasteQuestion.h"
#include "terminal/TerminalSession.h"

#include <QApplication>
#include <QClipboard>
#include <QMouseEvent>
#include <QStringList>
#include <QWheelEvent>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace faifocode {

// The question belongs to the window, so it would outlive a closed tab. Deleting it sends no
// answer and, unlike reject(), gives no focus back to a view that is going away.
TerminalView::~TerminalView() { delete pasteQuestion_.data(); }

void TerminalView::pasteClipboard() {
    if (pasteQuestion_ != nullptr)
        return;
    const QString text = QApplication::clipboard()->text();
    const PasteGuardSettings settings = PasteGuardSettings::load();
    const PasteReview review =
        paste_guard::review(text, session_.bracketedPasteEnabled(), settings.lineLimit);
    if (settings.ask && review.risky())
        askThenPaste(text, review.runsLines, settings.lineLimit);
    else
        paste(text);
}

void TerminalView::paste(const QString& text) {
    forgetTypedText();
    session_.sendPaste(text);
}

void TerminalView::askThenPaste(const QString& text, const bool runsLines, const int lineLimit) {
    pasteQuestion_ = askBeforePaste(
        this, text, paste_guard::review(text, !runsLines, lineLimit),
        [view = QPointer<TerminalView>(this), text, runsLines, lineLimit](PasteChoice choice) {
            if (view == nullptr)
                return;
            view->pasteQuestion_.clear();
            if (choice == PasteChoice::PasteAsOneLine) {
                view->paste(paste_guard::asOneLine(text));
            } else if (choice == PasteChoice::Paste) {
                // The program may have ended while the question was open. If line breaks would
                // run now and the question did not say so, ask again.
                const bool runsNow =
                    paste_guard::hasLineBreak(text) && !view->session_.bracketedPasteEnabled();
                if (runsNow && !runsLines)
                    view->askThenPaste(text, true, lineLimit);
                else
                    view->paste(text);
            }
        });
}

void TerminalView::copySelection() {
    const QString text = selectedText();
    if (text.isEmpty()) {
        return;
    }
    QClipboard* clipboard = QApplication::clipboard();
    clipboard->setText(text, QClipboard::Clipboard);
    if (clipboard->supportsSelection()) {
        clipboard->setText(text, QClipboard::Selection);
    }
}

void TerminalView::selectAll() {
    if (session_.contentLineCount() <= 0 || session_.columns() <= 0) {
        return;
    }
    selectionAnchor_ = CellPosition{0, 0};
    selectionHead_ = CellPosition{session_.contentLineCount() - 1, session_.columns() - 1};
    selectionActive_ = true;
    viewport()->update();
}

void TerminalView::clearSelection() {
    if (!selectionActive_) {
        return;
    }
    selectionActive_ = false;
    selecting_ = false;
    viewport()->update();
}

QString TerminalView::selectedText() const {
    if (!selectionActive_) {
        return {};
    }
    CellPosition first = selectionAnchor_;
    CellPosition last = selectionHead_;
    if (positionLess(last, first)) {
        std::swap(first, last);
    }

    QStringList lines;
    for (int row = first.row; row <= last.row; ++row) {
        const int firstColumn = row == first.row ? first.column : 0;
        const int lastColumn = row == last.row ? last.column : session_.columns() - 1;
        QString line;
        for (int column = firstColumn; column <= lastColumn; ++column) {
            const QString cellText = session_.textForCell(session_.cellAt(row, column));
            line.append(cellText.isEmpty() ? QStringLiteral(" ") : cellText);
        }
        while (line.endsWith(QLatin1Char(' '))) {
            line.chop(1);
        }
        lines.append(line);
    }
    return lines.join(QLatin1Char('\n'));
}

bool TerminalView::hasSelection() const noexcept { return selectionActive_; }

void TerminalView::mousePressEvent(QMouseEvent* event) {
    forgetTypedText();
    setFocus(Qt::MouseFocusReason);
    const bool selectionOverride = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (session_.mouseTrackingEnabled() && !selectionOverride) {
        const CellPosition position = viewportPositionForPoint(event->position().toPoint());
        int button = 0;
        if (event->button() == Qt::LeftButton) {
            button = 1;
        } else if (event->button() == Qt::MiddleButton) {
            button = 2;
        } else if (event->button() == Qt::RightButton) {
            button = 3;
        }
        session_.sendMouseMove(position.row, position.column, modifiersFor(event->modifiers()));
        if (button != 0) {
            session_.sendMouseButton(button, true, modifiersFor(event->modifiers()));
        }
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        selectionAnchor_ = positionForPoint(event->position().toPoint());
        selectionHead_ = selectionAnchor_;
        selectionActive_ = true;
        selecting_ = true;
        viewport()->update();
        event->accept();
        return;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void TerminalView::mouseMoveEvent(QMouseEvent* event) {
    const bool selectionOverride = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (session_.mouseTrackingEnabled() && !selectionOverride) {
        const CellPosition position = viewportPositionForPoint(event->position().toPoint());
        session_.sendMouseMove(position.row, position.column, modifiersFor(event->modifiers()));
        event->accept();
        return;
    }
    if (selecting_ && (event->buttons() & Qt::LeftButton) != 0) {
        selectionHead_ = positionForPoint(event->position().toPoint());
        viewport()->update();
        event->accept();
        return;
    }
    QAbstractScrollArea::mouseMoveEvent(event);
}

void TerminalView::mouseReleaseEvent(QMouseEvent* event) {
    const bool selectionOverride = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (session_.mouseTrackingEnabled() && !selectionOverride) {
        const CellPosition position = viewportPositionForPoint(event->position().toPoint());
        int button = 0;
        if (event->button() == Qt::LeftButton) {
            button = 1;
        } else if (event->button() == Qt::MiddleButton) {
            button = 2;
        } else if (event->button() == Qt::RightButton) {
            button = 3;
        }
        session_.sendMouseMove(position.row, position.column, modifiersFor(event->modifiers()));
        if (button != 0) {
            session_.sendMouseButton(button, false, modifiersFor(event->modifiers()));
        }
        event->accept();
        return;
    }
    if (selecting_ && event->button() == Qt::LeftButton) {
        selectionHead_ = positionForPoint(event->position().toPoint());
        selecting_ = false;
        viewport()->update();
        event->accept();
        return;
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (session_.mouseTrackingEnabled() && (event->modifiers() & Qt::ShiftModifier) == 0) {
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mouseDoubleClickEvent(event);
        return;
    }
    const CellPosition position = positionForPoint(event->position().toPoint());
    const QString line = session_.lineText(position.row, false);
    int first = std::clamp(position.column, 0, std::max(0, static_cast<int>(line.size()) - 1));
    int last = first;
    const auto isWord = [](const QChar character) {
        return character.isLetterOrNumber() || character == QLatin1Char('_') ||
               character == QLatin1Char('-') || character == QLatin1Char('.') ||
               character == QLatin1Char('/') || character == QLatin1Char('~');
    };
    const bool word = !line.isEmpty() && isWord(line.at(first));
    while (first > 0 && (isWord(line.at(first - 1)) == word) && !line.at(first - 1).isSpace()) {
        --first;
    }
    while (last + 1 < line.size() && (isWord(line.at(last + 1)) == word) &&
           !line.at(last + 1).isSpace()) {
        ++last;
    }
    selectionAnchor_ = CellPosition{position.row, first};
    selectionHead_ = CellPosition{position.row, last};
    selectionActive_ = true;
    selecting_ = false;
    viewport()->update();
    event->accept();
}

void TerminalView::wheelEvent(QWheelEvent* event) {
    if (session_.mouseTrackingEnabled() && (event->modifiers() & Qt::ShiftModifier) == 0) {
        const int delta =
            event->angleDelta().y() != 0 ? event->angleDelta().y() : event->pixelDelta().y();
        if (delta != 0) {
            const CellPosition position = viewportPositionForPoint(event->position().toPoint());
            const VTermModifier modifiers = modifiersFor(event->modifiers());
            session_.sendMouseMove(position.row, position.column, modifiers);
            const int button = delta > 0 ? 4 : 5;
            const int clicks = std::clamp(std::abs(delta) / 120, 1, 10);
            for (int click = 0; click < clicks; ++click) {
                session_.sendMouseButton(button, true, modifiers);
                session_.sendMouseButton(button, false, modifiers);
            }
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void TerminalView::adjustSelectionForTrimmedHistory(const int lineCount) {
    if (!selectionActive_ || lineCount <= 0) {
        return;
    }
    if (selectionAnchor_.row < lineCount || selectionHead_.row < lineCount) {
        clearSelection();
        return;
    }
    selectionAnchor_.row -= lineCount;
    selectionHead_.row -= lineCount;
}

TerminalView::CellPosition TerminalView::positionForPoint(const QPoint& point) const {
    CellPosition position = viewportPositionForPoint(point);
    position.row += historyOffset();
    return position;
}

TerminalView::CellPosition TerminalView::viewportPositionForPoint(const QPoint& point) const {
    const int displayRow =
        std::clamp((point.y() - topPadding_) / cellHeight_, 0, std::max(0, session_.rows() - 1));
    const int column =
        std::clamp((point.x() - leftPadding_) / cellWidth_, 0, std::max(0, session_.columns() - 1));
    return CellPosition{displayRow, column};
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

bool TerminalView::positionLess(const CellPosition left, const CellPosition right) noexcept {
    return left.row < right.row || (left.row == right.row && left.column < right.column);
}

} // namespace faifocode
