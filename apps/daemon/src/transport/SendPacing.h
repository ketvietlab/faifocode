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
    static constexpr qsizetype bytesPerSecond = 384 * 1024;
    static constexpr qsizetype burstBytes = 768 * 1024;
    // Milliseconds since the epoch.
    explicit SendPacing(std::function<qint64()> clock)
        : clock_(std::move(clock)), refilled_(clock_()) {}
    qsizetype available() {
        const auto now = clock_();
        // A clock set back adds nothing and takes nothing.
        const auto elapsed = std::max<qint64>(0, now - refilled_);
        refilled_ = now;
        tokens_ = std::min(double(burstBytes), tokens_ + elapsed * (bytesPerSecond / 1000.0));
        return qsizetype(tokens_);
    }
    void charge(qsizetype bytes) { tokens_ -= double(bytes); }

  private:
    std::function<qint64()> clock_;
    qint64 refilled_;
    double tokens_{double(burstBytes)};
};
} // namespace faifocode::daemon::transport
