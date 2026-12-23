#pragma once

#include <QVector>
#include <QtGlobal>

namespace faifocode {

// Where terminal lines went when a resize reflowed the screen or a program cleared it.
//
// A line id (TerminalSession::lineAt) counts lines from the start of the session. Output and
// scrollback trimming never change the id of a line, so whatever remembers a line only has to
// apply this map when TerminalSession::linesMoved says so.
class TerminalLineMap final {
  public:
    // One screen of the terminal: for each row, whether it continues the wrapped line above.
    struct Screen final {
        QVector<bool> continuation;
        int columns{0};
    };

    // The lines from `from` up to the next block went to `to` and on, or are gone when it is -1.
    struct Block final {
        qint64 from{0};
        qint64 to{0};
    };

    // Whole lines moved without a reflow; the last block goes to the end.
    [[nodiscard]] static TerminalLineMap moved(const QVector<Block>& blocks);
    // The lines from `firstLine` on were erased.
    [[nodiscard]] static TerminalLineMap erased(qint64 firstLine);
    // A resize moved the first `pushed` rows of `before`, whose top line was `firstLine`, to the
    // scrollback, then took `popped` rows back from it onto the top of `after`.
    [[nodiscard]] static TerminalLineMap resized(qint64 firstLine, const Screen& before, int pushed,
                                                 int popped, const Screen& after);

    // The line now holding what was at `line`, `column`; -1 when it is gone. `column` follows.
    [[nodiscard]] qint64 map(qint64 line, int* column = nullptr) const;
    // The line after the one that now holds the end of `line`.
    [[nodiscard]] qint64 end(qint64 line) const;
    // Whether every line from firstMovedLine() on is gone.
    [[nodiscard]] bool isErased() const noexcept { return lines_.isEmpty(); }
    // Lines above this one stayed where they were.
    [[nodiscard]] qint64 firstMovedLine() const noexcept { return firstMoved_; }

  private:
    struct Wrapped final {
        qint64 from{0};
        int fromRows{1};
        qint64 to{0};
        int toRows{1};
    };

    qint64 firstMoved_{0};
    int fromColumns_{1};
    int toColumns_{1};
    QVector<Wrapped> lines_;
};

} // namespace faifocode
