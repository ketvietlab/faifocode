#include "terminal/TerminalView.h"

#include "terminal/TerminalSession.h"
#include "ui/MessageDialog.h"

#include <QApplication>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollBar>
#include <QSettings>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

constexpr auto automaticMarksKey = "terminal/automaticallyMarkPromptLines";

} // namespace

bool TerminalView::automaticallyMarksPromptLines() {
    return QSettings().value(QLatin1StringView(automaticMarksKey), true).toBool();
}

void TerminalView::setAutomaticallyMarksPromptLines(const bool automatic) {
    QSettings().setValue(QLatin1StringView(automaticMarksKey), automatic);
}

void TerminalView::markPromptLine() {
    const std::optional<qint64> line = session_.cursorLine();
    if (line && !session_.mouseTrackingEnabled() && automaticallyMarksPromptLines())
        session_.marks().add({*line, TerminalMarkKind::Mark, TerminalMarkOrigin::Prompt, {}});
}

qint64 TerminalView::topLine() const { return session_.firstLine() + historyOffset(); }

bool TerminalView::jumpedLineIsCurrent() const {
    return jumpedLine_ && topLine() == jumpedTopLine_ && *jumpedLine_ >= session_.firstLine();
}

std::pair<qint64, qint64> TerminalView::linesToMark() const {
    if (selectionActive_) {
        const auto [first, last] = std::minmax(selectionAnchor_.row, selectionHead_.row);
        return {session_.firstLine() + first, session_.firstLine() + last};
    }
    const qint64 line = contextLine_            ? *contextLine_
                        : jumpedLineIsCurrent() ? *jumpedLine_
                                                : session_.cursorLine().value_or(topLine());
    return {line, line};
}

void TerminalView::markLine() {
    if (!session_.alternateScreen())
        session_.marks().add({linesToMark().first, TerminalMarkKind::Mark, {}, {}});
}

void TerminalView::unmarkLine() {
    if (session_.alternateScreen())
        return;
    const auto [first, last] = linesToMark();
    session_.marks().remove(first, last);
}

void TerminalView::insertBookmark(const QString& name) {
    if (!session_.alternateScreen())
        session_.marks().add({linesToMark().first, TerminalMarkKind::Bookmark, {}, name});
}

void TerminalView::insertNamedBookmark() {
    if (session_.alternateScreen())
        return;
    // Output may go on while the dialog is open, so the line is the one the user saw.
    const qint64 line = linesToMark().first;
    const QPointer<TerminalView> self = this;
    const std::optional<QString> name =
        message_dialog::text(this, QStringLiteral("Insert Bookmark"), QStringLiteral("Name"), {},
                             TerminalMarks::maximumNameLength, QStringLiteral("Insert"));
    if (self && name && line >= session_.firstLine())
        session_.marks().add({line, TerminalMarkKind::Bookmark, {}, *name});
}

QList<TerminalMark> TerminalView::bookmarks() const {
    QList<TerminalMark> found;
    for (const TerminalMark& mark : session_.marks().all())
        if (mark.kind == TerminalMarkKind::Bookmark)
            found.append(mark);
    return found;
}

QString TerminalView::bookmarkTitle(const TerminalMark& bookmark) const {
    if (!bookmark.name.isEmpty())
        return bookmark.name;
    const qint64 row = bookmark.line - session_.firstLine();
    const QString text = session_.alternateScreen()
                             ? QString()
                             : session_.lineText(static_cast<int>(row)).simplified();
    return text.isEmpty() ? QStringLiteral("Line %1").arg(row + 1) : text;
}

void TerminalView::jumpToLine(const qint64 line) {
    if (session_.alternateScreen() || line < session_.firstLine())
        return;
    QScrollBar* bar = verticalScrollBar();
    bar->setValue(static_cast<int>(std::min<qint64>(line - session_.firstLine(), bar->maximum())));
    jumpedLine_ = line;
    jumpedTopLine_ = topLine();
    viewport()->update();
}

void TerminalView::jumpToMark(const TerminalMarkKind kind, const bool backwards) {
    if (session_.alternateScreen())
        return;
    // From the mark last jumped to while the view is still there, else from the cursor at the
    // bottom or the first visible line above it.
    const QScrollBar* bar = verticalScrollBar();
    const qint64 from = jumpedLineIsCurrent()            ? *jumpedLine_
                        : bar->value() == bar->maximum() ? session_.cursorLine().value_or(topLine())
                                                         : topLine();
    const std::optional<qint64> line =
        backwards ? session_.marks().previous(kind, from) : session_.marks().next(kind, from);
    if (line) {
        jumpToLine(*line);
    } else if (!backwards) {
        jumpedLine_.reset();
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        viewport()->update();
    }
}

