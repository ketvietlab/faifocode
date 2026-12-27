#include "cloud/NetworkWatch.h"

#include <QMetaObject>

#if defined(Q_OS_MACOS)
#include <SystemConfiguration/SystemConfiguration.h>
#include <dispatch/dispatch.h>
#endif

namespace faifocode::daemon {

#if defined(Q_OS_MACOS)

// Delivered on a queue of its own: the engine's event loop is Qt's Unix one, which never runs
// the main run loop, so a source added there stays silent.
struct NetworkWatch::System {
    explicit System(NetworkWatch* watch) {
        SCDynamicStoreContext context{0, watch, nullptr, nullptr, nullptr};
        store = SCDynamicStoreCreate(nullptr, CFSTR("faifoengine"), &System::notify, &context);
        if (store == nullptr)
            return;
        // The primary service of each family, with its interface, router and address. The system
        // writes them when one of these changes, not when a lease is renewed as it was.
        const void* names[]{CFSTR("State:/Network/Global/IPv4"),
                            CFSTR("State:/Network/Global/IPv6")};
        CFArrayRef keys = CFArrayCreate(nullptr, names, 2, &kCFTypeArrayCallBacks);
        queue = dispatch_queue_create("com.ketsuite.faifoengine.network", DISPATCH_QUEUE_SERIAL);
        active = SCDynamicStoreSetNotificationKeys(store, keys, nullptr) &&
                 SCDynamicStoreSetDispatchQueue(store, queue);
        CFRelease(keys);
    }

    ~System() {
        if (store != nullptr)
            SCDynamicStoreSetDispatchQueue(store, nullptr);
        if (queue != nullptr) {
            // A callback that is running ends before the watch does.
            dispatch_sync_f(queue, nullptr, [](void*) {});
            dispatch_release(queue);
        }
        if (store != nullptr)
            CFRelease(store);
    }

    static void notify(SCDynamicStoreRef, CFArrayRef, void* context) {
        auto* watch = static_cast<NetworkWatch*>(context);
        QMetaObject::invokeMethod(watch, [watch] { emit watch->changed(); }, Qt::QueuedConnection);
    }

    SCDynamicStoreRef store{nullptr};
    dispatch_queue_t queue{nullptr};
    bool active{false};
};

#else

struct NetworkWatch::System {
    explicit System(NetworkWatch*) {}
    bool active{false};
};

#endif

NetworkWatch::NetworkWatch(QObject* parent)
    : QObject(parent), system_(std::make_unique<System>(this)) {}

NetworkWatch::~NetworkWatch() = default;

bool NetworkWatch::subscribed() const { return system_->active; }

} // namespace faifocode::daemon
