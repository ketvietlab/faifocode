// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamSddSnapshot.h"

#include "ProcessEnvironment.h"
#include "runtime/TeamGit.h"
#include "teams/sdd/ArtifactReader.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>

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
    result.entries = std::move(reader.entries);
    return result;
}

SddSnapshot readSpecKitSnapshot(const teams::Team& team, const QString& commit,
                                const QString& featureId) {
    if (!oid(commit) || !spec_kit::validFeatureId(featureId))
        return {.error = "invalid_snapshot_identity"};
    SnapshotReader reader(team.repository);
    const auto type = reader.git({"cat-file", "-t", commit}, 32);
    if (!type || type->trimmed() != "commit")
        return {.error = "missing_commit"};
    SddSnapshot result;
    if (!reader.read(commit, ".specify/memory/constitution.md", result.baselines) ||
        !reader.read(commit, "AGENTS.md", result.baselines) ||
        !reader.read(commit, "specs/" + featureId, result.artifacts, true))
        return {.error = "unreadable_artifacts"};
    QSet<QString> lanes;
    for (const auto& member : team.members)
        if (member.role == teams::role::developer)
            lanes.insert(member.lane);
    result.feature = spec_kit::readFeature(reader.entries, featureId, lanes);
    const auto& feature = *result.feature;
    QJsonArray diagnostics;
    for (const auto& issue : feature.issues)
        diagnostics.append(QJsonObject{{"path", issue.source.path},
                                       {"line", issue.source.line},
                                       {"id", issue.id},
                                       {"remedy", issue.remedy}});
    result.status = {
        {"constitution", status(feature.constitution)}, {"agents", status(feature.agents)},
        {"specify", status(feature.specify)},           {"plan", status(feature.plan)},
        {"checklist", status(feature.checklist)},       {"tasks", status(feature.tasks)},
        {"analyze", status(feature.analyze)},           {"diagnostics", diagnostics}};
    if (!feature.dependencyAdvice.isEmpty())
        result.status.insert("dependency_advice", feature.dependencyAdvice);
    result.valid = feature.valid();
    result.entries = std::move(reader.entries);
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

namespace {

void attachSddMergeAtBranch(const teams::Team& team, const QString& branch,
                            teams::PullRequestFact& fact) {
    const auto& sdd = team.planSdd;
    fact.sddRevision = sdd.value("revision").toInteger(-1);
    fact.sddRound = team.planNumber;
    if (fact.state != "merged" || fact.draft || fact.url != team.planPullRequest ||
        fact.fromFork != std::optional(false) ||
        fact.originId != std::optional(fact.repositoryId) ||
        fact.repositoryId != sdd.value("repository_id").toString() || fact.headBranch != branch ||
        fact.baseBranch != team.integrationBranch || sdd.value("head") != fact.headCommit ||
        sdd.value("state") != "checked")
        return;
    const auto version = teams::planning::sddVersion(sdd);
    if (version == 0) {
        fact.sddError = "sdd_version_mismatch";
        return;
    }
    const bool v2 = version == 2;
    const auto identityKey = v2 ? "feature_id" : "change_id";
    const auto change = sdd.value(identityKey).toString();
    const auto readSnapshot = v2 ? readSpecKitSnapshot : readSddSnapshot;
    auto merged = readSnapshot(team, fact.mergeCommit, change);
    // Fetch only after the live origin has matched the recorded identity. The snapshot always
    // names the exact host commit, even if the fetched ref has already moved past it.
    if (merged.error == "missing_commit" && completionOrigin(team.repository) == fact.originId &&
        fetchIntegration(team) == IntegrationFetch::fetched &&
        completionOrigin(team.repository) == fact.originId)
        merged = readSnapshot(team, fact.mergeCommit, change);
    if (!merged.error.isEmpty()) {
        fact.sddError = merged.error;
        return;
    }
    const auto reviewed = readSnapshot(team, fact.headCommit, change);
    if (!reviewed.error.isEmpty()) {
        fact.sddError = reviewed.error;
        return;
    }
    if (!reviewed.valid || !merged.valid || reviewed.artifacts != merged.artifacts ||
        reviewed.baselines != merged.baselines ||
        (v2 && (reviewed.artifacts != sdd.value("checked_artifacts").toObject() ||
                reviewed.baselines != sdd.value("checked_baselines").toObject()))) {
        fact.sddError = "snapshot_changed";
        return;
    }
    fact.sddMerge = {{"pull_request", fact.url},
                     {"head", fact.headCommit},
                     {"merge_commit", fact.mergeCommit},
                     {"repository_id", fact.repositoryId},
                     {"branch", fact.headBranch},
                     {"integration_branch", fact.baseBranch},
                     {identityKey, change},
                     {"artifacts", merged.artifacts},
                     {"baselines", merged.baselines}};
    if (v2)
        fact.sddMerge.insert(teams::planning::sddVersionKey, version);
}

} // namespace

void attachSddMerge(const teams::Team& team, teams::PullRequestFact& fact) {
    attachSddMergeAtBranch(team, team.planBranch(), fact);
}

QString attachRecoveredSddMerge(const teams::Team& round, teams::PullRequestFact& fact) {
    fact.sddMerge = {};
    fact.sddError.clear();
    const auto& record = round.planSdd;
    if (record.value("state") != "ended_manually" || round.planning)
        return "round_not_recoverable";
    if (record.value("manual_end_source").toObject().isEmpty())
        return "missing_check";
    if (!fact.error.isEmpty() || fact.state != "merged" || fact.draft ||
        fact.url != round.planPullRequest || !oid(fact.mergeCommit) || fact.headBranch.isEmpty())
        return "unverified_pull_request";
    const auto pinned = record.value("repository_id").toString();
    if (pinned.isEmpty() || fact.fromFork != std::optional(false) || fact.repositoryId != pinned ||
        fact.originRepository != round.repository || fact.originId != std::optional(pinned) ||
        completionOrigin(round.repository) != fact.originId)
        return "wrong_repository";
    if (round.integrationBranch.isEmpty() || fact.baseBranch != round.integrationBranch)
        return "wrong_base";
    if (!oid(fact.headCommit) || fact.headCommit != record.value("head").toString())
        return "wrong_head";

    auto checked = round;
    checked.planSdd.insert("state", "checked");
    attachSddMergeAtBranch(checked, fact.headBranch, fact);
    if (fact.sddMerge.isEmpty())
        return fact.sddError.isEmpty() ? QStringLiteral("missing_snapshot") : fact.sddError;
    const auto tip = taskIntegrationTip(round);
    if (tip.isEmpty() ||
        isAncestor(round.repository, fact.mergeCommit, tip) != std::optional(true)) {
        fact.sddMerge = {};
        return "merge_outside_integration";
    }
    if (completionOrigin(round.repository) != fact.originId) {
        fact.sddMerge = {};
        return "wrong_repository";
    }
    return {};
}

SddArchivePlan planSddArchive(const teams::Team& team, const QJsonObject& round,
                              const QString& base, const QSet<QString>& acceptedItems) {
    const auto change = round.value("change_id").toString();
    const auto approved = round.value("merge_commit").toString();
    const auto archive = round.value("archive").toObject();
    const auto date = archive.value("date").toString();
    const auto destination = archive.value("path").toString();
    const auto source = QStringLiteral("openspec/changes/%1/").arg(change);
    const auto parsedDate = QDate::fromString(date, Qt::ISODate);
    if (!validId(change) || !oid(approved) || !oid(base) || !parsedDate.isValid() ||
        parsedDate.toString(Qt::ISODate) != date ||
        destination != QStringLiteral("openspec/changes/archive/%1-%2").arg(date, change))
        return {.error = "invalid_archive_identity"};
    if (isAncestor(team.repository, approved, base) != std::optional(true))
        return {.error = "archive_base_changed"};
    const auto snapshot = readSddSnapshot(team, base, change);
    if (!snapshot.valid || snapshot.artifacts != round.value("artifacts").toObject() ||
        snapshot.baselines != round.value("baselines").toObject())
        return {.error = "snapshot_changed"};
    SnapshotReader reader(team.repository);
    QJsonObject active, occupied;
    if (!reader.read(base, source.chopped(1), active, true) ||
        !reader.read(base, destination, occupied, true))
        return {.error = "archive_tree_unreadable"};
    if (active != snapshot.artifacts)
        return {.error = "archive_unknown_artifact"};
    if (!occupied.isEmpty() || reader.entries.size() != active.size())
        return {.error = "archive_path_exists"};
    SddArchivePlan result{.sourceRoot = source.chopped(1), .archiveRoot = destination};
    const auto& artifacts = snapshot.validation.artifacts;
    QMap<QString, Entry> entries;
    for (const auto& entry : snapshot.entries)
        entries.insert(entry.path, entry);
    for (auto it = active.begin(); it != active.end(); ++it) {
        const auto& entry = entries[it.key()];
        const auto mode = it.value().toObject().value("mode").toString();
        if (entry.kind != EntryKind::Regular || (mode != "100644" && mode != "100755"))
            return {.error = "archive_unknown_artifact"};
        auto bytes = std::optional(entry.bytes);
        if (it.key() == source + "tasks.md")
            bytes = archiveChecklist(entry, artifacts, acceptedItems);
        if (!bytes)
            return {.error = "archive_missing_item_evidence"};
        result.edits.insert(it.key(), {entry.bytes, std::nullopt, mode});
        result.edits.insert(destination + u'/' + it.key().sliced(source.size()),
                            {std::nullopt, *bytes, mode});
    }
    for (const auto& capability : artifacts.capabilities) {
        const auto path = QStringLiteral("openspec/specs/%1/spec.md").arg(capability);
        const auto delta = source + QStringLiteral("specs/%1/spec.md").arg(capability);
        if (!entries.contains(delta))
            return {.error = "archive_unknown_artifact"};
        const auto before =
            entries.contains(path) ? std::optional(entries.value(path)) : std::nullopt;
        const auto after = applySpecDelta(before, entries.value(delta), capability);
        if (!after)
            return {.error = "archive_unsafe_delta"};
        if (!before || before->bytes != *after) {
            const auto mode =
                before ? snapshot.baselines.value(path).toObject().value("mode").toString()
                       : QStringLiteral("100644");
            result.edits.insert(
                path, {before ? std::optional(before->bytes) : std::nullopt, *after, mode});
        }
    }
    return result;
}

QString verifySddArchiveTree(const QString& repository, const QString& commit,
                             const SddArchivePlan& plan) {
    if (!oid(commit) || !plan.error.isEmpty() || plan.edits.isEmpty())
        return "invalid_archive_tree";
    SnapshotReader reader(repository);
    if (reader.git({"cat-file", "-t", commit}, 32).value_or(QByteArray{}).trimmed() != "commit")
        return "missing_commit";
    QJsonObject source, archive;
    if (!reader.read(commit, plan.sourceRoot, source, true) ||
        !reader.read(commit, plan.archiveRoot, archive, true) || !source.isEmpty())
        return "archive_tree_changed";
    for (const auto& path : archive.keys())
        if (!plan.edits.contains(path))
            return "archive_tree_changed";
    for (auto it = plan.edits.begin(); it != plan.edits.end(); ++it) {
        QJsonObject objects;
        reader.entries.clear();
        if (!reader.read(commit, it.key(), objects))
            return "archive_tree_unreadable";
        if (it->after) {
            if (reader.entries.size() != 1 || reader.entries.first().path != it.key() ||
                reader.entries.first().kind != EntryKind::Regular ||
                reader.entries.first().bytes != *it->after ||
                objects.value(it.key()).toObject().value("mode") != it->mode)
                return "archive_tree_changed";
        } else if (!reader.entries.isEmpty() || objects.value(it.key()) != QJsonValue::Null) {
            return "archive_tree_changed";
        }
    }
    return {};
}

QString verifySddArchiveCommit(const QString& repository, const QString& base,
                               const QString& commit, const SddArchivePlan& plan) {
    if (!oid(base) || !oid(commit) || isAncestor(repository, base, commit) != std::optional(true))
        return "archive_base_changed";
    const auto error = verifySddArchiveTree(repository, commit, plan);
    if (!error.isEmpty())
        return error;
    SnapshotReader reader(repository);
    const auto diff = reader.git(
        {"diff-tree", "--no-commit-id", "--no-renames", "--name-only", "-z", "-r", base, commit},
        treeBytes);
    if (!diff)
        return "archive_tree_unreadable";
    QStringList paths;
    for (const auto& path : diff->split('\0'))
        if (!path.isEmpty())
            paths.append(QString::fromUtf8(path));
    paths.sort();
    return paths == plan.edits.keys() ? QString{} : QStringLiteral("archive_tree_changed");
}

void attachSddArchive(const teams::Team& team, const teams::Task& task,
                      teams::PullRequestFact& fact) {
    const auto round = teams::TeamCoordinator::sddArchiveRound(team, task.id);
    if (round.isEmpty() || (fact.state != "open" && fact.state != "merged") || fact.draft ||
        !fact.error.isEmpty() || fact.fromFork != std::optional(false) ||
        fact.url != task.pullRequest || fact.headCommit != task.headCommit ||
        fact.headBranch != task.branch || fact.baseBranch != team.integrationBranch)
        return;
    const auto identity = round.value("repository_id").toString();
    const auto archive = round.value("archive").toObject();
    const auto base = archive.value("base_commit").toString();
    if (!oid(base) || identity.isEmpty() || fact.repositoryId != identity ||
        completionOrigin(team.repository) != std::optional(identity) ||
        fetchIntegration(team) != IntegrationFetch::fetched ||
        completionOrigin(team.repository) != std::optional(identity))
        return;
    const auto ref = QStringLiteral("refs/remotes/origin/%1").arg(team.integrationBranch);
    const auto tip =
        inspect(team.repository, {"rev-parse", "--verify", ref}).value_or(QString{}).trimmed();
    SnapshotReader reader(team.repository);
    const auto head = fact.headCommit;
    const bool merged = fact.state == "merged";
    const auto result = merged ? fact.mergeCommit : head;
    if (!oid(tip) || !oid(head) || !oid(result) || (!merged && base != tip) ||
        (merged && isAncestor(team.repository, result, tip) != std::optional(true)) ||
        isAncestor(team.repository, base, head) != std::optional(true) ||
        (merged && reader.git({"rev-parse", "--verify", result + "^1"}, 128)
                           .value_or(QByteArray{})
                           .trimmed() != base.toLatin1()))
        return;
    const auto items = teams::TeamCoordinator::sddArchiveItems(team, round);
    for (const auto& delivery : teams::TeamCoordinator::sddArchiveDeliveryMerges(team, round))
        if (isAncestor(team.repository, delivery, base) != std::optional(true))
            return;
    const auto plan = planSddArchive(team, round, base, items);
    if (!verifySddArchiveCommit(team.repository, base, head, plan).isEmpty() ||
        (merged && !verifySddArchiveCommit(team.repository, base, result, plan).isEmpty()))
        return;
    fact.archiveEvidence = {{"number", round.value("number")},
                            {"revision", round.value("revision")},
                            {"change_id", round.value("change_id")},
                            {"base_commit", base},
                            {"head", head},
                            {"merge_commit", merged ? result : QString{}},
                            {"path", archive.value("path")}};
}

QString writeSddArchive(const QString& checkout, const SddArchivePlan& plan, bool retry,
                        bool checkOnly) {
    if (!plan.error.isEmpty() || plan.edits.isEmpty())
        return "invalid_archive_tree";
    QStringList pending;
    for (auto it = plan.edits.begin(); it != plan.edits.end(); ++it) {
        if (!safePath(it.key()))
            return "archive_unsafe_path";
        QString directory = checkout;
        const auto parts = it.key().split(u'/');
        for (qsizetype i = 0; i < parts.size(); ++i) {
            const auto& component = parts.at(i);
            const auto matches = QDir(directory).entryList(QDir::AllEntries | QDir::Hidden |
                                                           QDir::System | QDir::NoDotAndDotDot);
            for (const auto& name : matches)
                if (name != component && name.compare(component, Qt::CaseInsensitive) == 0)
                    return "archive_unsafe_path";
            directory += u'/' + component;
            const QFileInfo info(directory);
            if (info.isSymLink() || (info.exists() && i + 1 < parts.size() && !info.isDir()))
                return "archive_unsafe_path";
        }
        std::optional<QByteArray> bytes;
        const QFileInfo info(directory);
        if (info.exists()) {
            QFile file(directory);
            if (!info.isFile() || !file.open(QIODevice::ReadOnly) ||
                info.permission(QFileDevice::ExeOwner) != (it->mode == "100755"))
                return "archive_unsafe_path";
            bytes = file.read(maximumBlobBytes + 1);
            if (file.error() != QFileDevice::NoError || bytes->size() > maximumBlobBytes)
                return "archive_worktree_changed";
        }
        if (retry && bytes == it->after)
            continue;
        if (bytes != it->before)
            return "archive_worktree_changed";
        pending.append(it.key());
    }
    for (const auto& root : {plan.sourceRoot, plan.archiveRoot}) {
        const auto path = checkout + u'/' + root;
        if (QFileInfo(path).isSymLink() ||
            (!retry && root == plan.archiveRoot && QFileInfo::exists(path)))
            return "archive_path_exists";
        QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const auto info = QFileInfo(it.next());
            const auto relative = info.filePath().sliced(checkout.size() + 1);
            if (info.isSymLink())
                return "archive_unsafe_path";
            if (info.isDir()) {
                const auto prefix = relative + u'/';
                const auto expected = plan.edits.lowerBound(prefix);
                if (expected == plan.edits.end() || !expected.key().startsWith(prefix))
                    return "archive_unknown_artifact";
            } else if (!plan.edits.contains(relative)) {
                return "archive_unknown_artifact";
            }
        }
    }
    if (checkOnly)
        return {};
    // Keep the source until all replacements exist. Each file commits atomically. An interrupted
    // request can resume only from a mixture of its original and exact desired bytes.
    for (const auto& path : pending) {
        const auto& edit = plan.edits[path];
        if (!edit.after)
            continue;
        const auto full = checkout + u'/' + path;
        if (!QDir().mkpath(QFileInfo(full).absolutePath()))
            return "archive_write_failed";
        QSaveFile file(full);
        if (!file.open(QIODevice::WriteOnly) || file.write(*edit.after) != edit.after->size())
            return "archive_write_failed";
        if (edit.mode == "100755" &&
            !file.setPermissions(file.permissions() | QFileDevice::ExeOwner |
                                 QFileDevice::ExeGroup | QFileDevice::ExeOther))
            return "archive_write_failed";
        if (!file.commit())
            return "archive_write_failed";
    }
    for (const auto& path : pending)
        if (!plan.edits[path].after && !QFile::remove(checkout + u'/' + path))
            return "archive_write_failed";
    return {};
}

} // namespace faifocode::daemon::team_git
