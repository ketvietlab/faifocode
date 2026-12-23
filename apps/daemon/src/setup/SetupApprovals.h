#pragma once

#include "setup/SetupPlan.h"

#include <QSqlDatabase>

// What the user of this computer approved a worktree setup to run, kept in the daemon's journal
// database and never in a repository. Only the session host's local commands change it.
namespace faifocode::daemon::setup {

class SetupApprovals final {
  public:
    explicit SetupApprovals(QSqlDatabase database) : database_(std::move(database)) {}
    bool initialize(QString* error);
    [[nodiscard]] bool holds(const QString& digest) const;
    // Whether another content is approved for the same repository, computer and target.
    [[nodiscard]] bool holdsOther(const SetupApproval& approval) const;
    // Every target with an approval for the same repository and computer, whatever the content.
    [[nodiscard]] QStringList targets(const SetupApproval& approval) const;
    // Idempotent. False when it could not be stored; nothing may run on it then.
    bool grant(const SetupApproval& approval, qint64 nowMs);
    // Every configuration approved for this repository and target, so that going back to an
    // earlier one does not run again unasked.
    bool withdraw(const SetupApproval& approval);
    // True once for each repository and configuration: the user is told a single time that it is
    // not approved, however many worktrees skip it.
    bool tellOnce(const SetupApproval& approval, qint64 nowMs);

  private:
    QSqlDatabase database_;
};

} // namespace faifocode::daemon::setup
