// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/TeamCoordinator.h"
#include "teams/sdd/Artifacts.h"

namespace faifocode::daemon::team_git {

struct SddSnapshot {
    QJsonObject artifacts;
    QJsonObject baselines;
    QJsonObject status;
    QString error;
    bool valid{false};
    teams::sdd::Validation validation;
};

[[nodiscard]] SddSnapshot readSddSnapshot(const teams::Team& team, const QString& commit,
                                          const QString& change);
[[nodiscard]] QString checkSddCheckout(const teams::Team& team, const QString& worktree,
                                       const QString& head);
void attachSddMerge(const teams::Team& team, teams::PullRequestFact& fact);

} // namespace faifocode::daemon::team_git
