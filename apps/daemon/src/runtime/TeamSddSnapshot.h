// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/TeamCoordinator.h"
#include "teams/sdd/SpecKit.h"

namespace faifocode::daemon::team_git {

struct SddSnapshot {
    QJsonObject artifacts;
    QJsonObject baselines;
    QJsonObject status;
    QString error;
    bool valid{false};
    teams::sdd::Validation validation;
    QList<teams::sdd::Entry> entries;
    std::optional<teams::sdd::spec_kit::Feature> feature;
};

[[nodiscard]] SddSnapshot readSddSnapshot(const teams::Team& team, const QString& commit,
                                          const QString& change);
[[nodiscard]] SddSnapshot readSpecKitSnapshot(const teams::Team& team, const QString& commit,
                                              const QString& featureId);
[[nodiscard]] QString checkSddCheckout(const teams::Team& team, const QString& worktree,
                                       const QString& head);
void attachSddMerge(const teams::Team& team, teams::PullRequestFact& fact);
// Uses a host-observed head branch for recovery of a manually ended, checked round.
// The caller must present the observed source to the owner before accepting this evidence.
[[nodiscard]] QString attachRecoveredSddMerge(const teams::Team& round,
                                              teams::PullRequestFact& fact);
void attachSddArchive(const teams::Team& team, const teams::Task& task,
                      teams::PullRequestFact& fact);

struct SddArchiveEdit {
    std::optional<QByteArray> before;
    std::optional<QByteArray> after;
    QString mode;
};
struct SddArchivePlan {
    QString error;
    QMap<QString, SddArchiveEdit> edits;
    QString sourceRoot;
    QString archiveRoot;
};
[[nodiscard]] SddArchivePlan planSddArchive(const teams::Team& team, const QJsonObject& round,
                                            const QString& base,
                                            const QSet<QString>& acceptedItems);
[[nodiscard]] QString verifySddArchiveTree(const QString& repository, const QString& commit,
                                           const SddArchivePlan& plan);
[[nodiscard]] QString verifySddArchiveCommit(const QString& repository, const QString& base,
                                             const QString& commit, const SddArchivePlan& plan);
[[nodiscard]] QString writeSddArchive(const QString& checkout, const SddArchivePlan& plan,
                                      bool retry, bool checkOnly = false);

} // namespace faifocode::daemon::team_git
