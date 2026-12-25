#pragma once

#include <QList>
#include <QMutex>
#include <QSet>
#include <QString>

#include <functional>

namespace faifocode::daemon {

// The checkouts one piece of the team's Git leaves as they are, because a turn or a managed job
// works there (ADR 0114). It starts from those in use when that Git was asked for, and the
// session host adds every turn and job that starts until it is over. Git moves a checkout only
// inside a Move, and work enters one only outside it, so nothing starts between the last check
// and the write. Safe to use from any thread; nobody waits inside it.
class CheckoutUse final {
  public:
    CheckoutUse() = default;
    CheckoutUse(const QSet<QString>& busy) : busy_(busy) {} // NOLINT: a fixed set is one too
    CheckoutUse(const CheckoutUse&) = delete;
    CheckoutUse& operator=(const CheckoutUse&) = delete;

    [[nodiscard]] bool contains(const QString& checkout) const;
    // Work is about to start in `checkouts`: none of them moves from now on. True when one is
    // moving already: the work waits, and `moved` is called once, on the thread that moved it.
    [[nodiscard]] bool enter(const QSet<QString>& checkouts, std::function<void()> moved) const;

    // Held while Git changes the files of `checkout`. Not held when work is in it.
    class Move final {
      public:
        Move(const CheckoutUse& use, const QString& checkout);
        ~Move();
        Move(const Move&) = delete;
        Move& operator=(const Move&) = delete;

        [[nodiscard]] bool held() const { return held_; }

      private:
        const CheckoutUse& use_;
        bool held_{false};
    };

  private:
    mutable QMutex mutex_;
    mutable QSet<QString> busy_;
    // One piece of Git moves one checkout at a time.
    mutable QString moving_;
    mutable QList<std::function<void()>> waiting_;
};

} // namespace faifocode::daemon
