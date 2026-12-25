#include "runtime/CheckoutUse.h"

#include <QMutexLocker>

#include <utility>

namespace faifocode::daemon {

bool CheckoutUse::contains(const QString& checkout) const {
    const QMutexLocker lock(&mutex_);
    return busy_.contains(checkout);
}

bool CheckoutUse::enter(const QSet<QString>& checkouts, std::function<void()> moved) const {
    const QMutexLocker lock(&mutex_);
    busy_.unite(checkouts);
    if (moving_.isEmpty() || !checkouts.contains(moving_))
        return false;
    waiting_.append(std::move(moved));
    return true;
}

CheckoutUse::Move::Move(const CheckoutUse& use, const QString& checkout) : use_(use) {
    const QMutexLocker lock(&use_.mutex_);
    if (!use_.moving_.isEmpty() || use_.busy_.contains(checkout))
        return;
    use_.moving_ = checkout;
    held_ = true;
}

CheckoutUse::Move::~Move() {
    if (!held_)
        return;
    QList<std::function<void()>> waiting;
    {
        const QMutexLocker lock(&use_.mutex_);
        use_.moving_.clear();
        waiting = std::exchange(use_.waiting_, {});
    }
    for (const auto& moved : waiting)
        moved();
}

} // namespace faifocode::daemon
