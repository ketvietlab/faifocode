#pragma once

#include "terminal/TerminalStream.h"

#include <QByteArray>
#include <QList>

#include <vector>

namespace faifocode::daemon::terminal {

struct Grid final {
    int rows{24};
    int columns{80};
    friend bool operator==(const Grid&, const Grid&) = default;
};

// The newest output of one terminal, in memory only. Every byte the terminal ever wrote has an
// offset; the history holds [start(), end()) and drops from the front, only at a boundary
// between characters and escape sequences.
class TerminalHistory final {
  public:
    explicit TerminalHistory(qsizetype capacity, Grid grid);

    void append(const QByteArray& bytes);
    // Output from end() on is written for this grid.
    void setGrid(Grid grid);

    [[nodiscard]] qint64 start() const noexcept { return start_; }
    [[nodiscard]] qint64 end() const noexcept { return start_ + size_; }
    // At most `maximum` bytes from `offset`, all written for the same grid.
    [[nodiscard]] QByteArray read(qint64 offset, qsizetype maximum, Grid* grid) const;
    // Modes in force at start(), for a parser that begins there.
    [[nodiscard]] QByteArray prologue() const { return dropped_.prologue(); }
    // Whether the terminal shows the alternate screen now.
    [[nodiscard]] bool alternateScreen() const { return written_.alternateScreen(); }

  private:
    struct GridChange final {
        qint64 offset;
        Grid grid;
    };

    void drop(qsizetype minimum);
    void grow(qsizetype needed);

    qsizetype capacity_;
    std::vector<char> ring_;
    qsizetype head_{0};
    qsizetype size_{0};
    qint64 start_{0};
    StreamState dropped_;
    StreamState written_;
    QList<GridChange> grids_; // The first one covers start().
};

} // namespace faifocode::daemon::terminal