void TerminalView::selectBetweenMarks() {
    const std::optional<qint64> cursor = session_.cursorLine();
    if (!cursor)
        return;
    const QScrollBar* bar = verticalScrollBar();
    const bool elsewhere = contextLine_ || jumpedLineIsCurrent() || bar->value() != bar->maximum();
    const qint64 from = contextLine_            ? *contextLine_
                        : jumpedLineIsCurrent() ? *jumpedLine_
                        : elsewhere             ? topLine()
                                                : *cursor;
    // Without the marked lines themselves: with prompts marked, this is a command's output.
    const std::optional<qint64> start =
        session_.marks().previous(TerminalMarkKind::Mark, elsewhere ? from + 1 : from);
    const qint64 first = start ? *start + 1 : session_.firstLine();
    const qint64 last =
        (elsewhere ? session_.marks().next(TerminalMarkKind::Mark, from) : std::nullopt)
            .value_or(*cursor) -
        1;
    clearSelection();
    if (first > last)
        return;
    selectionAnchor_ = CellPosition{static_cast<int>(first - session_.firstLine()), 0};
    selectionHead_ =
        CellPosition{static_cast<int>(last - session_.firstLine()), session_.columns() - 1};
    selectionActive_ = true;
    viewport()->update();
}

void TerminalView::clearToPreviousMark() {
    const std::optional<qint64> cursor = session_.cursorLine();
    if (!cursor)
        return;
    const auto mark = session_.marks().previous(TerminalMarkKind::Mark, *cursor);
    if (!mark)
        return;
    clearSelection();
    forgetTypedText();
    jumpedLine_.reset();
    session_.removeLinesBeforeCursor(*mark);
}

void TerminalView::paintMarks(QPainter& painter) const {
    const QList<TerminalMark>& marks = session_.marks().all();
    if (marks.isEmpty() || session_.alternateScreen())
        return;
    const qint64 top = topLine();
    const qint64 current = jumpedLineIsCurrent() ? *jumpedLine_ : -1;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    auto mark = std::lower_bound(
        marks.cbegin(), marks.cend(), top,
        [](const TerminalMark& candidate, const qint64 line) { return candidate.line < line; });
    for (; mark != marks.cend() && mark->line < top + session_.rows(); ++mark) {
        const int row = static_cast<int>(mark->line - top);
        const QRectF line(0, topPadding_ + row * cellHeight_, viewport()->width(), cellHeight_);
        if (mark->kind == TerminalMarkKind::Bookmark) {
            paintBookmark(painter, *mark, line);
            continue;
        }
        // The ribbon of a bookmark on the same line takes the bracket's place.
        if (const auto following = std::next(mark);
            following != marks.cend() && following->line == mark->line)
            continue;
        QColor color = mark->line == current ? cursorColor_ : foreground_;
        if (mark->line != current)
            color.setAlpha(120);
        const qreal inset = cellHeight_ / 5.0;
        QPainterPath bracket;
        bracket.moveTo(7.5, line.top() + inset);
        bracket.lineTo(4.5, line.top() + inset);
        bracket.lineTo(4.5, line.bottom() - inset);
        bracket.lineTo(7.5, line.bottom() - inset);
        painter.strokePath(bracket, QPen(color, mark->line == current ? 2.0 : 1.0));
    }
    painter.restore();
}

void TerminalView::paintBookmark(QPainter& painter, const TerminalMark& bookmark,
                                 const QRectF& line) const {
    const qreal inset = cellHeight_ / 5.0;
    QPainterPath ribbon;
    ribbon.addPolygon(QPolygonF{{2.0, line.top() + inset},
                                {8.0, line.top() + inset},
                                {8.0, line.bottom() - inset},
                                {5.0, line.bottom() - inset - 3},
                                {2.0, line.bottom() - inset}});
    ribbon.closeSubpath();
    painter.fillPath(ribbon, cursorColor_);
    if (bookmark.name.isEmpty())
        return;

    // The name goes in the space the line's text leaves at its end, never over the text.
    const int row = static_cast<int>(bookmark.line - session_.firstLine());
    int columns = session_.columns();
    while (columns > 0 && session_.cellAt(row, columns - 1).chars[0] == 0U)
        --columns;
    constexpr int padding = 6;
    constexpr int minimumWidth = 36;
    QFont nameFont = QApplication::font();
    nameFont.setPixelSize(std::max(8, font().pixelSize() - 2));
    const QFontMetrics metrics(nameFont);
    const int space =
        static_cast<int>(line.right()) - leftPadding_ * 2 - columns * cellWidth_ - cellWidth_;
    if (space < minimumWidth)
        return;
    const QString name = metrics.elidedText(bookmark.name, Qt::ElideRight, space - padding * 2);
    const qreal width = metrics.horizontalAdvance(name) + padding * 2;
    const QRectF label(line.right() - leftPadding_ - width, line.top() + 2, width,
                       line.height() - 4);
    QColor fill = cursorColor_;
    fill.setAlpha(46);
    QPainterPath shape;
    shape.addRoundedRect(label, 4, 4);
    painter.fillPath(shape, fill);
    painter.setFont(nameFont);
    painter.setPen(foreground_);
    painter.drawText(label, Qt::AlignCenter, name);
}

} // namespace faifocode
