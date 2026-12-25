#pragma once

namespace faifocode {

class TerminalTab;

enum class PaneActivity {
    Idle,    // The shell waits at its prompt, or nothing runs.
    Busy,    // A command runs or is about to.
    Unknown, // The shell is still starting, runs a loop of its own, or cannot be read.
};

// What closing `pane` would end. Background and stopped jobs behind a prompt count as Idle.
[[nodiscard]] PaneActivity paneActivity(const TerminalTab& pane);

} // namespace faifocode
