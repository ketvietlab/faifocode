#pragma once

#include "teams/Team.h"

namespace faifocode::daemon::team_git {

// Network operations run on the team Git worker. Neither API accepts a caller-provided PR
// link as evidence. The host response must identify the pinned origin on both PR sides.
[[nodiscard]] teams::planning::PullRequest
publishPlanningPullRequest(const teams::Team& team, const teams::planning::Round& round);
[[nodiscard]] teams::planning::PullRequest
mergePlanningPullRequest(const teams::Team& team, const teams::planning::Round& round);

} // namespace faifocode::daemon::team_git
