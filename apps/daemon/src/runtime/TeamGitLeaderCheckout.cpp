#include "runtime/TeamGit.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/WorktreeAddition.h"
#include "teams/TeamBranchNames.h"
#include "teams/TeamCompletionPolicy.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <optional>

namespace faifocode::daemon::team_git {
namespace {

constexpr auto ownershipMarker = "faifocode-leader-checkout";
// How long a turn waits for another Git command that writes to its repository.
constexpr int repositoryWaitMs = 100;

QString ownershipPath(const QString& worktree) {
    const QString git = worktreeGitDirectory(worktree);
    if (git.isEmpty() || !QFileInfo(QDir(git).filePath("commondir")).isFile())
        return {};
    return QDir(git).filePath(ownershipMarker);
}

QString planningPath(const teams::Team& team, const teams::planning::Round& round) {
    return QStringLiteral("%1-planning-%2").arg(team.repository, round.id);
}

QString planningMarker(const QString& worktree) {
    const QString git = worktreeGitDirectory(worktree);
    if (git.isEmpty() || !QFileInfo(QDir(git).filePath("commondir")).isFile())
        return {};
    return QDir(git).filePath(QStringLiteral("faifocode-planning-checkout"));
}

QJsonObject planningRegistration(const teams::Team& team, const teams::planning::Round& round,
                                 const QString& path) {
    const QFileInfo root(path);
    if (!root.isDir() || root.isSymLink() ||
        root.canonicalFilePath() != planningPath(team, round) ||
        (!round.worktree.isEmpty() && path != round.worktree) ||
        checkoutBranch(path) != round.branch(team.id))
        return {};
    const QString common = worktreeCommonDirectory(path);
    if (common.isEmpty() || common != worktreeCommonDirectory(team.repository))
        return {};
    const QString marker = planningMarker(path);
    if (marker.isEmpty() || QFileInfo(marker).isSymLink())
        return {};
    QFile file(marker);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2048)
        return {};
    const auto fields = QJsonDocument::fromJson(file.readAll()).object();
    const auto base = fields.value("base").toString();
    static const QRegularExpression objectId(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    if (fields.value("round").toString() != round.id || !objectId.match(base).hasMatch() ||
        (!round.baseCommit.isEmpty() && round.baseCommit != base) ||
        (!round.repositoryId.isEmpty() && round.repositoryId != fields.value("repository_id")))
        return {};
    return fields;
}

QString planningOrigin(const teams::Team& team) {
    const auto origin =
        output(team.repository, {"remote", "get-url", "origin"}).value_or(QString{}).trimmed();
    const auto push = output(team.repository, {"remote", "get-url", "--push", "--all", "origin"})
                          .value_or(QString{})
                          .trimmed();
    const auto locatorId = [](QString url) {
        if (url.startsWith("git@") && !url.contains("://"))
            url = QStringLiteral("ssh://") + url.replace(u':', u'/');
        const QUrl parsed(url);
        if (url.contains(u'\n') || !parsed.password().isEmpty() ||
            parsed.path().split(u'/', Qt::SkipEmptyParts).size() != 2)
            return QString{};
        return teams::completion::repositoryId(url);
    };
    const auto id = locatorId(origin);
    return id == locatorId(push) ? id : QString{};
}

bool savePlanningRegistration(const QString& worktree, const QJsonObject& entry) {
    const auto marker = planningMarker(worktree);
    if (marker.isEmpty() || QFileInfo(marker).isSymLink())
        return false;
    QSaveFile file(marker);
    file.setDirectWriteFallback(false);
    const auto bytes = QJsonDocument(entry).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QString existingCheckout(const QString& repository, const QString& branchRef) {
    const auto listed = output(repository, {"worktree", "list", "--porcelain", "-z"});
    if (!listed)
        return {};
    QString path;
    for (const QString& field : listed->split(QChar::Null)) {
        if (field.startsWith("worktree "))
            path = field.mid(9);
        else if (field == QStringLiteral("branch ") + branchRef && QFileInfo(path).isDir())
            return QFileInfo(path).canonicalFilePath();
    }
    return {};
}

QString leaveRefusal(const QString& worktree, const QString& publishedHead = {}) {
    const auto status = inspect(
        worktree, {"status", "--porcelain", "--untracked-files=normal", "--ignore-submodules=none"},
        git_inspection::Filters::KeptForCleanCheck);
    if (!status)
        return QStringLiteral("Git could not check for changes in %1.");
    if (!status->isEmpty())
        return QStringLiteral("Commit or set aside the uncommitted changes in %1.");
    // A verified merge attests to this exact published head, even with a narrow fetch
    // refspec or after a squash deletes the remote head branch.
    if (!publishedHead.isEmpty() &&
        output(worktree, {"--no-replace-objects", "rev-parse", "--verify", "HEAD"})
                .value_or(QString{})
                .trimmed() == publishedHead)
        return {};
    const auto remotes = output(worktree, {"for-each-ref", "--count=1", "refs/remotes"});
    if (!remotes)
        return QStringLiteral("Git could not check for remote refs in %1.");
    if (remotes->isEmpty()) {
        // A local branch keeps its commits. A detached checkout may be the only ref to HEAD.
        if (!checkoutBranch(worktree).isEmpty())
            return {};
        const auto containing =
            output(worktree, {"for-each-ref", "--count=1", "--contains=HEAD", "refs"});
        if (containing && !containing->isEmpty())
            return {};
        return QStringLiteral("Keep the detached commit in %1 on a branch before switching.");
    }
    const auto unpublished = output(worktree, {"rev-list", "-1", "HEAD", "--not", "--remotes"});
    if (!unpublished)
        return QStringLiteral("Git could not check for unpushed commits in %1.");
    if (!unpublished->isEmpty())
        return QStringLiteral("Push the unpublished commits in %1 before switching.");
    return {};
}

QString verifiedPlanningHead(const teams::Team& team, const QString& worktree) {
    // A merged plan branch: its pull request's head is published, even after the remote
    // deleted the branch.
    if (!team.planMergeCommit.isEmpty() && !team.planHead.isEmpty() &&
        checkoutBranch(worktree) == team.planBranch())
        return team.planHead;
    const auto round = std::find_if(
        team.planningRounds.cbegin(), team.planningRounds.cend(), [&](const auto& past) {
            return past.worktree == worktree && past.state == teams::planning::State::merged;
        });
    if (round == team.planningRounds.cend() || round->mergeCommit.isEmpty() ||
        planningRegistration(team, *round, worktree).isEmpty())
        return {};
    return round->commit;
}

LeaderCheckout checkoutFailure(const QString& message, const QString& path) {
    return {.error = message.arg(path), .notice = message.arg(QFileInfo(path).fileName())};
}

bool hasCommit(const QString& repository, const QString& ref) {
    return output(repository,
                  {"rev-parse", "--verify", "--quiet", "--end-of-options", ref + "^{commit}"})
        .has_value();
}

// The local changes in `checkout`, as paths, at most `limit` of them.
QStringList localChanges(const QString& checkout, const qsizetype limit = 5) {
    QStringList paths;
    const auto status = inspect(
        checkout,
        {"status", "--porcelain", "-z", "--untracked-files=all", "--ignore-submodules=none"},
        git_inspection::Filters::KeptForCleanCheck);
    if (!status)
        return paths;
    const auto entries = status->split(QChar::Null, Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < entries.size() && paths.size() < limit; ++i) {
        const auto& entry = entries.at(i);
        if (entry.size() > 3)
            paths.append(entry.mid(3));
        if (entry.startsWith(u'R') || entry.startsWith(u'C'))
            ++i; // The rename's source path follows.
    }
    return paths;
}

QString namedChanges(const QStringList& paths) {
    return paths.isEmpty() ? QString{} : QStringLiteral(" (%1)").arg(paths.join(", "));
}

QString fetchFailure(const QString& branch) {
    return QStringLiteral("Could not fetch origin/%1. Check the remote and try again.").arg(branch);
}

// Whether a merge, a rebase or another Git operation is under way in the checkout's `git`
// directory.
bool operationUnderWay(const QDir& git) {
    for (const QString marker : {"MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "rebase-apply",
                                 "rebase-merge", "sequencer", "BISECT_START", "index.lock"})
        if (git.exists(marker))
            return true;
    return false;
}

QString inUse(const QString& branch) {
    return QStringLiteral("A turn or background job works in the checkout of %1, so its files stay "
                          "as they are until it ends.")
        .arg(branch);
}

// Fast-forwards `branch`, checked out in `checkout`, to `commit`, the tip of `upstream`. With
// `follow`, a branch that cannot fast-forward but holds no commit of its own (every commit is on
// another branch or a remote) moves to `commit` instead: the leader's branch after the team's
// integration branch changed or was rewritten. With `keepLocalChanges`, uncommitted and untracked
// files stay and move along unless the update would overwrite them, which Git refuses.
QString fastForward(const QString& checkout, const QString& branch, const QString& commit,
                    const QString& upstream, const CheckoutUse& busyCheckouts,
                    const bool follow = false, const bool keepLocalChanges = false) {
    if (checkoutBranch(checkout) != branch)
        return QStringLiteral("The integration checkout changed branches. Try again.");
    const QString git = worktreeGitDirectory(checkout);
    if (git.isEmpty())
        return QStringLiteral("Could not read Git state for %1.").arg(branch);
    if (operationUnderWay(QDir(git)))
        return QStringLiteral("Finish or abort the Git operation in %1 before syncing.")
            .arg(branch);
    const auto status = inspect(
        checkout, {"status", "--porcelain", "--untracked-files=normal", "--ignore-submodules=none"},
        git_inspection::Filters::KeptForCleanCheck);
    if (!status)
        return QStringLiteral("Could not check %1 for local changes.").arg(branch);
    const bool dirty = !status->isEmpty();
    if (dirty && !keepLocalChanges)
        return QStringLiteral("Commit or set aside the uncommitted changes on %1 before syncing.")
            .arg(branch);
    const auto head = output(checkout, {"rev-parse", "--verify", "HEAD"});
    if (!head)
        return QStringLiteral("Could not read the local tip of %1.").arg(branch);
    if (head->trimmed() == commit)
        return {};
    const auto canAdvance = isAncestor(checkout, head->trimmed(), commit);
    if (!canAdvance)
        return QStringLiteral("Could not compare %1 with %2.").arg(branch, upstream);
    bool move = false;
    if (!*canAdvance) {
        if (follow) {
            const auto own = output(checkout, {"rev-list", "-1", "HEAD", "--not",
                                               "--exclude=" + branch, "--branches", "--remotes"});
            move = own && own->trimmed().isEmpty();
        }
        if (!move)
            return QStringLiteral(
                       "%1 has commits outside %2. Publish or reconcile them before syncing.")
                .arg(branch, upstream);
    }
    // From here to the end no turn or job starts in the checkout.
    const CheckoutUse::Move moving(busyCheckouts, checkout);
    if (!moving.held())
        return inUse(branch);
    const auto collision = [&] {
        return QStringLiteral("The uncommitted files%2 on %1 collide with %3. Commit them, move "
                              "notes into the team plan, or remove them.")
            .arg(branch, namedChanges(localChanges(checkout)), upstream);
    };
    if (move && dirty) {
        // `reset --keep` keeps tracked changes it would not overwrite but may replace an
        // untracked file that `commit` adds, so those are checked here.
        QStringList untracked;
        const auto listed =
            inspect(checkout, {"ls-files", "-z", "--others", "--exclude-standard", "--directory"});
        for (const auto& path : listed.value_or(QString{}).split(QChar::Null, Qt::SkipEmptyParts))
            untracked.append(path);
        if (!untracked.isEmpty()) {
            const auto incoming =
                output(checkout,
                       QStringList{"ls-tree", "-r", "--name-only", "-z", commit, "--"} + untracked);
            if (!incoming || !incoming->isEmpty())
                return collision();
        }
    }
    if (checkoutBranch(checkout) != branch ||
        !output(checkout, move ? QStringList{"reset", "--keep", "--end-of-options", commit}
                               : QStringList{"merge", "--ff-only", "--no-autostash",
                                             "--no-overwrite-ignore", "--no-edit", "--", commit}))
        return dirty ? collision()
                     : QStringLiteral("Could not fast-forward %1 safely. Check its Git status "
                                      "and try again.")
                           .arg(branch);
    return {};
}

// A short-lived linked checkout of the local branch `branch`, which no worktree holds, so Git
// updates its index and worktree together when it fast-forwards.
LeaderCheckout integrationCheckout(const QString& repository, const QString& branch) {
    QTemporaryDir target(repository + QStringLiteral("-integration-XXXXXX"));
    if (!target.isValid())
        return checkoutFailure(QStringLiteral("Could not make a checkout folder beside %1."),
                               repository);
    target.setAutoRemove(false);
    if (!output(repository, {"worktree", "add", "--", target.path(), branch})) {
        QDir().rmdir(target.path());
        return checkoutFailure(QStringLiteral("Git could not prepare the checkout in %1."),
                               target.path());
    }
    const QString path = QFileInfo(target.path()).canonicalFilePath();
    const QString marker = ownershipPath(path);
    if (!marker.isEmpty()) {
        QFile owned(marker);
        (void)owned.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    }
    return {.worktree = path, .created = true};
}

} // namespace

QString leaderBranch(const qint64 teamId) { return teams::branch_names::leaderBranch(teamId); }

bool isPlanningCheckout(const teams::Team& team, const teams::planning::Round& round,
                        const QString& worktree) {
    return !planningRegistration(team, round, worktree).isEmpty();
}

LeaderCheckout preparePlanningCheckout(const teams::Team& team, const teams::planning::Round& round,
                                       const QString& current, const CheckoutUse& busyCheckouts) {
    const QString path = planningPath(team, round);
    const QString checkout = QFileInfo(current).canonicalFilePath();
    const auto blocked = [](const QString& reason) {
        return LeaderCheckout{.error = reason, .notice = reason};
    };
    if (repositoryOf(team.repository) != team.repository || round.integrationBranch.isEmpty() ||
        round.integrationBranch != team.integrationBranch)
        return blocked(QStringLiteral("Planning requires the registered main repository."));
    if (checkout != path) {
        const auto git = worktreeGitDirectory(checkout);
        if (!git.isEmpty() && QFileInfo(QDir(git).filePath("commondir")).isFile()) {
            if (const QString reason = leaveRefusal(checkout, verifiedPlanningHead(team, checkout));
                !reason.isEmpty())
                return checkoutFailure(reason, checkout);
        }
    }
    if (busyCheckouts.contains(path)) {
        auto held =
            blocked(QStringLiteral("The Planning checkout is in use by another turn or job."));
        held.delay = CheckoutDelay::inUse;
        return held;
    }
    if (auto fields = planningRegistration(team, round, path); !fields.isEmpty()) {
        auto repositoryId = fields.value("repository_id").toString();
        const auto base = fields.value("base").toString();
        if (repositoryId.isEmpty()) {
            const auto candidate = planningOrigin(team);
            if (!candidate.isEmpty()) {
                const auto upstream =
                    QStringLiteral("refs/remotes/origin/") + round.integrationBranch;
                // A draft made offline keeps its base. Do not adopt an unrelated hosted repo
                // or let a fetch failure take away access to an existing draft.
                if (fetchIntegration(team) == IntegrationFetch::fetched &&
                    planningOrigin(team) == candidate &&
                    output(team.repository, {"--no-replace-objects", "merge-base", "--is-ancestor",
                                             base, upstream})) {
                    fields.insert("repository_id", candidate);
                    if (savePlanningRegistration(path, fields))
                        repositoryId = candidate;
                }
            }
        }
        return {.worktree = path, .baseCommit = base, .repositoryId = repositoryId};
    }
    if (!round.worktree.isEmpty() || QFileInfo(path).exists() || QFileInfo(path).isSymLink() ||
        hasCommit(team.repository, QStringLiteral("refs/heads/") + round.branch(team.id)))
        return blocked(QStringLiteral("The Planning branch or worktree exists without its round "
                                      "registration. Local work was kept."));

    const auto fetched = fetchIntegration(team);
    if (fetched == IntegrationFetch::failed) {
        auto offline =
            blocked(QStringLiteral("Could not fetch the Integration branch. Try again online."));
        offline.delay = CheckoutDelay::fetchFailed;
        return offline;
    }
    const auto base =
        output(team.repository,
               {"rev-parse", "--verify", "--end-of-options",
                (fetched == IntegrationFetch::fetched ? "refs/remotes/origin/" : "refs/heads/") +
                    round.integrationBranch + "^{commit}"});
    if (!base)
        return blocked(QStringLiteral("Git could not resolve the Integration branch."));
    const auto commit = base->trimmed();
    const auto repoId = fetched == IntegrationFetch::fetched ? planningOrigin(team) : QString{};
    if (!QDir().mkdir(path))
        return blocked(QStringLiteral("Could not reserve a distinct Planning checkout directory."));
    if (!output(team.repository, {"worktree", "add", "--no-track", "-b", round.branch(team.id),
                                  "--", path, commit})) {
        (void)QDir().rmdir(path);
        return blocked(QStringLiteral("Git could not create the Planning branch and checkout."));
    }
    if (!savePlanningRegistration(
            path, QJsonObject{{"round", round.id}, {"base", commit}, {"repository_id", repoId}}))
        return blocked(QStringLiteral("Could not record Planning checkout ownership. "
                                      "The checkout was kept."));
    return {.worktree = path, .created = true, .baseCommit = commit, .repositoryId = repoId};
}

std::optional<LeaderCheckout> readyPlanningCheckout(const teams::Team& team,
                                                    const teams::planning::Round& round,
                                                    const QString& current,
                                                    const CheckoutUse& busyCheckouts) {
    const QString path = planningPath(team, round);
    if (QFileInfo(current).canonicalFilePath() != path || busyCheckouts.contains(path) ||
        round.integrationBranch.isEmpty() || round.integrationBranch != team.integrationBranch)
        return std::nullopt;
    const auto fields = planningRegistration(team, round, path);
    if (fields.isEmpty())
        return std::nullopt;
    return LeaderCheckout{.worktree = path,
                          .baseCommit = fields.value("base").toString(),
                          .repositoryId = fields.value("repository_id").toString()};
}

LeaderCheckout prepareLeaderCheckout(const teams::Team& team, const QString& current,
                                     const CheckoutUse& busyCheckouts) {
    const QString& repository = team.repository;
    const QString& integration = team.integrationBranch;
    const auto fetched = fetchIntegration(team);
    if (fetched == IntegrationFetch::failed) {
        const QString reason = fetchFailure(integration);
        return {.error = reason, .notice = reason, .delay = CheckoutDelay::fetchFailed};
    }
    // Reading the refs and moving the checkout to them is one step to other team Git.
    const RepositoryWrite write(repository);
    // The user's local integration branch follows origin when that is safe. Its checkout may be
    // busy or dirty with the user's own work; that never holds the leader up.
    (void)syncLocalIntegration(team, busyCheckouts);

    const QString remoteRef = QStringLiteral("refs/remotes/origin/") + integration;
    const bool remote = fetched == IntegrationFetch::fetched && hasCommit(repository, remoteRef);
    const QString upstream = remote ? QStringLiteral("origin/") + integration : integration;
    const auto tip =
        output(repository, {"rev-parse", "--verify",
                            (remote ? remoteRef : QStringLiteral("refs/heads/") + integration) +
                                QStringLiteral("^{commit}")});
    if (!tip)
        return checkoutFailure(QStringLiteral("Git could not find the integration branch in %1."),
                               repository);
    const QString commit = tip->trimmed();
    // While planning by pull request, the leader works on the plan branch, in a checkout of its
    // own made from the integration tip; the leader's copy of integration waits as it is.
    const bool planBranch = team.planningPullRequestOpen();
    const QString branch = planBranch ? team.planBranch() : leaderBranch(team.id);
    const QString branchRef = QStringLiteral("refs/heads/") + branch;

    LeaderCheckout ready;
    const QString currentRoot = QFileInfo(current).canonicalFilePath();
    if (!currentRoot.isEmpty() && checkoutBranch(currentRoot) == branch &&
        worktreeCommonDirectory(currentRoot) == worktreeCommonDirectory(repository)) {
        ready.worktree = currentRoot;
    } else {
        const QString git = currentRoot.isEmpty() ? QString{} : worktreeGitDirectory(currentRoot);
        // The primary checkout belongs to the user. Selecting another checkout leaves it alone.
        // A linked checkout the leader worked in may hold its work.
        if (!git.isEmpty() && QFileInfo(QDir(git).filePath("commondir")).isFile()) {
            if (const QString reason =
                    leaveRefusal(currentRoot, verifiedPlanningHead(team, currentRoot));
                !reason.isEmpty())
                return checkoutFailure(reason, currentRoot);
        }
        ready.worktree = existingCheckout(repository, branchRef);
    }
    if (ready.worktree.isEmpty()) {
        const QString preferred =
            planBranch ? QStringLiteral("%1-team-%2-plan-%3")
                             .arg(repository)
                             .arg(team.id)
                             .arg(team.planNumber)
                       : QStringLiteral("%1-team-%2-leader").arg(repository).arg(team.id);
        std::optional<QTemporaryDir> fallback;
        QString target = preferred;
        if (QFileInfo(preferred).exists() || QFileInfo(preferred).isSymLink() ||
            !QDir().mkdir(preferred)) {
            fallback.emplace(preferred + QStringLiteral("-XXXXXX"));
            if (!fallback->isValid())
                return checkoutFailure(
                    QStringLiteral("Could not make a checkout folder beside %1."), repository);
            fallback->setAutoRemove(false);
            target = fallback->path();
        }
        QStringList args{"worktree", "add"};
        if (hasCommit(repository, branchRef))
            args << "--" << target << branch;
        else if (planBranch)
            args << "--no-track" << "-b" << branch << "--" << target << commit;
        else if (remote)
            args << "--track" << "-b" << branch << "--" << target << upstream;
        else
            args << "--no-track" << "-b" << branch << "--" << target << integration;
        if (!output(repository, args)) {
            const QString registered = existingCheckout(repository, branchRef);
            QDir().rmdir(target);
            if (!registered.isEmpty() && registered != QFileInfo(target).canonicalFilePath())
                return {.worktree = registered};
            return checkoutFailure(QStringLiteral("Git could not prepare the checkout in %1."),
                                   target);
        }
        ready.worktree = QFileInfo(target).canonicalFilePath();
        ready.created = true;
        const QString marker = ownershipPath(ready.worktree);
        if (!marker.isEmpty()) {
            QFile owned(marker);
            // With no marker the checkout remains usable and is left on disk.
            (void)owned.open(QIODevice::WriteOnly | QIODevice::NewOnly);
        }
    }
    // The plan branch is the leader's own work: nothing updates it.
    if (planBranch)
        return ready;
    ready.followsOrigin = remote;
    // `git status` and `git pull` in the leader's checkout compare with the integration branch,
    // also after the team changed it. updateLeaderCheckout reads from it that the checkout was
    // prepared for this branch.
    if (remote)
        (void)output(ready.worktree, {"branch", "--set-upstream-to=" + upstream, branch});
    if (const QString refused =
            fastForward(ready.worktree, branch, commit, upstream, busyCheckouts, /*follow=*/true,
                        /*keepLocalChanges=*/true);
        !refused.isEmpty()) {
        // The leader's checkout exists on its branch; only the update waits. Its turn runs there
        // and is told why, rather than failing until someone cleans the checkout.
        ready.notice = refused;
        ready.unsynced = true;
        if (refused == inUse(branch))
            ready.delay = CheckoutDelay::inUse;
    }
    return ready;
}

std::optional<LeaderCheckout> updateLeaderCheckout(const teams::Team& team, const QString& current,
                                                   const CheckoutUse& busyCheckouts) {
    const QString& repository = team.repository;
    const bool planBranch = team.planningPullRequestOpen();
    const QString branch = planBranch ? team.planBranch() : leaderBranch(team.id);
    LeaderCheckout ready{.worktree = QFileInfo(current).canonicalFilePath()};
    if (ready.worktree.isEmpty() || checkoutBranch(ready.worktree) != branch ||
        worktreeCommonDirectory(ready.worktree) != worktreeCommonDirectory(repository))
        return std::nullopt;
    if (planBranch)
        return ready;

    // One call for the leader's commit, the branch it follows and both integration tips.
    const QString own = QStringLiteral("refs/heads/") + branch;
    const QString local = QStringLiteral("refs/heads/") + team.integrationBranch;
    const QString remote = QStringLiteral("refs/remotes/origin/") + team.integrationBranch;
    const auto listed =
        output(repository, {"for-each-ref", "--format=%(refname)%00%(objectname)%00%(upstream)",
                            own, local, remote});
    if (!listed)
        return std::nullopt;
    QHash<QString, QString> commits;
    QString follows;
    for (const QString& line : listed->split(u'\n', Qt::SkipEmptyParts)) {
        const auto fields = line.split(QChar::Null);
        commits.insert(fields.value(0), fields.value(1));
        if (fields.value(0) == own)
            follows = fields.value(2);
    }
    ready.followsOrigin = follows == remote && commits.contains(remote);
    if (!ready.followsOrigin) {
        // Without an origin nothing is fetched. Otherwise the team chose another integration
        // branch, or this one was never fetched.
        const auto remotes = output(repository, {"remote"});
        if (!remotes || remotes->split(u'\n').contains(QStringLiteral("origin")))
            return std::nullopt;
    }
    const QString commit = commits.value(ready.followsOrigin ? remote : local);
    if (commit.isEmpty())
        return std::nullopt;

    const QString git = worktreeGitDirectory(ready.worktree);
    if (commits.value(own) != commit || git.isEmpty() || operationUnderWay(QDir(git))) {
        const QString upstream =
            (ready.followsOrigin ? QStringLiteral("origin/") : QString{}) + team.integrationBranch;
        if (const RepositoryWrite write(repository, repositoryWaitMs); write.held()) {
            ready.notice = fastForward(ready.worktree, branch, commit, upstream, busyCheckouts,
                                       /*follow=*/true, /*keepLocalChanges=*/true);
            if (ready.notice == inUse(branch))
                ready.delay = CheckoutDelay::inUse;
        } else {
            ready.notice = QStringLiteral("Another Git command is writing to the repository, so "
                                          "%1 did not wait to move to %2.")
                               .arg(branch, upstream);
            ready.delay = CheckoutDelay::repositoryBusy;
        }
    }
    if (ready.notice.isEmpty() && ready.followsOrigin &&
        integrationFreshness(repository, team.integrationBranch).failed) {
        ready.notice = fetchFailure(team.integrationBranch);
        ready.delay = CheckoutDelay::fetchFailed;
    }
    ready.unsynced = !ready.notice.isEmpty();
    return ready;
}

QString syncLocalIntegration(const teams::Team& team, const CheckoutUse& busyCheckouts) {
    const QString branch = team.integrationBranch;
    if (branch.isEmpty())
        return {};
    const RepositoryWrite write(team.repository);
    const QString local = QStringLiteral("refs/heads/") + branch;
    const QString remote = QStringLiteral("refs/remotes/origin/") + branch;
    if (!hasCommit(team.repository, remote))
        return {};
    const auto tip = output(team.repository, {"rev-parse", "--verify", remote + "^{commit}"});
    if (!tip)
        return QStringLiteral("Could not read origin/%1 after fetching.").arg(branch);
    const QString commit = tip->trimmed();

    QString checkout = existingCheckout(team.repository, local);
    if (checkout.isEmpty() && !hasCommit(team.repository, local)) {
        // Creating an absent branch cannot overwrite any commit.
        if (output(team.repository, {"branch", "--track", "--", branch, remote}))
            return {};
        return QStringLiteral("Could not create the local branch %1 from origin.").arg(branch);
    }
    if (checkout.isEmpty()) {
        const auto current = output(team.repository, {"rev-parse", "--verify", local});
        if (!current)
            return QStringLiteral("Could not read the local branch %1.").arg(branch);
        if (current->trimmed() == commit)
            return {};
        const auto canAdvance = isAncestor(team.repository, current->trimmed(), commit);
        if (!canAdvance)
            return QStringLiteral("Could not compare %1 with origin.").arg(branch);
        if (!*canAdvance)
            return QStringLiteral("%1 has commits outside origin/%1. Publish or reconcile them "
                                  "before syncing.")
                .arg(branch);
        // Git owns the checkout lock and will refuse if another worktree took the branch.
        // Use a short-lived linked checkout so Git also updates its index and worktree together.
        const auto temporary = integrationCheckout(team.repository, branch);
        if (!temporary.error.isEmpty())
            return QStringLiteral("Could not open a checkout to fast-forward %1.").arg(branch);
        checkout = temporary.worktree;
        const auto result = fastForward(checkout, branch, commit,
                                        QStringLiteral("origin/") + branch, busyCheckouts);
        if (temporary.created)
            removeUnusedLeaderCheckout(checkout);
        return result;
    }
    return fastForward(checkout, branch, commit, QStringLiteral("origin/") + branch, busyCheckouts);
}

void removeUnusedLeaderCheckout(const QString& worktree) {
    const QString marker = ownershipPath(worktree);
    if (marker.isEmpty() || !QFileInfo(marker).isFile() || !leaveRefusal(worktree).isEmpty())
        return;
    const QString repository = repositoryOf(worktree);
    if (!repository.isEmpty())
        (void)output(repository, {"worktree", "remove", "--", worktree});
}

void removeMergedPlanningCheckout(const teams::Team& team, const teams::planning::Round& round) {
    if (round.state != teams::planning::State::merged || round.mergeCommit.isEmpty() ||
        !isPlanningCheckout(team, round, round.worktree) ||
        !leaveRefusal(round.worktree, round.commit).isEmpty())
        return;
    // Keep the round branch and commits for history, including for squash merges.
    (void)output(team.repository, {"worktree", "remove", "--", round.worktree});
}

} // namespace faifocode::daemon::team_git
