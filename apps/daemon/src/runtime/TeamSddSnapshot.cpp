// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamSddSnapshot.h"

#include "ProcessEnvironment.h"
#include "runtime/TeamGit.h"
#include "teams/sdd/ArtifactReader.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

namespace faifocode::daemon::team_git {
namespace {

using namespace teams::sdd;
using namespace teams::sdd::detail;
constexpr qsizetype treeBytes = 2 * 1024 * 1024;

bool oid(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("\\A(?:[0-9a-f]{40}|[0-9a-f]{64})\\z"));
    return pattern.match(value).hasMatch();
}

class SnapshotReader {
  public:
    explicit SnapshotReader(const QString& repository) : repository_(repository) { timer_.start(); }

    std::optional<QByteArray> git(const QStringList& args, qsizetype limit) const {
        auto env = tool_locations::processEnvironment();
        for (const auto& name : env.keys())
            if (name.startsWith("GIT_", Qt::CaseInsensitive))
                env.remove(name);
        git_inspection::blockDownloads(env);
        QProcess process;
        process.setWorkingDirectory(repository_);
        process.setProcessEnvironment(env);
        process.setStandardErrorFile(QProcess::nullDevice());
        process.start("git", QStringList{"--no-replace-objects"} + args, QIODevice::ReadOnly);
        QByteArray bytes;
        for (;;) {
            const qint64 left = 15000 - timer_.elapsed();
            if (left > 0 && process.state() != QProcess::NotRunning)
                process.waitForReadyRead(static_cast<int>(left));
            bytes += process.readAllStandardOutput();
            if (bytes.size() > limit || timer_.elapsed() >= 15000) {
                if (process.state() != QProcess::NotRunning) {
                    process.kill();
                    process.waitForFinished();
                }
                return std::nullopt;
            }
            if (process.state() == QProcess::NotRunning)
                break;
        }
        if (process.error() == QProcess::FailedToStart ||
            process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
            return std::nullopt;
        return bytes;
    }

    struct Node {
        QString name;
        QString type;
        QString mode;
        QString object;
    };

    const QList<Node>* tree(const QString& object) {
        const auto found = trees_.constFind(object);
        if (found != trees_.cend())
            return &found.value();
        const auto listed = git({"ls-tree", "-z", object}, treeBytes);
        if (!listed || listed->size() > 8 * 1024 * 1024 - treeBytes_)
            return nullptr;
        treeBytes_ += listed->size();
        QList<Node> nodes;
        for (const auto& record : listed->split('\0')) {
            if (record.isEmpty())
                continue;
            const auto tab = record.indexOf('\t');
            const auto fields = record.left(tab).split(' ');
            if (tab < 0 || fields.size() != 3 || !oid(QString::fromLatin1(fields.at(2))))
                return nullptr;
            nodes.append({QString::fromUtf8(record.mid(tab + 1)), QString::fromLatin1(fields.at(1)),
                          QString::fromLatin1(fields.first()), QString::fromLatin1(fields.at(2))});
        }
        return &trees_.insert(object, nodes).value();
    }

    bool read(const QString& root, const QString& path, QJsonObject& blobs, bool subtree = false) {
        const auto pieces = path.split(u'/');
        QString parent;
        QString object = root;
        for (qsizetype index = 0; index < pieces.size(); ++index) {
            const auto* children = tree(object);
            if (!children)
                return false;
            const auto& part = pieces.at(index);
            const auto prefix = parent + part;
            std::optional<Node> match;
            for (const auto& node : *children) {
                if (node.name.compare(part, Qt::CaseInsensitive) != 0)
                    continue;
                if (match || node.name != part) {
                    // Give the native validator a conflicting entry at this canonical path.
                    entries.append({prefix, {}, EntryKind::Other});
                    return entries.size() <= maximumEntries;
                }
                match = node;
            }
            if (!match) {
                if (!subtree)
                    blobs.insert(path, QJsonValue::Null);
                return true;
            }
            if (index + 1 == pieces.size()) {
                if (subtree && match->type == "tree")
                    return descend(match->object, prefix, blobs, pieces.size());
                return add(*match, prefix, blobs);
            }
            if (match->type != "tree")
                return add(*match, prefix, blobs);
            object = match->object;
            parent = prefix + u'/';
        }
        return false;
    }

    QList<Entry> entries;

  private:
    bool add(const Node& node, const QString& path, QJsonObject& blobs) {
        if (entries.size() >= maximumEntries || !safePath(path))
            return false;
        const auto kind = node.mode == "120000"                            ? EntryKind::Link
                          : node.mode == "100644" || node.mode == "100755" ? EntryKind::Regular
                                                                           : EntryKind::Other;
        QByteArray bytes;
        if (kind == EntryKind::Regular) {
            if (const auto read = git({"cat-file", "blob", node.object},
                                      qMin(maximumBlobBytes, maximumSnapshotBytes - bytes_)))
                bytes = *read;
            else
                return false;
        }
        bytes_ += bytes.size();
        entries.append({path, bytes, kind});
        blobs.insert(path, QJsonObject{{"oid", node.object}, {"mode", node.mode}});
        return true;
    }

    bool descend(const QString& treeId, const QString& path, QJsonObject& blobs, qsizetype depth) {
        const auto* found = tree(treeId);
        if (!found || depth >= 8)
            return false;
        const auto nodes = *found;
        if (nodes.isEmpty())
            return entries.size() < maximumEntries &&
                   add({{}, "tree", "040000", treeId}, path, blobs);
        for (const auto& node : nodes) {
            const auto child = path + u'/' + node.name;
            if (node.type == "tree" ? !descend(node.object, child, blobs, depth + 1)
                                    : !add(node, child, blobs))
                return false;
        }
        return true;
    }

    QString repository_;
    QElapsedTimer timer_;
    QMap<QString, QList<Node>> trees_;
    qsizetype bytes_{0};
    qsizetype treeBytes_{0};
};

QJsonObject status(const Status& value) {
    const auto presence = value.presence == Presence::Present      ? "present"
                          : value.presence == Presence::Unreadable ? "unreadable"
                                                                   : "missing";
    return {{"presence", presence}, {"valid", value.valid}, {"blocked", value.blocked}};
}

QJsonObject statuses(const QMap<QString, Status>& values) {
    QJsonObject result;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        result.insert(it.key(), status(it.value()));
    return result;
}

} // namespace

SddSnapshot readSddSnapshot(const teams::Team& team, const QString& commit, const QString& change) {
    if (!oid(commit) || !validId(change))
        return {.error = "invalid_snapshot_identity"};
    SnapshotReader reader(team.repository);
    const auto type = reader.git({"cat-file", "-t", commit}, 32);
    if (!type || type->trimmed() != "commit")
        return {.error = "missing_commit"};
    SddSnapshot result;
    const auto root = QStringLiteral("openspec/changes/%1/").arg(change);
    for (const auto& name : {"proposal.md", "design.md", "tasks.md"})
        if (!reader.read(commit, root + QLatin1StringView(name), result.artifacts))
            return {.error = "unreadable_artifacts"};
    if (!reader.read(commit, root + "specs", result.artifacts, true))
        return {.error = "unreadable_artifacts"};
    const auto initial = readArtifacts(reader.entries, change);
    for (auto it = initial.deltas.cbegin(); it != initial.deltas.cend(); ++it) {
        const auto path = QStringLiteral("openspec/specs/%1/spec.md").arg(it.key());
        if (!reader.read(commit, path, result.baselines))
            return {.error = "unreadable_baselines"};
    }
    QSet<QString> lanes;
    for (const auto& member : team.members)
        if (member.role == teams::role::developer)
            lanes.insert(member.lane);
    result.validation = validateArtifacts(reader.entries, change, lanes);
    const auto& documents = result.validation.artifacts;
    QJsonArray diagnostics;
    for (const auto& issue : documents.diagnostics)
        diagnostics.append(QJsonObject{{"path", issue.source.path},
                                       {"line", issue.source.line},
                                       {"offset", issue.source.offset},
                                       {"length", issue.source.length},
                                       {"message", issue.message}});
    result.status = {{"proposal", status(documents.proposal)},
                     {"design", status(documents.design)},
                     {"specs", status(documents.specs)},
                     {"tasks", status(documents.tasks)},
                     {"deltas", statuses(documents.deltas)},
                     {"baselines", statuses(documents.baselines)},
                     {"diagnostics", diagnostics}};
    result.valid = !result.validation.deliverables.isEmpty();
    return result;
}

QString checkSddCheckout(const teams::Team& team, const QString& worktree, const QString& head) {
    if (worktree.isEmpty() ||
        QFileInfo(worktree).canonicalFilePath() == QFileInfo(team.repository).canonicalFilePath() ||
        QFileInfo(repositoryOf(worktree)).canonicalFilePath() !=
            QFileInfo(team.repository).canonicalFilePath() ||
        inspect(worktree, {"symbolic-ref", "--quiet", "HEAD"}).value_or(QString{}).trimmed() !=
            "refs/heads/" + team.planBranch())
        return "wrong_checkout";
    if (!oid(head) ||
        inspect(worktree, {"rev-parse", "--verify", "HEAD"}).value_or(QString{}).trimmed() != head)
        return "stale_head";
    return {};
}

void attachSddMerge(const teams::Team& team, teams::PullRequestFact& fact) {
    const auto& sdd = team.planSdd;
    fact.sddRevision = sdd.value("revision").toInteger(-1);
    fact.sddRound = team.planNumber;
    if (fact.state != "merged" || fact.draft || fact.url != team.planPullRequest ||
        fact.fromFork != std::optional(false) ||
        fact.originId != std::optional(fact.repositoryId) ||
        fact.repositoryId != sdd.value("repository_id").toString() ||
        fact.headBranch != team.planBranch() || fact.baseBranch != team.integrationBranch ||
        sdd.value("head") != fact.headCommit || sdd.value("state") != "checked")
        return;
    const auto change = sdd.value("change_id").toString();
    auto merged = readSddSnapshot(team, fact.mergeCommit, change);
    // Fetch only after the live origin has matched the recorded identity. The snapshot always
    // names the exact host commit, even if the fetched ref has already moved past it.
    if (merged.error == "missing_commit" && completionOrigin(team.repository) == fact.originId &&
        fetchIntegration(team) == IntegrationFetch::fetched &&
        completionOrigin(team.repository) == fact.originId)
        merged = readSddSnapshot(team, fact.mergeCommit, change);
    if (!merged.error.isEmpty()) {
        fact.sddError = merged.error;
        return;
    }
    const auto reviewed = readSddSnapshot(team, fact.headCommit, change);
    if (!reviewed.error.isEmpty()) {
        fact.sddError = reviewed.error;
        return;
    }
    if (!reviewed.valid || !merged.valid || reviewed.artifacts != merged.artifacts ||
        reviewed.baselines != merged.baselines) {
        fact.sddError = "snapshot_changed";
        return;
    }
    fact.sddMerge = {{"pull_request", fact.url},
                     {"head", fact.headCommit},
                     {"merge_commit", fact.mergeCommit},
                     {"repository_id", fact.repositoryId},
                     {"branch", fact.headBranch},
                     {"integration_branch", fact.baseBranch},
                     {"change_id", change},
                     {"artifacts", merged.artifacts},
                     {"baselines", merged.baselines}};
}

} // namespace faifocode::daemon::team_git
