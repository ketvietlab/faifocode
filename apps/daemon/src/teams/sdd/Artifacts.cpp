#include "teams/sdd/ArtifactReader.h"

#include <algorithm>

namespace faifocode::daemon::teams::sdd {
bool detail::safePath(const QString& path) {
    if (path.size() > 256)
        return false;
    static const QRegularExpression component(
        QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9._-]+")));
    const auto parts = path.split(u'/');
    return parts.size() <= 8 && std::all_of(parts.begin(), parts.end(), [](const QString& part) {
               return part != QStringLiteral(".") && part != QStringLiteral("..") &&
                      !part.endsWith(u'.') && component.match(part).hasMatch();
           });
}

namespace {

using namespace detail;

QMap<QString, const Entry*> indexSnapshot(const QList<Entry>& snapshot, Artifacts& result) {
    QMap<QString, const Entry*> index;
    qsizetype bytes = 0;
    if (snapshot.size() > maximumEntries) {
        report(result, {}, QStringLiteral("Limit the snapshot to 256 entries."));
        return index;
    }
    for (const auto& entry : snapshot) {
        if (entry.bytes.size() > maximumSnapshotBytes - bytes) {
            report(result, {entry.path.left(256)}, QStringLiteral("Limit the snapshot to 1 MiB."));
            index.clear();
            return index;
        }
        bytes += entry.bytes.size();
        if (!safePath(entry.path)) {
            report(result, {entry.path.left(256)},
                   QStringLiteral("Use a safe repository-relative artifact path."));
            continue;
        }
        const auto folded = entry.path.toLower();
        if (index.contains(folded)) {
            report(result, {entry.path},
                   QStringLiteral("Remove the duplicate or case-conflicting path."));
            index[folded] = nullptr;
            continue;
        }
        index.insert(folded, &entry);
    }
    return index;
}

class SnapshotReader {
  public:
    SnapshotReader(const QList<Entry>& snapshot, Artifacts& result)
        : result(result), index(indexSnapshot(snapshot, result)) {}

    void read(const QString& changeId) {
        const auto root = QStringLiteral("openspec/changes/%1/").arg(changeId);
        readDocument(root + QStringLiteral("proposal.md"), result.proposal,
                     [&](const Lines& lines, const QString& path) {
                         const bool sectionsValid =
                             parseSections(lines, result.proposalSections,
                                           {QStringLiteral("Why"), QStringLiteral("What Changes"),
                                            QStringLiteral("Capabilities")},
                                           path, result);
                         const bool capabilitiesValid = readCapabilities(lines);
                         return sectionsValid && capabilitiesValid;
                     });
        readDocument(root + QStringLiteral("design.md"), result.design,
                     [&](const Lines& lines, const QString& path) {
                         return parseSections(
                             lines, result.designSections,
                             {QStringLiteral("Decisions"), QStringLiteral("Risks")}, path, result);
                     });
        readDeltas(root + QStringLiteral("specs/"));
        readDocument(root + QStringLiteral("tasks.md"), result.tasks,
                     [&](const Lines& lines, const QString& path) {
                         return parseChecklist(lines, path, result);
                     });
        result.design.blocked = !result.proposal.valid;
        result.specs.blocked = !result.proposal.valid;
        result.tasks.blocked =
            !result.proposal.valid || !result.specs.valid || !result.design.valid;
    }

  private:
    template <typename Parse>
    void readDocument(const QString& path, Status& status, Parse parse, bool optional = false) {
        Lines lines;
        const auto found = index.constFind(path);
        // A flat snapshot cannot contain both a file and any of its descendants.
        auto slash = path.lastIndexOf(u'/');
        while (slash >= 0) {
            const auto ancestor = path.first(slash);
            if (index.contains(ancestor)) {
                status.presence = Presence::Unreadable;
                report(result, {ancestor},
                       QStringLiteral(
                           "Provide artifact paths without linked or conflicting ancestors."));
                return;
            }
            slash = ancestor.lastIndexOf(u'/');
        }
        if (found == index.cend()) {
            if (!optional)
                report(result, {path}, QStringLiteral("Supply the missing artifact."));
            return;
        }
        const Entry* entry = found.value();
        if (!entry || entry->path != path || entry->kind != EntryKind::Regular) {
            status.presence = Presence::Unreadable;
            report(result, {path},
                   QStringLiteral("Supply a regular blob at this exact path without links."));
            return;
        }
        status.presence = Presence::Present;
        status.valid = readLines(*entry, lines, result) && parse(lines, path);
    }

