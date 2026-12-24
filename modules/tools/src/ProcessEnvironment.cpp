#include "ProcessEnvironment.h"

#if defined(Q_OS_MACOS)
// What @autoreleasepool compiles to, declared here so this library stays plain C++: it is also
// built by projects that do not enable Objective-C++.
extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void* pool);
#endif

namespace faifocode::tool_locations {
#if defined(Q_OS_MACOS)
namespace {
class AutoreleasePool final {
  public:
    AutoreleasePool() : pool_(objc_autoreleasePoolPush()) {}
    ~AutoreleasePool() { objc_autoreleasePoolPop(pool_); }
    Q_DISABLE_COPY_MOVE(AutoreleasePool)

  private:
    void* pool_;
};
} // namespace
#endif

QProcessEnvironment processEnvironment() {
#if defined(Q_OS_MACOS)
    const AutoreleasePool pool;
#endif
    return QProcessEnvironment::systemEnvironment();
}

} // namespace faifocode::tool_locations
