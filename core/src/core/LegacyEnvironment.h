#pragma once

namespace faifocode {

// ADR 0141: environment variables were named KETPLUS_<name> before the FaifoCode rename.
// Each old variable moves to FAIFOCODE_<name> unless that is already set, and the old name is
// removed, so readers, prefix checks and child processes see only the new names.
// KETPLUS_SYNTAX_* belong to the ketplus-syntax library and stay.
// Call first in main(), before another thread starts or anything reads the environment.
// Remove one release after the rename.
void importLegacyEnvironment();

} // namespace faifocode
