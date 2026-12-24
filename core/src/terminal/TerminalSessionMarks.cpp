// The part of TerminalSession that follows the shell's marks: line ids, commands and directory.
#include "terminal/TerminalSession.h"

#include "terminal/VtermLineInfo.h"

#include <QSysInfo>

#include <algorithm>
#include <utility>

namespace faifocode {

QString TerminalSession::currentDirectory() const {
    return reportedDirectory_.value_or(workingDirectory_);
}

QVector<TerminalCommand> TerminalSession::commands() const {
    QVector<TerminalCommand> commands;
    commands.reserve(static_cast<qsizetype>(commands_.records().size()));
    for (const TerminalCommandLog::Record& record : commands_.records())
        commands.append(describe(record));
    return commands;
}

qint64 TerminalSession::lineAt(const int absoluteRow) const {
    const bool exists = absoluteRow >= 0 && absoluteRow < history_.size() + rows_;
    return exists && !alternateScreen_ ? firstLine_ + absoluteRow : -1;
}

int TerminalSession::rowOfLine(const qint64 line) const {
    const bool exists = line >= firstLine_ && line < firstScreenLine() + rows_;
    return exists && !alternateScreen_ ? static_cast<int>(line - firstLine_) : -1;
}

int TerminalSession::oscCallback(const int command, const VTermStringFragment fragment,
                                 void* user) {
    if (command != 7 && command != 8 && command != 133)
        return 0;
    auto* session = static_cast<TerminalSession*>(user);
    if (!session->osc_.append(fragment))
        return 1;
    const QByteArray& text = session->osc_.text();
    const bool truncated = session->osc_.truncated();
    if (command == 8) {
        session->readHyperlink(text, truncated);
        return 1;
    }
    // A full-screen program has no prompts. It may show a shell of its own, as tmux does.
    if (session->alternateScreen_)
        return 1;
    if (command == 7) {
        static const QString localHostName = QSysInfo::machineHostName();
        // The name of another machine is not known here, so a directory that names a host counts
        // as unknown there.
        if (auto directory = parseWorkingDirectory(
                text, truncated, session->machineName().isEmpty() ? localHostName : QString()))
            session->reportedDirectory_ = std::move(directory);
    } else if (const auto mark = parsePromptMark(text, truncated)) {
        session->readPromptMark(*mark);
    }
    return 1;
}

void TerminalSession::readPromptMark(const TerminalPromptMark& mark) {
    const TerminalCommandLog::Position at = cursorLine();
    switch (mark.kind) {
    case TerminalPromptMark::Kind::Prompt:
        commands_.promptStarted(at, !replay_);
        break;
    case TerminalPromptMark::Kind::Input:
        commands_.inputStarted(at);
        break;
    case TerminalPromptMark::Kind::Output:
        commands_.outputStarted(at, mark.command.isEmpty() ? typedCommand(at) : mark.command,
                                mark.commandIsExact, reportedDirectory_.value_or(QString()),
                                replay_ ? QDateTime() : QDateTime::currentDateTimeUtc());
        break;
    case TerminalPromptMark::Kind::Finished:
        commands_.finished(outputEnd(), mark.exitCode, !replay_);
        pasteModeLeftOn_ = bracketedPasteEnabled();
        break;
    }
}

TerminalCommandLog::Position TerminalSession::cursorLine() const {
    VTermPos position{};
    vterm_state_get_cursorpos(vterm_obtain_state(terminal_), &position);
    return {firstScreenLine() + position.row, position.col};
}

// The text between the end of the prompt and `end`, for shells that do not name the command.
QString TerminalSession::typedCommand(const TerminalCommandLog::Position end) const {
    const std::optional<TerminalCommandLog::Position> start = commands_.input();
    if (!start || start->line < firstLine_)
        return {};
    QString text;
    for (qint64 line = start->line; line <= end.line; ++line) {
        const int row = static_cast<int>(line - firstLine_);
        const int last = line == end.line ? std::min(end.column, columns_) : columns_;
        QString rowText = textInColumns(row, line == start->line ? start->column : 0, last - 1);
        // A row that is written to its end continues on the next one.
        const bool wraps = cellAt(row, columns_ - 1).chars[0] != 0U;
        while (!wraps && rowText.endsWith(QLatin1Char(' ')))
            rowText.chop(1);
        text += rowText;
        if (text.size() > maximumTerminalCommandLength)
            return text.left(maximumTerminalCommandLength);
        if (!wraps)
            text += QLatin1Char('\n');
    }
    return text.trimmed();
}

TerminalCommand TerminalSession::describe(const TerminalCommandLog::Record& record) const {
    TerminalCommand command;
    command.id = record.id;
    command.command = record.command;
    command.commandIsExact = record.commandIsExact;
    command.directory = record.directory;
    command.exitCode = record.exitCode;
    command.startedAt = record.startedAt;
    command.finishedAt = record.finishedAt;
    command.finishedAtIsExact = record.finishedAtIsExact;
    command.promptRow = rowOfLine(record.promptLine);
    qint64 end = record.outputEndLine;
    command.outputEndColumn = record.outputEndColumn;
    command.outputIsComplete = !alternateScreen_ && record.outputLine >= firstLine_;
    if (command.isRunning()) {
        const TerminalCommandLog::Position cursor = cursorLine();
        end = std::max(record.outputLine, cursor.column > 0 ? cursor.line + 1 : cursor.line);
    }
    const bool outputKept = end > firstLine_ || (end == firstLine_ && command.promptRow >= 0);
    if (!alternateScreen_ && (outputKept || command.isRunning())) {
        command.outputRow = static_cast<int>(std::max<qint64>(0, record.outputLine - firstLine_));
        command.outputEndRow = std::max(command.outputRow, static_cast<int>(end - firstLine_));
    }
    return command;
}

void TerminalSession::forgetHistory() {
    firstLine_ += history_.size();
    history_.clear();
    ++textRevision_;
    scrollbackCleared_ = true;
}

TerminalLineMap::Screen TerminalSession::primaryScreen() const {
    int rows = 0;
    TerminalLineMap::Screen screen;
    vterm_get_size(terminal_, &rows, &screen.columns);
    screen.continuation.resize(rows);
    const VTermState* state = vterm_obtain_state(terminal_);
    for (int row = 0; row < rows; ++row)
        screen.continuation[row] = faifocode_vterm_primary_row_continues(state, row) != 0;
    return screen;
}

void TerminalSession::resizeScreen() {
    const qint64 firstLine = firstScreenLine();
    const TerminalLineMap::Screen before = primaryScreen();
    pushedRows_ = 0;
    poppedRows_.clear();
    continuationBeforeResize_ = before.continuation;
    resizing_ = true;
    vterm_set_size(terminal_, rows_, columns_);
    resizing_ = false;
    continuationBeforeResize_.clear();
    const int pushed = std::exchange(pushedRows_, 0);
    // The first row that came back is the lowest. libvterm took each for a line of its own.
    const QVector<bool> poppedRows = std::exchange(poppedRows_, {});
    const int popped = static_cast<int>(poppedRows.size());
    for (int index = 0; index < popped; ++index)
        if (poppedRows.at(index))
            faifocode_vterm_continue_primary_row(vterm_obtain_state(terminal_), popped - index);
    noteMovedLines(TerminalLineMap::resized(firstLine, before, pushed, popped, primaryScreen()));
    alternateHyperlinks_.clear(); // Full-screen programs draw again.
    emitMarkChanges();
}

// Clearing the screen erases every line on it without a scroll, so ids that pointed there would
// now name what is printed next. ED 2 reports the whole screen, wherever the cursor is. ED 0 from
// the corner, as shells and clear(1) send it, reports the first row and then the rest.
void TerminalSession::noteErasedScreen(const VTermRect& damage) {
    const bool fromCorner = damage.start_row == 1 && cursor_.row == 0 && cursor_.col == 0;
    if ((damage.start_row != 0 && !fromCorner) || damage.end_row != rows_ ||
        damage.start_col != 0 || damage.end_col != columns_ || alternateScreen_ || resizing_)
        return;
    for (int row = 0; row < rows_; ++row) {
        for (int column = 0; column < columns_; ++column) {
            VTermScreenCell cell{};
            vterm_screen_get_cell(screen_, VTermPos{row, column}, &cell);
            if (cell.chars[0] != 0U)
                return;
        }
    }
    if (!history_.isEmpty())
        history_.last().wraps = false;
    const TerminalLineMap map = TerminalLineMap::erased(firstScreenLine());
    commands_.moveLines(map);
    hyperlinks_.moveLines(map);
    // Clearing again before anything scrolled says nothing new.
    if (movedLines_.isEmpty() || !movedLines_.constLast().isErased() ||
        movedLines_.constLast().firstMovedLine() != map.firstMovedLine())
        movedLines_.append(map);
}

void TerminalSession::resetMarks() {
    firstLine_ += rows_;
    commands_.clear();
    hyperlinks_.clear();
    alternateHyperlinks_.clear();
    pasteModeLeftOn_ = false;
    movedLines_.clear();
    reportedDirectory_.reset();
    emitMarkChanges();
}

void TerminalSession::closeRunningCommand() {
    // Another machine does not say when its shell exited, which may be before the connection came
    // back.
    commands_.finished(cursorLine(), std::nullopt, machineName().isEmpty());
    emitMarkChanges();
}

// The terminal is gone, and nobody can tell what became of the command.
void TerminalSession::abandonRunningCommand() {
    commands_.abandoned(cursorLine());
    emitMarkChanges();
}

void TerminalSession::emitMarkChanges() {
    commands_.dropBefore(firstLine_);
    hyperlinks_.dropBefore(firstLine_);
    const QVector<TerminalLineMap> maps = std::exchange(movedLines_, {});
    for (const TerminalLineMap& map : maps)
        marks_.moveLines(map);
    markCommands();
    marks_.dropBefore(firstLine_);
    QVector<TerminalCommandLog::Record> finished = commands_.takeFinished();
    if (readsFromStart())
        finished.clear();
    const bool changed = commands_.takeChanged();
    const QString directory = currentDirectory();
    const bool moved = std::exchange(announcedDirectory_, directory) != directory;

    for (const TerminalLineMap& map : maps)
        emit linesMoved(map);
    if (moved)
        emit currentDirectoryChanged(directory);
    if (changed)
        emit commandsChanged();
    for (const TerminalCommandLog::Record& record : std::as_const(finished))
        emit commandFinished(describe(record));
    if (std::exchange(scrollbackCleared_, false))
        emit scrollbackCleared();
}

} // namespace faifocode
