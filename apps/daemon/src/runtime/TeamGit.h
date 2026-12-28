#pragma once

// What a team asks git (ADR 0114): free functions over copies of a team and its tasks, so a
// thread other than the session runtime's can run them.
#include "core/GitInspection.h"
#include "runtime/CheckoutUse.h"
#include "teams/TeamCoordinator.h"

#include <QDateTime>
#include <QMap>

#include <optional>

namespace faifocode::daemon::team_git {

// What keeps a checkout behind integration and passes by itself. `none` with a notice asks for
// somebody to act.
enum class CheckoutDelay { none, repositoryBusy, inUse, fetchFailed };

struct LeaderCheckout {
    QString worktree;
    QString error;
    QString notice;
    // The leader's own checkout is ready to work in but stays behind integration, for `notice`:
    // its turn still runs there.
    bool unsynced{false};
    // With `notice`: whether a later turn updates the checkout without anyone acting.
    CheckoutDelay delay{CheckoutDelay::none};
    // The checkout follows origin's integration branch, as last fetched.
    bool followsOrigin{false};
    bool created{false};
    QString baseCommit;
    QString repositoryId;
};

// The branch the team leader works on: its own copy of the integration branch, so the leader
// never shares a checkout (and its turns) with the user's other conversations. Git checks a
// branch out in one worktree only, and the integration branch is often in the main checkout.
[[nodiscard]] QString leaderBranch(qint64 teamId);

// Fetches the integration branch, then selects the leader's own linked checkout on
// leaderBranch(team.id) and fast-forwards it to origin/<integration> (to the local integration
// branch without an origin). The checkout is `<repository>-team-<id>-leader`, created from the
// integration branch and tracking origin's. `current` is the leader's checkout so far: kept when
// it already holds the leader branch, left only when nothing in it would be lost. The local
// integration branch is fast-forwarded too when that is safe, without holding the leader up.
// The caller owns turn admission.
[[nodiscard]] LeaderCheckout prepareLeaderCheckout(const teams::Team& team, const QString& current,
                                                   const CheckoutUse& busyCheckouts = {});
struct PlanningDocuments final {
    QMap<QString, QByteArray> files;
    QString error;
};
[[nodiscard]] PlanningDocuments readPlanningDocuments(const QString& checkout,
                                                      const QJsonArray& paths);
[[nodiscard]] QString carryPlanningDocuments(const QString& checkout,
                                             const PlanningDocuments& documents);
[[nodiscard]] QString planningDestinationIdentity(const QString& checkout);
[[nodiscard]] LeaderCheckout preparePlanningDestination(const teams::Team& team,
                                                        const CheckoutUse& busyCheckouts,
                                                        const PlanningDocuments& documents = {},
                                                        const QString& expectedIdentity = {});
[[nodiscard]] QString checkPlanningPullRequestTarget(const teams::Team& team,
                                                     const QString& checkout,
                                                     const QJsonObject& target);
// The same checkout once it is on the leader's branch and follows the integration branch: brings
// it to what was last fetched and never asks the remote, so a turn does not wait for it. A
// repository another Git command writes to, a turn or job in `busyCheckouts`, or a failed last
// fetch leaves the checkout behind (`unsynced`, `delay`). Nothing when `current` needs
// prepareLeaderCheckout.
[[nodiscard]] std::optional<LeaderCheckout>
updateLeaderCheckout(const teams::Team& team, const QString& current,
                     const CheckoutUse& busyCheckouts = {});
// A managed round follows its own ref, not the current integration tip. The expected path is
// derived locally and verified against Git's linked-checkout metadata and the round marker.
[[nodiscard]] LeaderCheckout preparePlanningCheckout(const teams::Team& team,
                                                     const teams::planning::Round& round,
                                                     const QString& current,
                                                     const CheckoutUse& busyCheckouts = {});
// The round's registered checkout, without asking the remote for a hosted repository it does not
// have yet. Nothing when it needs preparePlanningCheckout.
[[nodiscard]] std::optional<LeaderCheckout>
readyPlanningCheckout(const teams::Team& team, const teams::planning::Round& round,
                      const QString& current, const CheckoutUse& busyCheckouts = {});
[[nodiscard]] bool isPlanningCheckout(const teams::Team& team, const teams::planning::Round& round,
                                      const QString& worktree);
struct PlanningArtifact final {
    QString commit;
    QString error;
};
[[nodiscard]] QString planningMarkdownError(const QString& markdown);
[[nodiscard]] std::optional<QString> readPlanningMarkdown(const QString& repository,
                                                          const teams::planning::Round& round,
                                                          const QString& commit);
// Only the expected single regular Markdown blob may differ from the pinned base.
[[nodiscard]] PlanningArtifact planningArtifact(const teams::Team& team,
                                                const teams::planning::Round& round);
[[nodiscard]] PlanningArtifact writePlanningArtifact(const teams::Team& team,
                                                     const teams::planning::Round& round,
                                                     const QString& markdown);
void removeUnusedLeaderCheckout(const QString& worktree);
void removeMergedPlanningCheckout(const teams::Team& team, const teams::planning::Round& round);

// Fast-forwards the local integration branch to the origin ref last fetched when that is safe. An
// empty reason means it is current (or there is no origin).
[[nodiscard]] QString syncLocalIntegration(const teams::Team& team,
                                           const CheckoutUse& busyCheckouts = {});
enum class IntegrationFetch { noOrigin, fetched, failed };
[[nodiscard]] IntegrationFetch fetchIntegration(const teams::Team& team);
// How long a checkout answer or a finished fetch counts as the turn's own: it covers an IPC
// replay, a broker retry and the time between a fetch and the turn that waited for it.
inline constexpr int preparationLastsMs = 10'000;
[[nodiscard]] bool recentlyFetched(const QDateTime& time);
// What this daemon knows of `repository`'s remote-tracking integration branch. A null time: not
// since it started.
struct IntegrationFreshness final {
    // The remote-tracking branch holds at least what origin had then.
    QDateTime current;
    // When the last fetch ended, and whether it failed.
    QDateTime attempted;
    // When that last fetch began: origin's later commits may be missing from it.
    QDateTime begun;
    bool failed{false};
};
[[nodiscard]] IntegrationFreshness integrationFreshness(const QString& repository,
                                                        const QString& branch);

// A short git call in `directory`; nothing when git failed or did not answer in time.
[[nodiscard]] std::optional<QString> output(const QString& directory, const QStringList& arguments);
// `output` for a command that only looks at files or changes: it runs no program the repository's
// configuration names (core/GitInspection.h). Unlike Source Control it may download the objects a
// partial clone lacks, as the team's own fetches do.
[[nodiscard]] std::optional<QString>
inspect(const QString& directory, const QStringList& arguments,
        git_inspection::Filters filters = git_inspection::Filters::Blocked);
// Resolve the integration tip used as the task checkout base, preferring origin.
[[nodiscard]] QString taskIntegrationTip(const teams::Team& team, QString* ref = nullptr);
// The main worktree of the repository `worktreePath` is in (a bare repository is its own);
// empty when the path is no repository or git did not answer in time.
[[nodiscard]] QString repositoryOf(const QString& worktreePath);
// The commit the task's branch points at in the team's repository; empty when unknown.
[[nodiscard]] QString taskCommit(const teams::Team& team, const teams::Task& task);
// Whether `commit` is an ancestor of `of` (or the same) in `repository`; nothing when git could
// not tell.
[[nodiscard]] std::optional<bool> isAncestor(const QString& repository, const QString& commit,
                                             const QString& of);
// Whether the task's branch exists in the team's repository; nothing when git failed.
[[nodiscard]] std::optional<bool> branchExists(const teams::Team& team, const teams::Task& task);
// T-38: the commit the task's branch points at when it is the task's own: made on the branch
// after its base and not yet in the integration branch. Empty otherwise; nothing when git
// could not read the branch or its ancestry.
[[nodiscard]] std::optional<QString> ownHead(const teams::Team& team, const teams::Task& task);
// Whether the integration branch contains the task's branch; nothing when git failed.
[[nodiscard]] std::optional<bool> isMerged(const teams::Team& team, const teams::Task& task);
// The task's branch against its base on the integration branch; nothing when git failed.
[[nodiscard]] std::optional<teams::TaskDiff> taskDiff(const teams::Team& team,
                                                      const teams::Task& task);
// T-90 (ADR 0123): whether a team or task may work in `path`: an absolute path to the main
// checkout of a Git repository whose origin has `integrationBranch` as a remote-tracking
// branch (nothing is fetched). The canonical path, or why not.
[[nodiscard]] teams::RepositoryCheck checkRepository(const QString& path,
                                                     const QString& integrationBranch);
// T-93 (ADR 0123 §9): whether `branch` is, or clashes as a folder with, a local branch of
// `repository` or one of origin's remote-tracking branches. Nothing when git could not answer.
[[nodiscard]] std::optional<bool> branchTaken(const QString& repository, const QString& branch);
// The names of `repository`'s local branches and origin's remote-tracking branches, in one
// git call. Nothing when git could not answer.
[[nodiscard]] std::optional<QSet<QString>> branchNames(const QString& repository);
// Creates the task's branch and worktree beside the repository (ADR 0114, open point 1).
[[nodiscard]] teams::WorktreeAnswer createWorktree(const teams::Team& team,
                                                   const teams::Task& task);
// Whether the worktree has changes that are not committed; nothing when git failed.
[[nodiscard]] std::optional<bool> hasUncommittedWork(const QString& worktree);
// The opaque id of the repository's origin (ADR 0134). Empty when git answered and there is no
// usable origin; nothing when git did not answer.
[[nodiscard]] std::optional<QString> completionOrigin(const QString& repository);
// What a hand to review reads of the task.
[[nodiscard]] teams::HandoffFacts handoff(const teams::Team& team, const teams::Task& task);
// The answers to one check, by task id.
[[nodiscard]] QHash<QString, teams::TaskFacts>
facts(const teams::Team& team, const QList<teams::Task>& tasks, teams::TaskQuestion question);

} // namespace faifocode::daemon::team_git
