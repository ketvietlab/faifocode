#pragma once

#include <QProcessEnvironment>

namespace faifocode::tool_locations {

// QProcessEnvironment::systemEnvironment() for code that may run on a worker thread. On macOS Qt
// reads the environment through Foundation, which leaves an autoreleased copy of every variable
// behind. A thread pool's thread has no autorelease pool, so each call there kept that copy until
// the thread ended, and a thread that is never idle long enough to end kept all of them. This
// one releases the copy before it returns. The result is read anew each time, so a changed
// variable is seen.
[[nodiscard]] QProcessEnvironment processEnvironment();

} // namespace faifocode::tool_locations
