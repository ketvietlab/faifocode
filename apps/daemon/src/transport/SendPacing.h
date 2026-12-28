#pragma once

#include <QtGlobal>
#include <algorithm>
#include <functional>

namespace faifocode::daemon::transport {
// A token bucket for one device's frames on the message socket, which the service limits per
// device and answers by dropping frames. It is kept for the device rather than for one link, so
// a link that opens again does not start with a new burst.
class SendPacing final {
  public:
    // No second after a burst is spent carries more than this.
    static constexpr qsizetype ceilingPerSecond = 384 * 1024;
    // The refill is lower: a second may also spend what a waiting message had gathered, at
    // most one message and one tick's refill.
    static constexpr qsizetype bytesPerSecond = 288 * 1024;
    static constexpr qsizetype burstBytes = 768 * 1024;
    // Only the first burst is that large. A refill gathers this much at most, so a link that
    // was idle or refused for a while still keeps under the ceiling.
    static constexpr qsizetype refillBytes = ceilingPerSecond - bytesPerSecond;
    // Event pages leave this much, so that the small frames about a conversation can still go.
    static constexpr qsizetype controlReserve = 4 * 1024;
    // Milliseconds since the epoch.
    explicit SendPacing(std::function<qint64()> clock)
        : clock_(std::move(clock)), refilled_(clock_()) {}
    qsizetype available() {
        const auto now = clock_();
        // A clock set back adds nothing and takes nothing.
        const auto elapsed = std::max<qint64>(0, now - refilled_);
        refilled_ = now;
        // What is left of the first burst stays, and grows no more while it is above that.
        const auto refilled = tokens_ + elapsed * (bytesPerSecond / 1000.0);
        tokens_ = std::max(tokens_, std::min(double(refillBytes), refilled));
        return qsizetype(tokens_);
    }
    void charge(qsizetype bytes) { tokens_ -= double(bytes); }

  private:
    std::function<qint64()> clock_;
    qint64 refilled_;
    double tokens_{double(burstBytes)};
};
} // namespace faifocode::daemon::transport
