// The part of TerminalView that shows commands as blocks and acts on them. Their text is program
// output, which may be forged: it is shown as plain text, and only Re-run sends it anywhere.
#include "terminal/TerminalView.h"

#include "FaifoDialog.h"
#include "terminal/PasteQuestion.h"
#include "terminal/TerminalSession.h"

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolTip>

#include <algorithm>

namespace faifocode {
namespace {

constexpr int maximumToolTipCommand = 200;
constexpr int ansiRed = 1;
constexpr int ansiGreen = 2;

// The command without the line breaks at its end, which would press Return.
QString textToPlace(QString command) {
    while (command.endsWith(QLatin1Char('\n')) || command.endsWith(QLatin1Char('\r')))
        command.chop(1);
    return command;
}

// Empty when the command ended and nobody knows how long it took.
QString labelText(const TerminalCommand& command) {
    if (command.isRunning())
        return QStringLiteral("Running");
    return command.hasDuration() ? terminal_command::duration(command.milliseconds()) : QString();
}

} // namespace

std::optional<TerminalCommand> TerminalView::currentCommand() const {
    if (contextLine_)
        return session_.commandAtLine(*contextLine_);
    const QScrollBar* bar = verticalScrollBar();
    const bool scrolled = bar->value() != bar->maximum();
    const bool chosen = selectionActive_ || jumpedLineIsCurrent();
    return session_.commandBefore(scrolled && !chosen ? topLine() : linesToMark().first);
}

void TerminalView::copyCommand(const quint64 id) {
    const std::optional<TerminalCommand> command = session_.command(id);
    if (command && !command->command.isEmpty())
        QApplication::clipboard()->setText(paste_guard::withoutControlCharacters(command->command));
}

void TerminalView::copyCommandOutput(const quint64 id) {
    const std::optional<TerminalCommandBlock> block = session_.commandBlock(id);
    if (!block || (block->output.isEmpty() && !block->command.outputIsComplete)) {
        emit statusMessageRequested(tr("The output is no longer in the scrollback."));
        return;
    }
    if (block->output.isEmpty()) {
        emit statusMessageRequested(tr("The command printed no output."));
        return;
    }
    QApplication::clipboard()->setText(block->output);
    if (!block->command.outputIsComplete)
        emit statusMessageRequested(
            tr("Copied the end of the output. Its start is no longer in the scrollback."));
}

void TerminalView::selectCommandOutput(const quint64 id) {
    const std::optional<TerminalCommand> command = session_.command(id);
    if (!command || command->outputEndRow <= command->outputRow) {
        emit statusMessageRequested(command && command->outputIsComplete
                                        ? tr("The command printed no output.")
                                        : tr("The output is no longer in the scrollback."));
        return;
    }
    clearSelection();
    const int columns = session_.columns();
    const int lastColumn = command->outputEndColumn > 0 && command->outputEndColumn < columns
                               ? command->outputEndColumn - 1
                               : columns - 1;
    selectionAnchor_ = CellPosition{command->outputRow, 0};
    selectionHead_ = CellPosition{command->outputEndRow - 1, lastColumn};
    selectionActive_ = true;
    QScrollBar* bar = verticalScrollBar();
    if (command->outputRow < bar->value() || command->outputRow >= bar->value() + session_.rows())
        bar->setValue(std::min(command->outputRow, bar->maximum()));
    viewport()->update();
    if (!command->outputIsComplete)
        emit statusMessageRequested(
            tr("Selected the end of the output. Its start is no longer in the scrollback."));
}

bool TerminalView::promptIsFree() const {
    return session_.takesInput() && !session_.alternateScreen() && !session_.commandIsRunning();
}

bool TerminalView::awaitsConnection() const {
    return session_.isRunning() && !session_.takesInput();
}

bool TerminalView::commandIsRunning() const { return session_.commandIsRunning(); }

bool TerminalView::canRerunCommand(const TerminalCommand& command) const {
    return promptIsFree() && command.commandIsExact && !textToPlace(command.command).isEmpty();
}

void TerminalView::rerunCommand(const quint64 id) {
    const std::optional<TerminalCommand> command = session_.command(id);
    if (!command || !canRerunCommand(*command) || pasteQuestion_ != nullptr)
        return;
    const QString text = textToPlace(command->command);
    const PasteGuardSettings settings = PasteGuardSettings::load();
    const PasteReview review =
        paste_guard::review(text, session_.promptKeepsLineBreaks(), settings.lineLimit);
    // The setting is about pasting. Lines that would run are never placed without an answer.
    if (review.runsLines || (settings.ask && review.risky()))
        askThenPlace(text, review.runsLines);
    else
        placeAtPrompt(text);
}

void TerminalView::askThenPlace(const QString& command, const bool runsLines) {
    const int lineLimit = PasteGuardSettings::load().lineLimit;
    pasteQuestion_ = askBeforePaste(
        this, command, paste_guard::review(command, !runsLines, lineLimit),
        [view = QPointer<TerminalView>(this), command](const PasteChoice choice) {
            if (view == nullptr)
                return;
            view->pasteQuestion_.clear();
            // A command may have started, or the shell or its connection ended, while the question
            // was open.
            if (choice == PasteChoice::Cancel || !view->promptIsFree())
                return;
            if (choice == PasteChoice::PasteAsOneLine)
                view->placeAtPrompt(paste_guard::asOneLine(command));
            else if (paste_guard::hasLineBreak(command) && !view->session_.promptKeepsLineBreaks())
                view->askThenPlace(command, true);
            else
                view->placeAtPrompt(command);
        },
        PasteSource::Command);
}

void TerminalView::placeAtPrompt(QString command) {
    // Outside a bracketed paste Tab asks the shell to complete a name.
    if (!session_.promptKeepsLineBreaks())
        command.replace(QLatin1Char('\t'), QLatin1Char(' '));
    clearSelection();
    forgetJumpedLine();
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    paste(command);
    setFocus();
}

void TerminalView::setCommandActions(const QList<TerminalCommandAction>& actions) {
    commandActions_ = actions;
}

void TerminalView::runCommandAction(const TerminalCommandAction& action, const quint64 id) {
    if (const std::optional<TerminalCommandBlock> block = session_.commandBlock(id);
        block && action.run)
        action.run(*block);
}

void TerminalView::setSelectionActions(const QList<TerminalSelectionAction>& actions) {
    selectionActions_ = actions;
}

void TerminalView::runSelectionAction(const TerminalSelectionAction& action) {
    if (const std::optional<TerminalSelection> selected = selection(); selected && action.run)
        action.run(*selected);
}

std::optional<TerminalSelection> TerminalView::selection() const {
    TerminalSelection selected{selectedText(), std::nullopt, session_.machineName()};
    if (selected.text.trimmed().isEmpty())
        return std::nullopt;
    const auto [first, last] = std::minmax(selectionAnchor_, selectionHead_, positionLess);
    for (const TerminalCommand& command : session_.commandsInRows(first.row, last.row)) {
        const bool startsInside = first.row >= command.outputRow;
        // The next prompt can share the last row of output.
        const bool endsInside =
            last.row < command.outputEndRow - 1 ||
            (last.row == command.outputEndRow - 1 &&
             (command.outputEndColumn == 0 || last.column < command.outputEndColumn));
        if (startsInside && endsInside)
            selected.command = command;
    }
    return selected;
}

QColor TerminalView::commandColor(const TerminalCommand& command) const {
    if (command.isRunning())
        return cursorColor_;
    if (!command.exitCode) {
        QColor color = textColors_.readable(foreground_, background_);
        color.setAlpha(150);
        return color;
    }
    VTermColor color;
    vterm_color_indexed(&color, *command.exitCode == 0 ? ansiGreen : ansiRed);
    return textColors_.readable(colorFor(color, true), background_);
}

QFont TerminalView::noteFont() const {
    QFont note = QApplication::font();
    note.setPixelSize(std::max(8, font().pixelSize() - 2));
    return note;
}

QRectF TerminalView::spaceAfterText(const int absoluteRow) const {
    int columns = session_.columns();
    while (columns > 0 && session_.cellAt(absoluteRow, columns - 1).chars[0] == 0U)
        --columns;
    const qreal left = leftPadding_ + (columns + 1) * cellWidth_;
    const qreal top = topPadding_ + (absoluteRow - historyOffset()) * cellHeight_;
    return {left, top, std::max(0.0, viewport()->width() - leftPadding_ - left),
            static_cast<qreal>(cellHeight_)};
}

QRectF TerminalView::commandLabelRect(const TerminalCommand& command) const {
    if (command.promptRow < 0)
        return {};
    const QRectF space = spaceAfterText(command.promptRow);
    const qreal width = QFontMetrics(noteFont()).horizontalAdvance(labelText(command));
    return width > space.width()
               ? QRectF()
               : QRectF(space.right() - width, space.top(), width, space.height());
}

void TerminalView::paintCommands(QPainter& painter,
                                 const QVector<TerminalCommand>& commands) const {
    if (commands.isEmpty())
        return;
    const int offset = historyOffset();
    const qreal center = leftPadding_ / 2.0;
    const auto top = [this, offset](const int row) {
        return static_cast<qreal>(topPadding_ + (row - offset) * cellHeight_);
    };
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (const TerminalCommand& command : commands) {
        const int first = std::max(command.firstRow(), offset);
        const int end = std::min(command.endRow(), offset + session_.rows());
        if (command.promptRow >= 0 && command.endRow() - command.promptRow < 2)
            continue; // The state alone says it all.
        QColor rail = commandColor(command);
        rail.setAlpha(110);
        painter.fillRect(QRectF(center - 0.75, top(first), 1.5, top(end) - top(first) - 3), rail);
    }
    const qint64 jumped = jumpedLineIsCurrent() ? *jumpedLine_ : -1;
    for (const TerminalCommand& command : commands) {
        if (command.promptRow < offset)
            continue;
        const QRectF gutter(0, top(command.promptRow), leftPadding_, cellHeight_);
        painter.fillRect(gutter, background_);
        if (session_.lineAt(command.promptRow) == jumped) {
            QColor highlight = cursorColor_;
            highlight.setAlpha(70);
            QPainterPath shape;
            shape.addRoundedRect(gutter.adjusted(0, 2, 0, -2), 3, 3);
            painter.fillPath(shape, highlight);
        }
        // Each state has a shape of its own, so colour is never the only sign.
        const QColor color = commandColor(command);
        const QPointF at(center, gutter.center().y());
        QPainterPath sign;
        if (command.isRunning()) {
            sign.addEllipse(at, 2.75, 2.75);
        } else if (!command.exitCode) {
            QPainterPath dot;
            dot.addEllipse(at, 2, 2);
            painter.fillPath(dot, color);
        } else if (*command.exitCode == 0) {
            sign.moveTo(at + QPointF(-3, 0.25));
            sign.lineTo(at + QPointF(-1, 2.5));
            sign.lineTo(at + QPointF(3, -2.5));
        } else {
            sign.moveTo(at + QPointF(-2.5, -2.5));
            sign.lineTo(at + QPointF(2.5, 2.5));
            sign.moveTo(at + QPointF(2.5, -2.5));
            sign.lineTo(at + QPointF(-2.5, 2.5));
        }
        painter.strokePath(sign, QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

        if (const QRectF label = commandLabelRect(command); !label.isEmpty()) {
            QColor text = textColors_.readable(foreground_, background_);
            text.setAlpha(170);
            painter.setFont(noteFont());
            painter.setPen(command.exitCode.value_or(0) != 0 ? color : text);
            painter.drawText(label, Qt::AlignCenter | Qt::TextDontClip, labelText(command));
        }
    }
    painter.restore();
}

QString TerminalView::commandToolTip(const QPoint& position) const {
    const int row = historyOffset() + viewportPositionForPoint(position).row;
    const std::optional<TerminalCommand> command = session_.commandAtLine(session_.lineAt(row));
    if (!command || (position.x() >= leftPadding_ &&
                     (command->promptRow != row || !commandLabelRect(*command).contains(position))))
        return {};
    QString text = terminal_command::displayText(command->command, maximumToolTipCommand);
    // Rich text only to wrap; everything the program said is escaped.
    text = text.isEmpty() ? QString() : QStringLiteral("<p>%1</p>").arg(text.toHtmlEscaped());
    QString status = terminal_command::status(*command);
    if (command->hasDuration())
        status += QStringLiteral(" · ") + terminal_command::duration(command->milliseconds());
    text += QStringLiteral("<p>%1</p>").arg(status.toHtmlEscaped());
    if (!command->outputIsComplete)
        text +=
            QStringLiteral("<p>%1</p>")
                .arg(tr("The start of the output is no longer in the scrollback.").toHtmlEscaped());
    return text;
}

bool TerminalView::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (const QString text = commandToolTip(help->pos()); !text.isEmpty()) {
            QToolTip::showText(help->globalPos(), text, viewport());
            return true;
        }
        QToolTip::hideText();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

} // namespace faifocode
