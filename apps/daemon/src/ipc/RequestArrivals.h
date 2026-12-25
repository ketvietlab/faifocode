#pragma once

#include <QList>
#include <QtTypes>

#include <chrono>

namespace faifocode::daemon {

// When the bytes of one connection arrived, also while the daemon does not read its requests. A
// client counts the time a request lies unread, so a command must not get that time again.
//
// While the daemon reads, bytes count from when it notices them. Once it stops, the exact moment
// is not always known: a busy event loop notices bytes late, and a full buffer leaves the rest
// with the sender. Bytes then count from the last moment when nothing was seen on its way, at the
// earliest from when the daemon stopped reading. That can be too early, which only refuses more.
//
// What a sender held back comes once there is room for it. Bytes therefore count from at most
// `checksToCatchUp` checks back that found room, however steadily more bytes keep coming.
class RequestArrivals final {
  public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::chrono::milliseconds checkInterval{500};
    // Five seconds of room, for what a sender held back to come over a slow connection.
    static constexpr qsizetype checksToCatchUp = 10;
    static constexpr qsizetype maximumMarks = 64;

    // The connection has brought `total` bytes so far. `full` says that the buffer takes no more.
    void received(qint64 total, bool full, Clock::time_point now);
    // The daemon stops reading requests. From here on checked() is due every `checkInterval`, until
    // behind() is false again.
    void fallBehind(Clock::time_point now);
    // The socket was asked for more. `empty` says that it had nothing and could have taken it,
    // `reading` that the daemon has read all requests and goes on reading.
    void checked(bool empty, bool reading, Clock::time_point now);
    [[nodiscard]] bool behind() const { return behind_; }
    // When the request that ends after `end` bytes was complete. Requests are asked for in order.
    [[nodiscard]] Clock::time_point arrival(qint64 end);

  private:
    // Nothing sent before `now` is still on its way.
    void caughtUp(bool reading, Clock::time_point now);

    struct Mark final {
        qint64 end{0}; // Bytes up to here, from the mark before, arrived no earlier than `at`.
        Clock::time_point at;
    };

    QList<Mark> marks_;
    qint64 total_{0};
    bool behind_{false};
    // The sender may hold bytes back, so an empty socket does not say that none are on their way.
    bool heldBack_{false};
    bool fullSinceCheck_{false};
    // The checks since `emptyAt_` that found room, and how many of the last ones came in a row.
    QList<Clock::time_point> roomAt_;
    qsizetype roomInARow_{0};
    Clock::time_point emptyAt_;
    Clock::time_point checkedAt_;
    qint64 totalAtCheck_{0};
};

} // namespace faifocode::daemon
