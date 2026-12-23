#pragma once

namespace faifocode {

class TerminalScripting;

// Lets Cocoa Scripting answer Apple events about FaifoTerm.sdef from `scripting`, which must
// outlive the calls; null answers that there is nothing. It only keeps the pointer: Cocoa reads
// the dictionary, and the bridge makes objects for it, when a script calls.
void setScriptingTarget(TerminalScripting* scripting);
[[nodiscard]] TerminalScripting* scriptingTarget();

} // namespace faifocode
