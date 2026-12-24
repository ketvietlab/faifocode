#pragma once

#include <QString>

#include <deque>
#include <optional>

namespace faifocode {

class TerminalLineMap;

// The OSC 8 hyperlinks of one screen. libvterm does not keep a link with its cells, so a link is
// remembered by where its text was printed, together with that text: cells that hold something else
// by now are not the link anymore.
class TerminalHyperlinkLog final {
  public:
    static constexpr int maximumRecords = 1000;
    static constexpr int maximumRows = 32;

    struct Position final {
        qint64 line{0};
        int column{0};
    };

    struct Record final {
        QString target;
        bool printedHere{true}; // Not while the shell was on another computer.
        Position first;
        Position last; // The last cell, not the one after it.
        QString text;
    };

    void open(const QString& target, bool printedHere, Position at);
    // Ends the open link. It has no last cell or text yet; add() it with both.
    [[nodiscard]] std::optional<Record> takeOpen();
    void add(Record record);

    void moveLines(const TerminalLineMap& map);
    void dropBefore(qint64 line);
    void clear();

    [[nodiscard]] const std::deque<Record>& records() const noexcept { return records_; }

  private:
    std::deque<Record> records_;
    std::optional<Record> open_;
};

} // namespace faifocode
