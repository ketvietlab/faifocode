// SPDX-License-Identifier: MPL-2.0
#include "teams/sdd/SpecKitReader.h"

#include <QJsonArray>

#include <algorithm>

namespace faifocode::daemon::teams::sdd::spec_kit {

void issue(Feature& result, const Source& source, const QString& remedy, const QString& id) {
    if (result.issues.size() < detail::maximumDiagnostics - 1)
        result.issues.append({source, id, remedy});
    else if (result.issues.size() == detail::maximumDiagnostics - 1)
        result.issues.append(
            {source,
             {},
             QStringLiteral("Resolve these issues and check again for further diagnostics.")});
}

bool validFeatureId(const QString& id) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[0-9]{3}-[a-z0-9]+(?:-[a-z0-9]+)*\z)"));
    return id.size() <= 64 && pattern.match(id).hasMatch();
}

namespace {

const auto constitution = QStringLiteral(".specify/memory/constitution.md");
const auto agents = QStringLiteral("AGENTS.md");

bool contentLine(const detail::Line& line) {
    return std::any_of(line.text.cbegin(), line.text.cend(),
                       [](QChar character) { return character.isLetterOrNumber(); }) &&
           !line.text.trimmed().startsWith(u'#');
}

class Snapshot {
  public:
    Snapshot(Feature& result, QString prefix) : result_(result), prefix_(std::move(prefix)) {}

    void index(const QList<Entry>& entries) {
        if (entries.size() > detail::maximumEntries) {
            issue(result_, {prefix_}, QStringLiteral("Limit the snapshot to 256 entries."));
            return;
        }

        QMap<QString, QString> spelling;
        qsizetype bytes = 0;
        for (const auto& entry : entries) {
            const QString key = entry.path.toLower();
            if (!inScope(key) || !detail::safePath(entry.path)) {
                issue(result_, {entry.path.left(256)},
                      QStringLiteral("Supply a safe path within the selected snapshot."));
                continue;
            }
            if (entries_.contains(key)) {
                issue(result_, {entry.path},
                      QStringLiteral("Remove duplicate or case-conflicting paths."));
                entries_[key] = nullptr;
                continue;
            }
            entries_.insert(key, &entry);
            checkSpelling(entry.path, spelling);
            if ((key.startsWith(prefix_ + u'/') && !entry.path.startsWith(prefix_ + u'/')) ||
                (key == constitution && entry.path != constitution) ||
                (key == agents.toLower() && entry.path != agents))
                issue(result_, {entry.path},
                      QStringLiteral("Use the exact casing of the selected artifact path."));
            if (entry.kind != EntryKind::Regular || isAncestor(key)) {
                issue(result_, {entry.path},
                      QStringLiteral("Supply regular blobs and tree ancestors without links."));
                entries_[key] = nullptr;
                continue;
            }
            if (entry.bytes.size() > detail::maximumBlobBytes ||
                entry.bytes.size() > detail::maximumSnapshotBytes - bytes) {
                issue(result_, {entry.path},
                      QStringLiteral("Limit each blob to 128 KiB and the snapshot to 1 MiB."));
                entries_[key] = nullptr;
                continue;
            }
            bytes += entry.bytes.size();
        }
        for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
            auto parent = it.key();
            while (parent.contains(u'/')) {
                parent.truncate(parent.lastIndexOf(u'/'));
                if (entries_.contains(parent)) {
                    issue(result_, {parent},
                          QStringLiteral("Use a tree for each artifact ancestor."));
                    break;
                }
            }
        }
    }

    template <typename Parse>
    void document(const QString& path, Status& status, Parse parse, bool blocked,
                  bool optional = false, detail::LineMode mode = detail::LineMode::SpecKit) {
        status.blocked = blocked;
        const auto found = entries_.constFind(path.toLower());
        if (found == entries_.cend()) {
            if (!optional)
                issue(result_, {path}, QStringLiteral("Supply the missing artifact."));
            return;
        }
        if (!*found || (*found)->path != path) {
            status.presence = Presence::Unreadable;
            issue(result_, {path}, QStringLiteral("Supply a regular blob at this exact path."));
            return;
        }
        const auto before = result_.issues.size();
        detail::Lines lines;
        if (!scan(**found, mode, lines)) {
            status.presence = Presence::Unreadable;
            return;
        }
        status.presence = Presence::Present;
        if (std::none_of(lines.cbegin(), lines.cend(), contentLine))
            issue(result_, {path}, QStringLiteral("Supply substantive artifact content."));
        else {
            if (mode == detail::LineMode::SpecKit) {
                static const QRegularExpression unresolved(
                    QStringLiteral(R"(\bTODO\b|\[NEEDS[ \t]+CLARIFICATION\b)"),
                    QRegularExpression::CaseInsensitiveOption);
                for (const auto& line : lines)
                    if (unresolved.match(line.text).hasMatch())
                        issue(result_, line.source,
                              QStringLiteral("Resolve the draft marker before approval."));
            }
            parse(lines);
        }
        status.valid = before == result_.issues.size() && before < detail::maximumDiagnostics;
    }

    void supportingFiles(const QSet<QString>& artifacts) {
        for (const auto* entry : entries_) {
            if (entry && !artifacts.contains(entry->path)) {
                detail::Lines lines;
                scan(*entry, detail::LineMode::Text, lines);
            }
        }
    }

