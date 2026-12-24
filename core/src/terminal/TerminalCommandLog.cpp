#include "terminal/TerminalCommandLog.h"

#include "terminal/TerminalLineMap.h"

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

// The first line after what is written up to `at`.
qint64 endLine(const TerminalCommandLog::Position at) {
    return at.column > 0 ? at.line + 1 : at.line;
}

void endOutput(TerminalCommandLog::Record& record, const TerminalCommandLog::Position at) {
    record.outputEndLine = std::max(record.outputLine, endLine(at));
    record.outputEndColumn = at.line >= record.outputLine ? at.column : 0;
}

} // namespace

void TerminalCommandLog::promptStarted(const Position at, const bool timeIsExact) {
    // The shell is back at its prompt without saying how the command ended.
    finished(at, std::nullopt, timeIsExact);
    // A prompt drawn higher than before replaced what was there (clear, Ctrl+L).
    while (!records_.empty()) {
        Record& last = records_.back();
        if (last.firstLine() < at.line) {
            // Output without a final line break shares its last line with the prompt.
            if (last.outputEndLine > endLine(at)) {
                last.outputLine = std::min(last.outputLine, endLine(at));
                endOutput(last, at);
                changed_ = true;
            }
            break;
        }
        records_.pop_back();
        changed_ = true;
    }
    prompt_ = at;
    input_.reset();
}

void TerminalCommandLog::inputStarted(const Position at) {
    if (!running_)
        input_ = at;
}

std::optional<TerminalCommandLog::Position> TerminalCommandLog::input() const {
    return running_ ? std::nullopt : input_;
}

void TerminalCommandLog::outputStarted(const Position at, const QString& command,
                                       const bool commandIsExact, const QString& directory,
                                       const QDateTime& startedAt) {
    if (running_) {
        // A second mark for the same command may be the one that names it.
        Record& last = records_.back();
        if (commandIsExact && !last.commandIsExact && last.outputLine == at.line) {
            last.command = command;
            last.commandIsExact = true;
            changed_ = true;
        }
        return;
    }
    Record record;
    record.id = nextId_++;
    record.promptLine = prompt_ ? prompt_->line : input_ ? input_->line : at.line;
    record.outputLine = at.line;
    record.outputEndLine = at.line;
    record.command = command;
    record.commandIsExact = commandIsExact;
    record.directory = directory;
    record.startedAt = startedAt;
    records_.push_back(std::move(record));
    if (records_.size() > maximumRecords)
        records_.pop_front();
    running_ = true;
    changed_ = true;
    prompt_.reset();
    input_.reset();
}

bool TerminalCommandLog::close(const Position at, const std::optional<int> exitCode,
                               const bool timeIsExact) {
    if (!running_)
        return false;
    Record& last = records_.back();
    endOutput(last, at);
    last.exitCode = exitCode;
    last.finishedAt = QDateTime::currentDateTimeUtc();
    if (last.startedAt.isValid())
        last.finishedAt = std::max(last.startedAt, last.finishedAt);
    last.finishedAtIsExact = timeIsExact;
    running_ = false;
    changed_ = true;
    return true;
}

void TerminalCommandLog::abandoned(const Position at) { close(at, std::nullopt, false); }

void TerminalCommandLog::finished(const Position at, const std::optional<int> exitCode,
                                  const bool timeIsExact) {
    if (!close(at, exitCode, timeIsExact))
        return;
    // Marks cost a program nothing to print; what nobody has taken yet is bounded as well.
    if (finished_.size() >= static_cast<qsizetype>(maximumRecords))
        finished_.removeFirst();
    finished_.append(records_.back());
}

void TerminalCommandLog::moveLines(const TerminalLineMap& map) {
    const auto move = [&map](std::optional<Position>& position) {
        if (!position)
            return;
        position->line = map.map(position->line, &position->column);
        if (position->line < 0)
            position.reset();
    };
    move(prompt_);
    move(input_);

    // Erased lines have no new place; what is still running continues at the first of them.
    const auto erasedAt = [&map](const qint64 line) { return map.map(line) < 0; };
    for (std::size_t index = 0; index < records_.size();) {
        Record& record = records_[index];
        const bool runs = running_ && index + 1 == records_.size();
        if (record.promptLine >= 0)
            record.promptLine = map.map(record.promptLine);
        if (erasedAt(record.outputLine)) {
            if (!runs && record.promptLine < 0) {
                records_.erase(records_.begin() + static_cast<std::ptrdiff_t>(index));
                changed_ = true;
                continue;
            }
            record.outputLine = std::min(record.outputLine, map.firstMovedLine());
            record.outputEndLine = record.outputLine;
            record.outputEndColumn = 0;
        } else {
            // The end is a line that may not exist yet, so follow the last line of output.
            const bool empty = record.outputEndLine <= record.outputLine;
            const qint64 last = record.outputEndLine - 1;
            record.outputLine = map.map(record.outputLine);
            if (empty) {
                record.outputEndLine = record.outputLine;
            } else if (erasedAt(last)) {
                record.outputEndLine = map.firstMovedLine();
                record.outputEndColumn = 0;
            } else if (record.outputEndColumn > 0) {
                int column = record.outputEndColumn - 1;
                record.outputEndLine = map.map(last, &column) + 1;
                record.outputEndColumn = column + 1;
            } else {
                record.outputEndLine = map.end(last);
            }
        }
        changed_ = true;
        ++index;
    }
}

void TerminalCommandLog::dropBefore(const qint64 line) {
    while (!records_.empty() && !(running_ && records_.size() == 1) &&
           records_.front().outputEndLine <= line && records_.front().promptLine < line) {
        records_.pop_front();
        changed_ = true;
    }
}

void TerminalCommandLog::clear() {
    changed_ = changed_ || !records_.empty();
    records_.clear();
    finished_.clear();
    prompt_.reset();
    input_.reset();
    running_ = false;
}

bool TerminalCommandLog::takeChanged() { return std::exchange(changed_, false); }

QVector<TerminalCommandLog::Record> TerminalCommandLog::takeFinished() {
    return std::exchange(finished_, {});
}

} // namespace faifocode
