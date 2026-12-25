#include "terminal/TerminalView.h"

#include "terminal/TerminalSession.h"
#include "ui/MessageDialog.h"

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
    const std::optional<qint64> line = session_.currentLine();
    if (line && !session_.mouseTrackingEnabled() && automaticallyMarksPromptLines())
        session_.marks().add({*line, TerminalMarkKind::Mark, TerminalMarkOrigin::Prompt, {}});
}

qint64 TerminalView::topLine() const { return session_.lineAt(historyOffset()); }

bool TerminalView::jumpedLineIsCurrent() const {
    return jumpedLine_ && topLine() == jumpedTopLine_ && session_.rowOfLine(*jumpedLine_) >= 0;
}

void TerminalView::forgetJumpedLine() {
    if (!jumpedLine_)
        return;
    jumpedLine_.reset();
    requestRender(); // Its mark is drawn highlighted.
}

std::pair<qint64, qint64> TerminalView::linesToMark() const {
    if (selectionActive_) {
        const auto [first, last] = std::minmax(selectionAnchor_.row, selectionHead_.row);
        return {session_.lineAt(first), session_.lineAt(last)};
    }
    const qint64 line = contextLine_            ? *contextLine_
                        : jumpedLineIsCurrent() ? *jumpedLine_
                                                : session_.currentLine().value_or(topLine());
    return {line, line};
}

void TerminalView::addMark(const TerminalMark& mark) {
    // The line may have gone while a menu or dialog was open, and the alternate screen has none.
    if (session_.rowOfLine(mark.line) >= 0)
        session_.marks().add(mark);
}

void TerminalView::markLine() { addMark({linesToMark().first, TerminalMarkKind::Mark, {}, {}}); }

void TerminalView::unmarkLine() {
    if (session_.alternateScreen())
        return;
    const auto [first, last] = linesToMark();
    session_.marks().remove(first, last);
}

void TerminalView::insertBookmark(const QString& name) {
    addMark({linesToMark().first, TerminalMarkKind::Bookmark, {}, name});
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
    if (self && name)
        addMark({line, TerminalMarkKind::Bookmark, {}, *name});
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
    const int row = session_.rowOfLine(bookmark.line);
    if (row < 0) // Behind the alternate screen.
        return QStringLiteral("Bookmark");
    const QString text = session_.lineText(row).simplified();
    return text.isEmpty() ? QStringLiteral("Line %1").arg(row + 1) : text;
}

void TerminalView::jumpToLine(const qint64 line) {
    const int row = session_.rowOfLine(line);
    if (row < 0)
        return;
    QScrollBar* bar = verticalScrollBar();
    bar->setValue(std::min(row, bar->maximum()));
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
    const qint64 from = jumpedLineIsCurrent() ? *jumpedLine_
                        : bar->value() == bar->maximum()
                            ? session_.currentLine().value_or(topLine())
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
    const std::optional<qint64> cursor = session_.currentLine();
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
    const qint64 first = start ? *start + 1 : session_.lineAt(0);
    const qint64 last =
        (elsewhere ? session_.marks().next(TerminalMarkKind::Mark, from) : std::nullopt)
            .value_or(*cursor) -
        1;
    clearSelection();
    if (first > last)
        return;
    selectionAnchor_ = CellPosition{session_.rowOfLine(first), 0};
    selectionHead_ = CellPosition{session_.rowOfLine(last), session_.columns() - 1};
    selectionActive_ = true;
    viewport()->update();
}

void TerminalView::clearToPreviousMark() {
    const std::optional<qint64> cursor = session_.currentLine();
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

void TerminalView::paintMarks(QPainter& painter, const CellArea& cells,
                              const QVector<TerminalCommand>& commands) const {
    const QList<TerminalMark>& marks = session_.marks().all();
    if (marks.isEmpty() || session_.alternateScreen())
        return;
    const qint64 top = topLine();
    const qint64 current = jumpedLineIsCurrent() ? *jumpedLine_ : -1;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    auto mark = std::lower_bound(
        marks.cbegin(), marks.cend(), top + cells.firstRow,
        [](const TerminalMark& candidate, const qint64 line) { return candidate.line < line; });
    for (; mark != marks.cend() && mark->line <= top + cells.lastRow; ++mark) {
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
        // So does the state of a command that starts here.
        if (std::any_of(commands.cbegin(), commands.cend(),
                        [absoluteRow = historyOffset() + row](const TerminalCommand& command) {
                            return command.promptRow == absoluteRow;
                        }))
            continue;
        QColor color =
            mark->line == current ? cursorColor_ : textColors_.readable(foreground_, background_);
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
    painter.fillRect(QRectF(0, line.top(), leftPadding_, line.height()), background_);
    painter.fillPath(ribbon, cursorColor_);
    if (bookmark.name.isEmpty())
        return;

    // The name goes in the space the line's text leaves at its end, never over the text.
    QRectF space = spaceAfterText(session_.rowOfLine(bookmark.line));
    const std::optional<TerminalCommand> command = session_.commandAtLine(bookmark.line);
    if (command && command->promptRow == session_.rowOfLine(bookmark.line))
        if (const QRectF taken = commandLabelRect(*command); !taken.isEmpty())
            space.setRight(taken.left() - cellWidth_);
    constexpr int padding = 6;
    constexpr int minimumWidth = 36;
    const QFont nameFont = noteFont();
    const QFontMetrics metrics(nameFont);
    if (space.width() < minimumWidth)
        return;
    const QString name = metrics.elidedText(bookmark.name, Qt::ElideRight,
                                            static_cast<int>(space.width()) - padding * 2);
    const qreal width = metrics.horizontalAdvance(name) + padding * 2;
    const QRectF label(space.right() - width, line.top() + 2, width, line.height() - 4);
    QColor fill = cursorColor_;
    fill.setAlpha(46);
    QPainterPath shape;
    shape.addRoundedRect(label, 4, 4);
    painter.fillPath(shape, fill);
    painter.setFont(nameFont);
    painter.setPen(textColors_.readable(foreground_, blendedOver(fill, background_)));
    painter.drawText(label, Qt::AlignCenter, name);
}

} // namespace faifocode
