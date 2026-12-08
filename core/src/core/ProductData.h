#pragma once

#include <QString>

namespace faifocode {

// The data directory FaifoCode Pro shares with FaifoAgent and its helpers:
// <GenericDataLocation>/Ketsuite/FaifoCode.
[[nodiscard]] QString productDataDirectory();

} // namespace faifocode
