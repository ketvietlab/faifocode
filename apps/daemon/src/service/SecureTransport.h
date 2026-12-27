#pragma once

#include <functional>

namespace faifocode::daemon::secure_transport {

// Loads Qt's TLS backend, a plugin that Qt otherwise loads for the first connection. An update
// that replaces the app on disk before then hands a running engine the plugin of another build:
// it brings a second copy of Qt with it, no backend is usable, and every connection to the relay
// fails until the engine restarts. Loaded at startup, the backend stays for as long as the
// process. Returns whether TLS works.
bool load();

// What recover() needs from the process, so that a test can stand in for it.
struct Restart {
    // A new process of this program on disk has working TLS.
    std::function<bool()> newProcessWorks;
    // Replaces this process with it. Returns only when that failed.
    std::function<void()> replaceProcess;
    std::function<void(int milliseconds)> wait;
};

// Tries a few times, while an update may still be copying the app. Returns when TLS stays
// unavailable. Only before the service starts: nothing is running yet that could be cut off.
void recover(const Restart& restart);

// recover() with the real process. Only macOS replaces a bundle under a running engine, so
// elsewhere this returns at once.
void recover(char* argv[]);

} // namespace faifocode::daemon::secure_transport