  private:
    bool isAncestor(const QString& key) const {
        return key == prefix_ || prefix_.startsWith(key + u'/') ||
               constitution.startsWith(key + u'/');
    }

    bool inScope(const QString& key) const {
        return key == agents.toLower() || key == constitution || isAncestor(key) ||
               key.startsWith(prefix_ + u'/');
    }

    void checkSpelling(QString path, QMap<QString, QString>& spelling) {
        while (!path.isEmpty()) {
            const auto key = path.toLower();
            const auto known = spelling.constFind(key);
            if (known != spelling.cend() && *known != path)
                issue(result_, {path},
                      QStringLiteral("Use one exact casing for each snapshot path."));
            if (known == spelling.cend())
                spelling.insert(key, path);
            const auto slash = path.lastIndexOf(u'/');
            if (slash < 0)
                break;
            path.truncate(slash);
        }
    }

    bool scan(const Entry& entry, detail::LineMode mode, detail::Lines& lines) {
        Artifacts scanner;
        const bool ok = detail::readLines(entry, lines, scanner, mode);
        for (const auto& diagnostic : scanner.diagnostics)
            issue(result_, diagnostic.source, diagnostic.message);
        return ok;
    }

    Feature& result_;
    QString prefix_;
    QMap<QString, const Entry*> entries_;
};

} // namespace

Feature readFeature(const QList<Entry>& entries, const QString& featureId,
                    const QSet<QString>& lanes) {
    Feature result;
    if (!validFeatureId(featureId)) {
        issue(result, {},
              QStringLiteral("Declare an exact Spec Kit feature ID such as 001-team-spec-kit."));
        return result;
    }

    const auto prefix = QStringLiteral("specs/%1").arg(featureId);
    const auto spec = prefix + QStringLiteral("/spec.md");
    const auto plan = prefix + QStringLiteral("/plan.md");
    const auto checklist = prefix + QStringLiteral("/checklists/requirements.md");
    const auto tasks = prefix + QStringLiteral("/tasks.md");
    Snapshot snapshot(result, prefix);
    snapshot.index(entries);
    snapshot.supportingFiles({constitution, agents, spec, plan, checklist, tasks});
    const bool unsafe = !result.issues.isEmpty();

    const auto context = [](const detail::Lines&) {};
    snapshot.document(constitution, result.constitution, context, false);
    snapshot.document(agents, result.agents, context, false, true, detail::LineMode::Text);
    const bool rulesInvalid = unsafe || !result.constitution.valid ||
                              (result.agents.presence != Presence::Missing && !result.agents.valid);
    snapshot.document(
        spec, result.specify, [&](const auto& lines) { parseSpec(lines, result); }, rulesInvalid);
    snapshot.document(
        plan, result.plan, [&](const auto& lines) { parsePlan(lines, result); },
        result.specify.blocked || !result.specify.valid);
    snapshot.document(
        checklist, result.checklist,
        [&](const auto& lines) { parseRequirementsChecklist(lines, result); },
        result.plan.blocked || !result.plan.valid);
    snapshot.document(
        tasks, result.tasks, [&](const auto& lines) { parseTasks(lines, result, lanes); },
        result.checklist.blocked || !result.checklist.valid);
    analyze(result);
    return result;
}

namespace {

QJsonObject location(const Source& source) {
    return {{"path", source.path}, {"line", source.line}};
}

} // namespace

Validation describeHandoff(const Feature& feature) {
    Validation result;
    if (!feature.valid())
        return result;

    for (auto requirement = feature.requirements.cbegin();
         requirement != feature.requirements.cend(); ++requirement) {
        Requirement description{.id = requirement.key(), .source = requirement->source};
        for (const auto& id : requirement->references) {
            const auto& scenario = feature.scenarios[id];
            description.scenarios.append(
                {.id = id, .when = scenario.text, .source = scenario.source});
        }
        result.artifacts.requirements[requirement->story].append(std::move(description));
    }

    for (const auto& group : feature.groups) {
        Deliverable checklist{.id = group.id};
        DeliverableDescription draft{.id = group.id,
                                     .title = group.title,
                                     .lane = group.lane,
                                     .dependencies = group.dependencies};
        QJsonObject sources;
        for (const auto& task : group.tasks) {
            checklist.items.append({.id = task.id, .covers = task.covers});
            draft.steps.append({{task.id},
                                task.title,
                                task.acceptance,
                                false,
                                QStringList(task.acceptance.size(), task.id)});
            QJsonArray acceptance;
            for (const auto& source : task.acceptanceSources)
                acceptance.append(location(source));
            auto item = location(task.source);
            item.insert("story", task.story);
            item.insert("story_source", location(feature.stories[task.story].source));
            item.insert("coverage_source", location(task.coverageSource));
            item.insert("acceptance", acceptance);
            if (!task.verification.isEmpty()) {
                item.insert("verification", location(task.verificationSource));
                draft.steps.append(
                    {{task.id}, QStringLiteral("Verify"), {task.verification}, true, {task.id}});
            }
            sources.insert(task.id, item);
        }
        draft.specKitSources = {{"group", location(group.source)}, {"tasks", sources}};
        result.artifacts.checklist.append(std::move(checklist));
        result.deliverables.append(std::move(draft));
    }
    return result;
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
