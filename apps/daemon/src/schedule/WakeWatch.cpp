#include "schedule/WakeWatch.h"

#include <QMetaObject>
#include <QObject>

#include <map>
#include <mutex>
#include <utility>

#if defined(Q_OS_MACOS)
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#elif defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <powrprof.h>
#endif

namespace faifocode::daemon::schedule {
namespace {

struct Listener {
    QObject* receiver{nullptr};
    std::function<void()> woke;
};

// The system is given a key, never a pointer: a late callback finds no listener instead of
// freed memory. Never destroyed, so one that arrives while the process exits finds it too.
struct Listeners {
    std::mutex mutex;
    std::map<std::uintptr_t, Listener> open;
    std::uintptr_t lastKey{0};
};

Listeners& listeners() {
    static auto* const instance = new Listeners;
    return *instance;
}

// On the receiver's thread. The watch may have closed since the wake was queued.
void run(std::uintptr_t key) {
    std::function<void()> woke;
    {
        const std::lock_guard lock(listeners().mutex);
        const auto found = listeners().open.find(key);
        if (found == listeners().open.end())
            return;
        woke = found->second.woke;
    }
    woke();
}

// Call with the mutex held: it keeps the receiver alive while the wake is posted.
void post(std::uintptr_t key, const Listener& listener) {
    QMetaObject::invokeMethod(listener.receiver, [key] { run(key); }, Qt::QueuedConnection);
}

#ifdef Q_OS_WIN
void notify(std::uintptr_t key) {
    const std::lock_guard lock(listeners().mutex);
    const auto found = listeners().open.find(key);
    if (found != listeners().open.end())
        post(key, found->second);
}
#endif

} // namespace

#if defined(Q_OS_MACOS)

// IOKit delivers on a queue of its own. The main run loop would not do: the engine's event loop is
// Qt's Unix one, which never runs it, so no wake was reported and every sleep waited for the
// system to give up on this process's answer.
struct WakeWatch::System {
    explicit System(std::uintptr_t watchKey) : key(watchKey) {
        connection = IORegisterForSystemPower(this, &port, &System::powerEvent, &notifier);
        if (connection != 0 && port != nullptr) {
            queue = dispatch_queue_create("com.ketsuite.faifoengine.wake", DISPATCH_QUEUE_SERIAL);
            IONotificationPortSetDispatchQueue(port, queue);
        }
    }

    ~System() {
        if (notifier != 0)
            IODeregisterForSystemPower(&notifier);
        if (queue != nullptr) {
            // A callback that is running ends before what it uses does.
            IONotificationPortSetDispatchQueue(port, nullptr);
            dispatch_sync_f(queue, nullptr, [](void*) {});
            dispatch_release(queue);
        }
        if (connection != 0)
            IOServiceClose(connection);
        if (port != nullptr)
            IONotificationPortDestroy(port);
    }

    static void powerEvent(void* refcon, io_service_t, uint32_t messageType, void* argument) {
        const auto* system = static_cast<const System*>(refcon);
        if (messageType == kIOMessageSystemHasPoweredOn) {
            const std::lock_guard lock(listeners().mutex);
            const auto found = listeners().open.find(system->key);
            if (found != listeners().open.end())
                post(system->key, found->second);
            return;
        }
        // Sleep is never held up.
        if (messageType == kIOMessageCanSystemSleep || messageType == kIOMessageSystemWillSleep)
            IOAllowPowerChange(system->connection,
                               static_cast<long>(reinterpret_cast<std::intptr_t>(argument)));
    }

    [[nodiscard]] bool subscribed() const { return connection != 0; }

    std::uintptr_t key{0};
    io_connect_t connection{0};
    IONotificationPortRef port{nullptr};
    io_object_t notifier{0};
    dispatch_queue_t queue{nullptr};
};

#elif defined(Q_OS_WIN)

// The callback form of the registration: FaifoEngine has no window to receive
// WM_POWERBROADCAST.
struct WakeWatch::System {
    explicit System(std::uintptr_t key) {
        parameters.Callback = &WakeWatch::powerEvent;
        parameters.Context = reinterpret_cast<void*>(key);
        if (PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &parameters, &handle) !=
            ERROR_SUCCESS)
            handle = nullptr;
    }

    ~System() {
        if (handle != nullptr)
            PowerUnregisterSuspendResumeNotification(handle);
    }

    [[nodiscard]] bool subscribed() const { return handle != nullptr; }

    DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS parameters{};
    HPOWERNOTIFY handle{nullptr};
};

unsigned long __stdcall WakeWatch::powerEvent(void* context, unsigned long type, void*) {
    // Every resume sends the automatic event; a resume someone is present for sends the
    // second one too. Catching up twice finds nothing left to do.
    if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND)
        notify(reinterpret_cast<std::uintptr_t>(context));
    return ERROR_SUCCESS;
}

void* WakeWatch::context() const { return reinterpret_cast<void*>(key_); }

#else

struct WakeWatch::System {
    explicit System(std::uintptr_t) {}
    [[nodiscard]] bool subscribed() const { return false; }
};

#endif

WakeWatch::WakeWatch(QObject* receiver, std::function<void()> woke) {
    {
        const std::lock_guard lock(listeners().mutex);
        key_ = ++listeners().lastKey;
        listeners().open.emplace(key_, Listener{receiver, std::move(woke)});
    }
    system_ = std::make_unique<System>(key_);
}

WakeWatch::~WakeWatch() {
    // First, so nothing can post for this watch while the system registration goes away.
    // The mutex is not held for that: it may wait for a callback that is running.
    {
        const std::lock_guard lock(listeners().mutex);
        listeners().open.erase(key_);
    }
    system_.reset();
}

bool WakeWatch::subscribed() const { return system_->subscribed(); }

void WakeWatch::simulateWake() {
    const std::lock_guard lock(listeners().mutex);
    for (const auto& [key, listener] : listeners().open)
        post(key, listener);
}

} // namespace faifocode::daemon::schedule
