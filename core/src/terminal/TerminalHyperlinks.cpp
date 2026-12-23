#include "terminal/TerminalHyperlinks.h"

#include "terminal/TerminalLineMap.h"

#include <utility>

namespace faifocode {

void TerminalHyperlinkLog::open(const QString& target, const bool printedHere, const Position at) {
    open_ = Record{target, printedHere, at, at, {}};
}

std::optional<TerminalHyperlinkLog::Record> TerminalHyperlinkLog::takeOpen() {
    return std::exchange(open_, std::nullopt);
}

void TerminalHyperlinkLog::add(Record record) {
    records_.push_back(std::move(record));
    if (records_.size() > static_cast<std::size_t>(maximumRecords))
        records_.pop_front();
}

void TerminalHyperlinkLog::moveLines(const TerminalLineMap& map) {
    const auto move = [&map](Position& position) {
        position.line = map.map(position.line, &position.column);
        return position.line >= 0;
    };
    std::erase_if(records_, [&move](Record& record) {
        const bool firstKept = move(record.first);
        const bool lastKept = move(record.last);
        return !firstKept || !lastKept;
    });
    if (open_ && !move(open_->first))
        open_.reset();
}

void TerminalHyperlinkLog::dropBefore(const qint64 line) {
    while (!records_.empty() && records_.front().first.line < line)
        records_.pop_front();
}

void TerminalHyperlinkLog::clear() {
    records_.clear();
    open_.reset();
}

} // namespace faifocode
