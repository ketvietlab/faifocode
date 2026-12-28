// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/sdd/SpecKit.h"

namespace faifocode::daemon::teams::sdd::spec_kit {

// The analyzer supplies a validated graph in prerequisite-first order.
[[nodiscard]] QJsonObject dependencyAdvice(const QList<Group>& groups);

} // namespace faifocode::daemon::teams::sdd::spec_kit
