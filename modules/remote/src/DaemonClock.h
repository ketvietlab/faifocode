#pragma once

#include <chrono>
#include <optional>

namespace faifocode::remote {

// What the daemon's clock shows, as far as its answers tell. The estimate is never ahead of that
// clock, however long an answer was on its way: a request marked with it can only look older than
// it is, so it may be refused early but does not run late.
//
// All times come from the caller. `sent` and `received` are this computer's clock, which must
// count sleep, as the daemon's does.
class DaemonClock final {
  public:
    using Time = std::chrono::milliseconds;

    // Two clocks may run apart by one part in this many. Computer clocks stay well within it.
    static constexpr int driftParts = 1'000;
    // After this long without a better answer, the daemon is asked before the estimate is used:
    // a second is then set aside for drift.
    static constexpr Time refreshAfter{1'000'000};

    // An answer that carries `theirs`, to a request sent at `sent`, has come.
    void answered(Time sent, Time received, Time theirs);
    // The daemon was asked for its clock and has answered, with a better estimate or without.
    void refreshed(Time now) { refreshedAt_ = now; }
    // The daemon's clock at `now`, or a little less. Nothing before the first answer. Below zero
    // when the daemon has only just started and its answer took long.
    [[nodiscard]] std::optional<Time> at(Time now) const;
    [[nodiscard]] bool refreshDue(Time now) const;

  private:
    // The daemon's clock less this computer's at `measuredAt_`, or a little less.
    std::optional<Time> ahead_;
    Time measuredAt_{0};
    std::optional<Time> refreshedAt_;
};

} // namespace faifocode::remote
