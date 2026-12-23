#pragma once

#include "setup/SetupConfig.h"
#include "setup/SetupGit.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// What a setup would run in a worktree, and which approval that needs (docs/worktree-setup.md).
// The commands come from the base branch; building a plan runs none of them.
namespace faifocode::daemon::setup {

struct SetupRequest final {
    QString worktree;
    // The full ref the configuration is read from; empty picks the first candidate.
    QString baseRef;
    // Read the configuration at this commit instead of where the ref is now. A team's task is set
    // up from the commit its worktree started at.
    QString baseCommit;
    // Runner labels, sorted and unique; nullopt runs on this machine.
    std::optional<QStringList> labels;
    bool build{false};
    bool test{false};
};

// What the user approves, once: these commands, for this repository, on this computer, to run in
// this place. Worktrees and their files are no part of it.
struct SetupApproval final {
    QString repository; // the common git directory and when it was made
    QString machine;
    QString target;  // empty for this computer, else the Runner labels
    QString content; // SHA-256 of the configuration file; empty without one
    // All four as one key; empty when there is nothing to approve.
    [[nodiscard]] QString digest() const;
};

struct SetupPlan final {
    WorktreeFacts worktree;
    QList<BaseRef> candidates;
    std::optional<BaseRef> base;
    ConfigFile::State configState{ConfigFile::State::Missing};
    SetupConfig config;
    SetupApproval approval;

    // The steps in the order they run: setup, then build, then test when asked for.
    QList<SetupStep> steps;
    std::optional<QStringList> labels;
    bool build{false};
    bool test{false};

    // Why nothing can run, for a person; empty for a plan that can run.
    QString errorCode;
    QString error;
    int errorLine{0};

    [[nodiscard]] bool ok() const { return errorCode.isEmpty(); }
    [[nodiscard]] int setupSteps() const { return static_cast<int>(config.setup.size()); }
    [[nodiscard]] bool remote() const { return labels.has_value(); }
    // What finished setup steps stay valid for, on the machine that ran them.
    [[nodiscard]] QString setupKey() const;
};

[[nodiscard]] SetupPlan buildPlan(const SetupRequest& request);
// The preview a client shows before anything is approved.
[[nodiscard]] QJsonObject planJson(const SetupPlan& plan);

// Where the setup's progress is kept: this file in the worktree's own git directory here, and
// this one in the workspace on a Runner, which has no git directory.
[[nodiscard]] QString localStatePath(const WorktreeFacts& worktree);
inline constexpr char remoteStatePath[] = ".faifocode/.setup-state";

struct SetupState final {
    int completed{0};
    int total{0};
    [[nodiscard]] bool complete() const { return total > 0 && completed == total; }
};
// The setup steps that finished on this machine and still count for `plan`.
[[nodiscard]] SetupState localState(const SetupPlan& plan);

} // namespace faifocode::daemon::setup
