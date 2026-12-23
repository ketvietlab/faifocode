// The part of TerminalSession that reads output from before the connection to another machine was
// made or came back (PtyBackend::replayReceived).
#include "terminal/TerminalSession.h"

#include <algorithm>
#include <utility>

namespace faifocode {

void TerminalSession::readReplay(const QByteArray& bytes, const PtyReplay& piece) {
    if (!replay_)
        replay_ = Replay{false, rows_, columns_};
    if (piece.reset) {
        startOver();
        replay_->fromStart = true;
    }
    if (piece.rows > 0 && piece.columns > 0)
        setParserGrid(piece.rows, piece.columns);
    feedOutput(bytes);
}

void TerminalSession::endReplay() {
    if (!replay_)
        return;
    const Replay ended = *std::exchange(replay_, std::nullopt);
    setParserGrid(ended.rows, ended.columns);
    // Whoever asked meanwhile got the size of the old output, and a resize was not told.
    emit sizeChanged(rows_, columns_);
    emitContentChangedWhenReady();
}

// The size the output was written for. Neither the program nor the view hears of it.
void TerminalSession::setParserGrid(const int rows, const int columns) {
    if (rows == rows_ && columns == columns_)
        return;
    rows_ = std::max(2, rows);
    columns_ = std::max(2, columns);
    resizeScreen();
    contentChangePending_ = true;
}

void TerminalSession::startOver() {
    // A reset leaves the parser inside a sequence that was cut; CAN ends it.
    vterm_input_write(terminal_, "\x18", 1);
    const int lines = contentLineCount();
    const bool alternateScreen = alternateScreen_;
    reset();
    emit historyTrimmed(lines);
    if (alternateScreen)
        emit alternateScreenChanged(false);
}

} // namespace faifocode
