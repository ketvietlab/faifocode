#pragma once

#include <chrono>
#include <optional>

namespace faifocode {

// When a pane asks Git where it is. The first command after a quiet time and every new folder ask
// at once. While commands keep finishing, the questions move apart, and one that comes last covers
// every command since the one before it. Only decides: the caller tells it the time and keeps the
// timer.
class LocationPace final {
  public:
    using Time = std::chrono::milliseconds;

    // The wait after an answer: the first in a run of commands, and the most it grows to. Without a
    // command for the longest wait, the next one counts as the first again.
    static constexpr Time shortestWait{2000};
    static constexpr Time longestWait{10000};
    // Waits at least this many times what the last question took, up to the longest wait.
    static constexpr int restPerCost = 10;

    // The caller asks about the new folder now and drops the wait for the old one.
    void folderChanged(Time now);
    // How long to wait before asking; zero means now. Nothing: a question still to come covers it.
    [[nodiscard]] std::optional<Time> commandFinished(Time now);
    void asked(Time now);
    // Like commandFinished(), for the commands that finished while Git was answering.
    [[nodiscard]] std::optional<Time> answered(Time now);

  private:
    [[nodiscard]] Time waitFrom(Time now);

    enum class State { Idle, Waiting, Asking };
    State state_{State::Idle};
    bool missedCommand_{false}; // The running question may have looked before it finished.
    Time lastActivity_{-longestWait};
    Time askedAt_{0};
    Time answeredAt_{0};
    Time wait_{shortestWait};
};

} // namespace faifocode
