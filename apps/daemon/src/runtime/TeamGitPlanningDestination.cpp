// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamGit.h"

#include "cloud/WorktreeBranches.h"
#include "cloud/WorktreeRepositories.h"
#include "runtime/WorktreeAddition.h"
#include "teams/TeamCompletionPolicy.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

namespace faifocode::daemon::team_git {
namespace {

QString registrationPath(const teams::Team& team) {
    const auto git = worktreeCommonDirectory(team.repository);
    return git.isEmpty()
               ? QString{}
               : QDir(git).filePath(
                     QStringLiteral("faifocode-planning-%1-%2").arg(team.id).arg(team.planNumber));
}

QJsonObject readRegistration(const QString& filename) {
    QFile file(filename);
    if (filename.isEmpty() || QFileInfo(filename).isSymLink() || !file.open(QIODevice::ReadOnly) ||
        file.size() > 4096)
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool reserve(const QString& filename, const QJsonObject& registration) {
    if (filename.isEmpty() || QFileInfo::exists(filename) || QFileInfo(filename).isSymLink())
        return false;
    QSaveFile file(filename);
    const auto bytes = QJsonDocument(registration).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QString originUrl(const QString& checkout, const QStringList& options) {
    const auto urls = output(checkout, QStringList{"remote", "get-url"} + options +
                                           QStringList{"--all", "origin"});
    const auto url = urls.value_or(QString{}).trimmed();
    return url.contains(u'\n') ? QString{} : url;
}

} // namespace

QString planningDestinationIdentity(const QString& checkout) {
    const auto fetch = originUrl(checkout, {});
    const auto push = originUrl(checkout, {"--push"});
    const auto origin = teams::completion::repositoryId(fetch);
    if (fetch.isEmpty() || push.isEmpty() ||
        (fetch != push && (origin.isEmpty() || teams::completion::repositoryId(push) != origin)))
        return {};
    return QString::fromLatin1(
        QCryptographicHash::hash(fetch.toUtf8(), QCryptographicHash::Sha256).toHex());
}

LeaderCheckout preparePlanningDestination(const teams::Team& team, const CheckoutUse& busy,
                                          const PlanningDocuments& documents,
                                          const QString& expectedIdentity) {
    const auto fail = [](const QString& message) { return LeaderCheckout{.error = message}; };
    const QString path =
        QStringLiteral("%1-team-%2-plan-%3").arg(team.repository).arg(team.id).arg(team.planNumber);
    const QString branch = team.planBranch();
    const QString remoteRef = "refs/remotes/origin/" + team.integrationBranch;
    const RepositoryWrite write(team.repository, 0);
    const CheckoutUse::Move move(busy, path);
    if (!write.held() || !move.held())
        return fail(QStringLiteral(
            "The destination repository or checkout is in use. Try again when it is idle."));
    const auto identity = planningDestinationIdentity(team.repository);
    if (identity.isEmpty() || (!expectedIdentity.isEmpty() && identity != expectedIdentity))
        return fail(QStringLiteral("The destination origin changed or could not be verified. "
                                   "Preview the destination again."));
    const auto copy = [&](const QString& checkout) {
        if (!documents.files.isEmpty() && planningDestinationIdentity(checkout) != identity)
            return QStringLiteral("The destination origin changed. Preview the destination again.");
        return carryPlanningDocuments(checkout, documents);
    };
    const auto base = output(
        team.repository, {"rev-parse", "--verify", "--end-of-options", remoteRef + "^{commit}"});
    if (!base)
        return fail(QStringLiteral("Fetch the destination integration branch from origin first."));
    const auto reservation = registrationPath(team);
    auto saved = readRegistration(reservation);
    const auto reservedBase = saved.take("base").toString();
    const QJsonObject scope{
        {"branch", branch}, {"integration_branch", team.integrationBranch}, {"origin", identity}};
    // A previous attempt can retain its pinned base when origin only moved forward.
    const bool reserved =
        saved == scope && !reservedBase.isEmpty() &&
        (reservedBase == base->trimmed() ||
         (QRegularExpression(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"))
              .match(reservedBase)
              .hasMatch() &&
          output(team.repository, {"--no-replace-objects", "merge-base", "--is-ancestor",
                                   reservedBase, remoteRef})));
    const auto pinnedBase = reserved ? reservedBase : base->trimmed();
    auto registration = scope;
    registration.insert("base", pinnedBase);
    const QFileInfo target(path);
    if (target.exists() || target.isSymLink()) {
        const auto common = worktreeCommonDirectory(path);
        if (target.isSymLink() || common.isEmpty() ||
            common != worktreeCommonDirectory(team.repository) || checkoutBranch(path) != branch ||
            !reserved)
            return fail(QStringLiteral("The destination checkout already exists: %1.").arg(path));
        const auto head = output(path, {"rev-parse", "--verify", "HEAD"});
        const auto status = inspect(
            path, {"status", "--porcelain", "-z", "--untracked-files=all", "--ignored=matching"});
        if (!head || head->trimmed() != pinnedBase || !status)
            return fail(QStringLiteral("The destination checkout has work in it: %1.").arg(path));
        if (!status->isEmpty()) {
            QJsonArray selected;
            for (const auto& name : documents.files.keys())
                selected.append(name);
            const auto copied = readPlanningDocuments(path, selected);
            QSet<QString> files;
            for (const auto& line : status->split(QChar::Null, Qt::SkipEmptyParts))
                if (line.startsWith("?? "))
                    files.insert(line.mid(3));
            if (copied.files.isEmpty() || copied.files != documents.files ||
                files != QSet<QString>(copied.files.keyBegin(), copied.files.keyEnd()) ||
                files.size() != status->count(QChar::Null))
                return fail(
                    QStringLiteral("The destination checkout has work in it: %1.").arg(path));
        } else if (const auto error = copy(path); !error.isEmpty()) {
            return fail(error);
        }
        return {.worktree = path, .baseCommit = pinnedBase};
    }
    const auto taken = branchTaken(team.repository, branch);
    const auto branchRef = "refs/heads/" + branch;
    const auto head = output(team.repository, {"rev-parse", "--verify", "--quiet", branchRef});
    const bool reuseBranch = reserved && head && head->trimmed() == pinnedBase;
    if (!taken || (*taken && !reuseBranch))
        return fail(
            QStringLiteral("The destination Planning branch %1 is unavailable.").arg(branch));
    if (!reserved && !reserve(reservation, registration))
        return fail(QStringLiteral("Could not reserve the destination Planning checkout."));
    const QStringList add = reuseBranch ? QStringList{"worktree", "add", "--", path, branch}
                                        : QStringList{"worktree", "add", "--no-track", "-b",
                                                      branch,     "--",  path,         pinnedBase};
    if (!output(team.repository, add))
        return fail(QStringLiteral("Git could not create the destination Planning checkout: %1.")
                        .arg(path));
    if (const auto error = copy(path); !error.isEmpty())
        return fail(error);
    return {.worktree = path, .created = true, .baseCommit = pinnedBase};
}

QString checkPlanningPullRequestTarget(const teams::Team& team, const QString& checkout,
                                       const QJsonObject& target) {
    const auto common = worktreeCommonDirectory(checkout);
    if (common.isEmpty() || common != worktreeCommonDirectory(team.repository))
        return QStringLiteral("Use the leader's Planning checkout in %1. To use another "
                              "repository, choose Change repository in Planning.")
            .arg(team.repository);
    if (target.value("head").toString() != team.planBranch() ||
        checkoutBranch(checkout) != team.planBranch())
        return QStringLiteral(
                   "Use the leader's Planning branch %1 both in the checkout and as the PR head.")
            .arg(team.planBranch());
    if (target.value("base").toString() != team.integrationBranch)
        return QStringLiteral("Set the PR base to %1. To change that branch, choose Change "
                              "repository in Planning.")
            .arg(team.integrationBranch);
    const auto fetchUrl = originUrl(checkout, {});
    const auto pushUrl = originUrl(checkout, {"--push"});
    const auto remote = teams::completion::repositoryId(fetchUrl);
    const QUrl prRepository(target.value("repository").toString(), QUrl::StrictMode);
    if (remote.isEmpty() || prRepository.scheme() != "https" ||
        !prRepository.userInfo().isEmpty() ||
        prRepository.path().split(u'/', Qt::SkipEmptyParts).size() != 2 ||
        teams::completion::repositoryId(prRepository.toString()) != remote ||
        teams::completion::repositoryId(pushUrl) != remote)
        return QStringLiteral("Use the HTTPS repository URL for origin. Both fetch and push URLs "
                              "for origin must name that same repository. To target a different "
                              "repository, choose Change repository in Planning.");
    const auto pinnedOrigin = team.planSdd.value("repository_id").toString();
    if (!pinnedOrigin.isEmpty() && remote != pinnedOrigin)
        return QStringLiteral("Restore the origin recorded by the Planning check, or switch the "
                              "Planning destination.");
    const auto remoteBase = "refs/remotes/origin/" + team.integrationBranch;
    if (!output(checkout, {"--no-replace-objects", "merge-base", "HEAD", remoteBase}))
        return QStringLiteral(
                   "Fetch origin/%1 and use a Planning branch with history from that base.")
            .arg(team.integrationBranch);
    return {};
}

} // namespace faifocode::daemon::team_git
