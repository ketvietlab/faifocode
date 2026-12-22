#pragma once

#include <QByteArray>

#include <array>

namespace faifocode::daemon::terminal {

// Follows a terminal's output just closely enough to know where it may be cut, and which modes
// are in force there. It draws nothing: the desktop's parser does that.
class StreamState final {
  public:
    void consume(char byte);
    // Whether the next byte starts a new character or sequence.
    [[nodiscard]] bool atBoundary() const noexcept { return state_ == State::Ground; }
    [[nodiscard]] bool alternateScreen() const noexcept { return alternateScreen_ != 0; }
    // Sequences that bring a freshly reset terminal into these modes, with the title, the working
    // directory (OSC 7) and the cursor style that were set last.
    [[nodiscard]] QByteArray prologue() const;

  private:
    enum class State { Ground, Utf8, Escape, EscapeIntermediate, Csi, String, StringEscape };
    struct Mode final {
        int number;
        bool initial;
        bool set;
    };

    void ground(uchar byte);
    void escape(uchar byte);
    void csi(uchar byte);
    void finishCsi(uchar final);
    void setPrivateMode(int number, bool on);
    void finishString();
    void reset();

    static constexpr std::array<Mode, 9> initialModes{{{1, false, false},      // cursor keys
                                                       {7, true, true},        // wrap
                                                       {25, true, true},       // cursor shown
                                                       {1004, false, false},   // focus reports
                                                       {1005, false, false},   // mouse encodings
                                                       {1006, false, false},   //
                                                       {1015, false, false},   //
                                                       {1016, false, false},   //
                                                       {2004, false, false}}}; // bracketed paste

    State state_{State::Ground};
    int utf8Left_{0};
    bool bellEnds_{false};
    QByteArray parameters_;
    std::array<Mode, 9> modes_{initialModes};
    int alternateScreen_{0}; // 0, or the mode that turned it on: 47, 1047, 1049.
    int mouse_{0};           // 0, or the reporting mode: 9, 1000, 1002, 1003.
    bool applicationKeypad_{false};
    int cursorStyle_{0}; // As DECSCUSR numbers it; 0 is the terminal's own.
    QByteArray string_;  // Of an OSC, up to a limit.
    QByteArray title_;
    QByteArray directory_;
};

} // namespace faifocode::daemon::terminal
