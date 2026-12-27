#pragma once

#include <QString>

// Starting a file that may not be a program: a cut or failed download, or a text file.
namespace faifocode::daemon {

// Windows only; does nothing elsewhere. CreateProcess on a `.exe` that is not a program opens
// its own "Unsupported 16-Bit Application" box on the calling thread and returns only when
// someone answers it, unless the error mode says to fail the call instead. The mode is inherited
// from whatever started FaifoEngine, so the engine sets it itself; its children inherit it.
void returnLaunchFailuresToCaller();

// Windows: false for a `.exe` that can be read and has no program header, so it is never started.
// An app execution alias cannot be read and is left to the launch. True elsewhere.
[[nodiscard]] bool isProgramImage(const QString& executable);

} // namespace faifocode::daemon