    bool readCapabilities(const Lines& lines) {
        bool inCapabilities = false;
        bool valid = true;
        QSet<QString> seen;
        for (const auto& line : lines) {
            if (const auto heading = match(QStringLiteral("## +(.+)"), line.text);
                heading.hasMatch()) {
                inCapabilities = heading.captured(1).trimmed() == QStringLiteral("Capabilities");
                continue;
            }
            if (!inCapabilities)
                continue;
            const auto bullet = match(QStringLiteral("- +([^ ]+) *"), line.text);
            const auto id = bullet.captured(1);
            if (!validId(id) || seen.contains(id) || seen.size() >= maximumCapabilities) {
                report(result, line.source,
                       QStringLiteral("List up to 32 unique capability IDs, one per bullet."));
                valid = false;
                continue;
            }
            seen.insert(id);
            result.capabilities.append(id);
        }
        result.capabilities.sort();
        return valid && !result.capabilities.isEmpty();
    }

    void readDeltas(const QString& prefix) {
        QSet<QString> declared(result.capabilities.begin(), result.capabilities.end());
        QSet<QString> capabilities = declared;
        bool valid = true;
        for (auto entry = index.lowerBound(prefix);
             entry != index.cend() && entry.key().startsWith(prefix); ++entry) {
            const auto suffix = entry.key().sliced(prefix.size());
            const auto capability = suffix.section(u'/', 0, 0);
            if (!validId(capability) || suffix != capability + QStringLiteral("/spec.md")) {
                report(result, {entry.key()},
                       QStringLiteral("Use specs/<capability>/spec.md for each delta."));
                valid = false;
                continue;
            }
            if (!declared.contains(capability) && result.proposal.valid) {
                report(
                    result, {entry.key()},
                    QStringLiteral("Declare this capability in the proposal or remove its delta."));
                valid = false;
            }
            capabilities.insert(capability);
        }
        if (capabilities.size() > maximumCapabilities) {
            report(result, {prefix}, QStringLiteral("Supply at most 32 capability deltas."));
            return;
        }

        QStringList ordered(capabilities.begin(), capabilities.end());
        ordered.sort();
        QSet<QString> requirementIds;
        for (const auto& capability : ordered) {
            const auto path = prefix + capability + QStringLiteral("/spec.md");
            auto& status = result.deltas[capability];
            status.blocked = !result.proposal.valid;
            readDocument(path, status, [&](const Lines& lines, const QString& file) {
                return parseRequirements(lines, result.requirements[capability], false, file,
                                         result);
            });
            if (status.valid)
                status.valid = checkBaseline(capability, result.requirements.value(capability));
            for (const auto& requirement : result.requirements.value(capability)) {
                if (requirement.id.isEmpty())
                    continue;
                if (requirementIds.contains(requirement.id)) {
                    report(result, requirement.source,
                           QStringLiteral("Use a change-wide unique requirement ID."));
                    status.valid = false;
                }
                requirementIds.insert(requirement.id);
            }
            if (status.presence == Presence::Present || result.specs.presence == Presence::Missing)
                result.specs.presence = status.presence;
            valid &= status.valid;
        }
        result.specs.valid = valid && !ordered.isEmpty() && !declared.isEmpty();
    }

    bool checkBaseline(const QString& capability, const QList<Requirement>& delta) {
        const auto path = QStringLiteral("openspec/specs/%1/spec.md").arg(capability);
        auto& status = result.baselines[capability];
        QList<Requirement> baseline;
        readDocument(
            path, status,
            [&](const Lines& lines, const QString& file) {
                return parseRequirements(lines, baseline, true, file, result);
            },
            true);
        if (status.presence != Presence::Missing && !status.valid)
            return false;
        QSet<QString> ids;
        for (const auto& requirement : baseline)
            ids.insert(requirement.id);
        bool valid = true;
        for (const auto& requirement : delta) {
            const bool exists = ids.contains(requirement.id);
            if ((requirement.operation == Operation::Add) != exists)
                continue;
            const auto message =
                exists ? QStringLiteral("Use MODIFIED or REMOVED for an existing requirement ID.")
                       : QStringLiteral("Provide a baseline with this stable requirement ID.");
            report(result, requirement.source, message);
            valid = false;
        }
        return valid;
    }

    Artifacts& result;
    const QMap<QString, const Entry*> index;
};

} // namespace

Artifacts readArtifacts(const QList<Entry>& snapshot, const QString& changeId) {
    Artifacts result;
    if (!validId(changeId)) {
        report(result, {}, QStringLiteral("Select one change using a valid change ID."));
        return result;
    }
    SnapshotReader(snapshot, result).read(changeId);
    return result;
}

} // namespace faifocode::daemon::teams::sdd
