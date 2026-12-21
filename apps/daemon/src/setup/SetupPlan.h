#pragma once

#include "setup/SetupConfig.h"
#include "setup/SetupGit.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// What a setup would run, read from the worktree as it is now. The digest names every fact a
// person approves: change one and it is another plan. Building a plan runs none of its commands.
namespace faifocode::daemon::setup {

struct SetupRequest final {
    QString worktree;
    // The full ref the configuration is read from; empty picks the first candidate.
    QString baseRef;
    // Runner labels, sorted and unique; nullopt runs on this machine.
    std::optional<QStringList> labels;
    bool build{false};
    bool test{false};
};

// A file whose content is part of the approval: listed in setup.files or named by a command.
struct PlanFile final {
    enum class State {
        Present, // approved with this content
        Absent,  // approved as not being there yet
        Ignored, // Git ignores it and it does not go to a Runner: a step has to make it there
    };
    QString path; // below the worktree's root
    State state{State::Absent};
    QString sha256;
    QList<int> steps;  // steps whose command names it
    bool input{false}; // listed in setup.files
    // Ignored by Git or below an output, and no listed input: the setup may make it. It is
    // approved as it is before the run, and a step of the run may change it.
    bool product{false};
    // For a file the snapshot does not hold: its path on a Runner, where a link that Git ignores
    // is not there.
    QString there;
    bool operator==(const PlanFile&) const = default;
};

// A link on the way of a path the commands name. Where it leads is part of the approval: the same
// command elsewhere is another one.
struct PlanLink final {
    QString path; // the link's own place, below the worktree's root
    // Where it leads, below the root; absolute for a folder outside it, empty when nowhere.
    QString real;
    QList<int> steps;
    bool input{false};   // on the way of a file listed in setup.files
    bool product{false}; // as for a file
    // Whether it and what it leads to are where the commands run before the first of them.
    bool sent{false};
};

struct SetupPlan final {
    WorktreeFacts worktree;
    QList<BaseRef> candidates;
    std::optional<BaseRef> base;
    ConfigFile::State configState{ConfigFile::State::Missing};
    QString configBlob;
    SetupConfig config;

    // The steps in the order they run: setup, then build, then test when asked for.
    QList<SetupStep> steps;
    // The canonical directory of each step, below the root; "." is the root.
    QStringList directories;
    QList<PlanFile> files;
    QList<PlanLink> links;
    // For each step, the places that must be below the root when it starts, if they are there: the
    // folders its command changes to, runs programs in or writes in.
    QList<QStringList> kept;
    // For each setup step, every path its command can name, there or not. Their content when the
    // step finished is part of its evidence, so a script changed later is not taken for done.
    QList<QStringList> evidence;
    // On a Runner: paths the commands can name that the snapshot does not hold, because Git ignores
    // them or they are not there yet, and the outputs that hold nothing but such files. What a
    // Runner has there came from an earlier run and counts only as finished setup left it.
    QStringList unsent;
    QStringList unsentOutputs;
    // On a Runner: every place on the way of a path the commands name, parents first, where the
    // snapshot has no link. A link found there came from an earlier run as well.
    QStringList crossed;
    std::optional<QStringList> labels;
    bool build{false};
    bool test{false};

    // Why nothing can run, for a person; empty for a plan that can be approved.
    QString errorCode;
    QString error;
    int errorLine{0};

    // Every file of the worktree that Git does not ignore, as it is now: see worktreeContent.
    QString content;
    // As above without the outputs: a step can read any of them, so finished setup is for these.
    QString inputs;
    QString digest;
    // What finished setup steps stay valid for, on the machine that ran them.
    QString setupKey;

    [[nodiscard]] bool ok() const { return errorCode.isEmpty(); }
    [[nodiscard]] int setupSteps() const { return static_cast<int>(config.setup.size()); }
    [[nodiscard]] bool remote() const { return labels.has_value(); }
};

[[nodiscard]] SetupPlan buildPlan(const SetupRequest& request);
// Sets the digest and the setup key from everything else in the plan.
void sealPlan(SetupPlan& plan);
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
