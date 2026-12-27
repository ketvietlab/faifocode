#pragma once

// ADR 0118: what the remote says about a team task's pull request, asked through the GitHub
// command line tool. Free functions, so the session runtime's git worker can run them.
#include "teams/TeamCoordinator.h"

#include <QProcessEnvironment>

#include <atomic>
#include <functional>

namespace faifocode::daemon::team_pull_requests {

[[nodiscard]] QString findGh();
[[nodiscard]] QProcessEnvironment ghEnvironment();

// The answer of `gh pr view --json state,mergeCommit`, or an error for an answer it cannot read.
[[nodiscard]] teams::PullRequestFact parse(const QByteArray& json);
struct Limits final {
    int requestMs{15000};
    // The whole batch: what is left when it runs out is not in the answer, asked next time.
    int batchMs{45000};
};
struct BranchScope final {
    QString branch;
    QString integration;
};
using MonitoredBranches = QMultiHash<QString, BranchScope>;

class WorkflowRunMemory;

// Asks about each pull request once; `program` is the tool to run, found on the path when
// empty. One request per repository answers for all of its pull requests (askBatch), and those
// it left out are asked one by one in the time that is left. Such a request that does not
// answer in time ends them (the network is likely gone); the pull requests not asked are left
// out of the answer. `cancelled` ends everything. Only a pull request that matches a scope in
// `branches` has its checks and workflow runs; `runs` keeps the latter between calls. Never
// touches a checkout.
[[nodiscard]] QHash<QString, teams::PullRequestFact>
ask(const QString& directory, const QStringList& urls, const QString& program = {},
    Limits limits = {}, const std::atomic_bool* cancelled = nullptr,
    const MonitoredBranches& branches = {}, WorkflowRunMemory* runs = nullptr);
// The second half of `ask`: completes what `batched` has and reads the rest one by one.
[[nodiscard]] QHash<QString, teams::PullRequestFact>
askEach(const QString& directory, const QStringList& urls,
        const QHash<QString, teams::PullRequestFact>& batched, const QString& program,
        Limits limits, const std::atomic_bool* cancelled, const MonitoredBranches& branches,
        WorkflowRunMemory* runs = nullptr);

// Typed managed jobs resolve origin from the owner's authorized Git directory.
[[nodiscard]] QJsonObject pinnedRepository(const QString& directory);
[[nodiscard]] QString jobPullRequest(const QJsonObject& execution);
[[nodiscard]] QJsonObject readJob(const QJsonObject& execution, const QString& tool,
                                  const std::atomic_bool* cancelled);

// T-3: where to look for the pull request opened from a task's branch.
struct Lookup final {
    QString taskId;
    QString directory;
    QString branch;
    QString integration;
};
// Where a pull request's head is against the branch here: one of its commits or a commit made on
// top of it, somewhere else, or not known because this repository does not have it.
enum class HeadPlace { OnBranch, Elsewhere, Unknown };
// Picks the task's pull request from the open ones GitHub has for the branch: in the repository of
// `repositoryId`, from that repository's own branch, into the integration branch, with a head that
// `place` finds on the branch. One such is the answer's `url`, unless another one may be the
// branch's too because something about it is missing. A fork's is not the task's and is passed
// over; anything else that cannot be linked, or more than one that can, is a `problem` in words
// for the leader. An answer without either means that no pull request is open.
[[nodiscard]] teams::PullRequestLink
pickLink(const Lookup& lookup, const QString& repositoryId,
         const QList<teams::planning::PullRequest>& found,
         const std::function<HeadPlace(const QString& head)>& place);
// Asks the origin's host for the open pull requests of each task's branch, bounded as `ask` is:
// one request for the branches of a repository, and one each for those it left out.
// A task that was not asked is left out; one whose request failed is `unanswered`. Without gh, or
// an origin on a host, the reason is a `problem`; a repository without any origin is meant to be
// so, and its problem is `quiet`. Reads Git but never touches a checkout.
[[nodiscard]] QHash<QString, teams::PullRequestLink>
findLinks(const QList<Lookup>& lookups, const QString& program = {}, Limits limits = {},
          const std::atomic_bool* cancelled = nullptr);

// T-40: the comment's link in what `gh pr comment` printed, or nothing.
[[nodiscard]] QString commentUrl(const QByteArray& output);
// Posts `body` as a comment on the pull request at `url` through `gh pr comment`, reading
// the body from standard input; the comment's link, or the error in words. Never touches a
// checkout.
[[nodiscard]] teams::ReviewComment comment(const QString& directory, const QString& url,
                                           const QString& body, const QString& program = {},
                                           int timeoutMs = 30000,
                                           const std::atomic_bool* cancelled = nullptr);

} // namespace faifocode::daemon::team_pull_requests
