#pragma once

// Autoreleased Objective-C objects that count their own release, for tests that check an
// autorelease pool was drained. macOS only.
namespace faifocode::test {

void autoreleaseProbe();
int releasedProbes();
void resetReleasedProbes();

} // namespace faifocode::test
