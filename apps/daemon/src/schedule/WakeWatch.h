#pragma once

#include <QtGlobal>

#include <cstdint>
#include <functional>
#include <memory>

class QObject;

namespace faifocode::daemon::schedule {

// Calls `woke` on the receiver's thread after the machine wakes from sleep. macOS and Windows
// report it. Other systems do not, and there the caller's clock check is what notices.
// Create and destroy it on the receiver's thread; the receiver outlives it.
class WakeWatch final {
  public:
    WakeWatch(QObject* receiver, std::function<void()> woke);
    // `woke` does not run after this returns, including for a wake that is already queued.
    ~WakeWatch();
    WakeWatch(const WakeWatch&) = delete;
    WakeWatch& operator=(const WakeWatch&) = delete;

    // The system accepted the registration.
    [[nodiscard]] bool subscribed() const;

    // Tells every open watch what a system wake tells it, so a test can stand in for the
    // system without putting a machine to sleep. Safe from any thread.
    static void simulateWake();

#ifdef Q_OS_WIN
    // The routine Windows calls on one of its own threads, and the context registered
    // with it.
    static unsigned long __stdcall powerEvent(void* context, unsigned long type, void* setting);
    [[nodiscard]] void* context() const;
#elif defined(Q_OS_MACOS)
    // The routine IOKit calls on the watch's queue, the context registered with it, and the
    // Mach port IOKit sends to: a message on it takes the way of a real notification.
    static void powerEvent(void* context, unsigned int service, unsigned int type, void* argument);
    [[nodiscard]] void* context() const;
    [[nodiscard]] unsigned int notificationPort() const;
#endif

  private:
    struct System;

    std::uintptr_t key_{0};
    std::unique_ptr<System> system_;
};

} // namespace faifocode::daemon::schedule
