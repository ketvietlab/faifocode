// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/sdd/ArtifactReader.h"
#include "teams/sdd/SpecKit.h"

namespace faifocode::daemon::teams::sdd::spec_kit {

void issue(Feature& result, const Source& source, const QString& remedy, const QString& id = {});
void parseSpec(const detail::Lines& lines, Feature& result);
void parsePlan(const detail::Lines& lines, Feature& result);
void parseRequirementsChecklist(const detail::Lines& lines, Feature& result);
void parseTasks(const detail::Lines& lines, Feature& result, const QSet<QString>& lanes);
void analyze(Feature& result);

} // namespace faifocode::daemon::teams::sdd::spec_kit
